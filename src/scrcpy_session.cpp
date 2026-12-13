#include "scrcpy_session.h"
#include "adb_client.h"
#include "d3d11_renderer.h"
#include "h264_decoder.h"
#include "mp4_recorder.h"
#include <mmsystem.h>
#include <shlwapi.h>
#include <algorithm>
#include <filesystem>
#include <vector>

namespace fs = std::filesystem;

namespace {

bool RecvExact(SOCKET s, uint8_t* dst, size_t len) {
    size_t total = 0;
    while (total < len) {
        int r = recv(s, reinterpret_cast<char*>(dst + total), static_cast<int>(len - total), 0);
        if (r == 0) return false;
        if (r == SOCKET_ERROR) {
            if (WSAGetLastError() == WSAETIMEDOUT) continue;
            return false;
        }
        total += static_cast<size_t>(r);
    }
    return true;
}

bool RecvHeaderWithTimeout(SOCKET s, uint8_t* dst, size_t len, bool& outTimedOut) {
    outTimedOut = false;
    size_t total = 0;
    while (total < len) {
        int r = recv(s, reinterpret_cast<char*>(dst + total), static_cast<int>(len - total), 0);
        if (r == 0) return false;
        if (r == SOCKET_ERROR) {
            if (WSAGetLastError() == WSAETIMEDOUT) {
                if (total == 0) {
                    outTimedOut = true;
                    return false;
                }
                continue;
            }
            return false;
        }
        total += static_cast<size_t>(r);
    }
    return true;
}

uint32_t ReadBE32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8)  |
           static_cast<uint32_t>(p[3]);
}

uint64_t ReadBE64(const uint8_t* p) {
    return (static_cast<uint64_t>(ReadBE32(p)) << 32) | ReadBE32(p + 4);
}

void WriteBE16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[1] = static_cast<uint8_t>(v & 0xFF);
}

void WriteBE32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[3] = static_cast<uint8_t>(v & 0xFF);
}

void WriteBE64(uint8_t* p, uint64_t v) {
    WriteBE32(p, static_cast<uint32_t>(v >> 32));
    WriteBE32(p + 4, static_cast<uint32_t>(v & 0xFFFFFFFFu));
}

SOCKET ConnectLoopback(uint16_t port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return INVALID_SOCKET;

    BOOL noDelay = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

std::wstring LocateServerPayload() {
    wchar_t exeDir[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exeDir, MAX_PATH);
    PathRemoveFileSpecW(exeDir);

    std::vector<fs::path> paths = {
        fs::path(exeDir) / L"scrcpy-server",
        fs::path(exeDir) / L"scrcpy-server.jar",
        fs::path(exeDir) / L".." / L"third_party" / L"scrcpy-server"
    };
    for (const auto& p : paths) {
        std::error_code ec;
        if (fs::exists(p, ec)) return p.wstring();
    }
    return {};
}

} // namespace

ScrcpySession::ScrcpySession(AdbClient* adb, D3D11Renderer* renderer)
    : m_adb(adb), m_renderer(renderer), m_recorder(std::make_unique<Mp4Recorder>()) {
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
}

ScrcpySession::~ScrcpySession() {
    Stop();
    WSACleanup();
}

void ScrcpySession::StartAutoConnect(StatusCallback onStatusChanged) {
    if (m_running.load()) return;
    m_statusCb = std::move(onStatusChanged);
    m_running.store(true);
    m_watcherThread = std::thread(&ScrcpySession::WatcherLoop, this);
}

void ScrcpySession::Stop() {
    m_running.store(false);
    CloseSockets();
    if (m_watcherThread.joinable()) {
        m_watcherThread.join();
    }
}

void ScrcpySession::UpdateStreamConfig(const MirrorStreamConfig& cfg) {
    bool streamChanged = false;
    {
        std::lock_guard<std::mutex> lock(m_cfgMutex);
        streamChanged = (m_config.maxSize != cfg.maxSize ||
                         m_config.bitRate != cfg.bitRate ||
                         m_config.maxFps != cfg.maxFps ||
                         m_config.enableAudio != cfg.enableAudio ||
                         m_config.enableVideo != cfg.enableVideo);
        m_config = cfg;
    }
    if (streamChanged) {
        RequestReconnect();
    }
}

MirrorStreamConfig ScrcpySession::GetStreamConfig() const {
    std::lock_guard<std::mutex> lock(m_cfgMutex);
    return m_config;
}

void ScrcpySession::RequestReconnect() {
    m_forceReconnect.store(true);
    m_audioActive.store(false);
    std::lock_guard<std::mutex> lock(m_ctrlMutex);
    if (m_audioSock != INVALID_SOCKET) {
        shutdown(m_audioSock, SD_BOTH);
        closesocket(m_audioSock);
        m_audioSock = INVALID_SOCKET;
    }
    if (m_ctrlSock != INVALID_SOCKET) {
        shutdown(m_ctrlSock, SD_BOTH);
        closesocket(m_ctrlSock);
        m_ctrlSock = INVALID_SOCKET;
    }
    if (m_videoSock != INVALID_SOCKET) {
        shutdown(m_videoSock, SD_BOTH);
        closesocket(m_videoSock);
        m_videoSock = INVALID_SOCKET;
    }
}

std::string ScrcpySession::GetActiveSerial() const {
    std::lock_guard<std::mutex> lock(m_cfgMutex);
    return m_activeSerial;
}

std::string ScrcpySession::GetDeviceName() const {
    std::lock_guard<std::mutex> lock(m_cfgMutex);
    return m_deviceName;
}

std::string ScrcpySession::GetLastDiag() const {
    std::lock_guard<std::mutex> lock(m_cfgMutex);
    return m_lastDiag;
}

void ScrcpySession::CloseSockets() {
    m_audioActive.store(false);
    m_micActive.store(false);
    std::string serial;
    {
        std::lock_guard<std::mutex> lock(m_cfgMutex);
        serial = m_activeSerial;
    }
    {
        std::lock_guard<std::mutex> lock(m_ctrlMutex);
        if (m_audioSock != INVALID_SOCKET) {
            shutdown(m_audioSock, SD_BOTH);
            closesocket(m_audioSock);
            m_audioSock = INVALID_SOCKET;
        }
        if (m_ctrlSock != INVALID_SOCKET) {
            shutdown(m_ctrlSock, SD_BOTH);
            closesocket(m_ctrlSock);
            m_ctrlSock = INVALID_SOCKET;
        }
        if (m_videoSock != INVALID_SOCKET) {
            shutdown(m_videoSock, SD_BOTH);
            closesocket(m_videoSock);
            m_videoSock = INVALID_SOCKET;
        }
        if (m_serverProc) {
            TerminateProcess(m_serverProc, 0);
            CloseHandle(m_serverProc);
            m_serverProc = nullptr;
        }
    }
    {
        std::lock_guard<std::mutex> jlock(m_audioJoinMutex);
        if (m_audioThread.joinable()) {
            m_audioThread.join();
        }
        if (m_micThread.joinable()) {
            m_micThread.join();
        }
    }
    if (!serial.empty() && m_adb) {
        m_adb->KillRemoteServers(serial);
    }
}

void ScrcpySession::SetAudioOutputVolume(int volumePercent, bool muted) {
    m_audioVolPercent.store(std::clamp(volumePercent, 0, 100));
    m_audioMuted.store(muted);
}

void ScrcpySession::SetAudioEnabled(bool enabled) {
    m_audioEnabled.store(enabled);
}

void ScrcpySession::SetWaveOutDeviceId(UINT deviceId) {
    m_waveOutDeviceId.store(deviceId);
}

void ScrcpySession::SetWaveInDeviceId(UINT deviceId, bool usePcMic) {
    bool changed = (m_waveInDeviceId.load() != deviceId || m_usePcMic.load() != usePcMic);
    m_waveInDeviceId.store(deviceId);
    m_usePcMic.store(usePcMic);
    if (changed && m_connected.load()) {
        std::lock_guard<std::mutex> jlock(m_audioJoinMutex);
        if (m_micThread.joinable()) {
            m_micActive.store(false);
            m_micThread.join();
        }
        if (usePcMic) {
            m_micActive.store(true);
            m_micThread = std::thread(&ScrcpySession::RunMicLoop, this);
        }
    }
}

void ScrcpySession::RunMicLoop() {
    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = 48000;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 4;
    wfx.nAvgBytesPerSec = 48000 * 4;

    HWAVEIN hWaveIn = nullptr;
    UINT devId = m_waveInDeviceId.load();
    if (waveInOpen(&hWaveIn, devId, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        if (waveInOpen(&hWaveIn, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
            return;
        }
    }

    constexpr int kNumBufs = 4;
    constexpr int kBufBytes = 4096;
    std::vector<std::vector<uint8_t>> buffers(kNumBufs, std::vector<uint8_t>(kBufBytes));
    std::vector<WAVEHDR> headers(kNumBufs);
    for (int i = 0; i < kNumBufs; ++i) {
        headers[i].lpData = reinterpret_cast<LPSTR>(buffers[i].data());
        headers[i].dwBufferLength = kBufBytes;
        waveInPrepareHeader(hWaveIn, &headers[i], sizeof(WAVEHDR));
        waveInAddBuffer(hWaveIn, &headers[i], sizeof(WAVEHDR));
    }
    waveInStart(hWaveIn);

    while (m_micActive.load() && m_running.load() && m_usePcMic.load()) {
        bool anyReady = false;
        for (int i = 0; i < kNumBufs; ++i) {
            if (headers[i].dwFlags & WHDR_DONE) {
                anyReady = true;
                if (headers[i].dwBytesRecorded > 0 && m_recorder && m_recorder->IsRecording() && !m_audioEnabled.load()) {
                    m_recorder->OnAudioPcm(buffers[i].data(), headers[i].dwBytesRecorded);
                }
                headers[i].dwFlags &= ~WHDR_DONE;
                headers[i].dwBytesRecorded = 0;
                waveInAddBuffer(hWaveIn, &headers[i], sizeof(WAVEHDR));
            }
        }
        if (!anyReady) Sleep(10);
    }

    waveInStop(hWaveIn);
    waveInReset(hWaveIn);
    for (int i = 0; i < kNumBufs; ++i) {
        waveInUnprepareHeader(hWaveIn, &headers[i], sizeof(WAVEHDR));
    }
    waveInClose(hWaveIn);
}

bool ScrcpySession::StartRecording(const std::wstring& outputPath) {
    if (!m_recorder) return false;
    uint32_t w = m_screenWidth.load();
    uint32_t h = m_screenHeight.load();
    {
        std::lock_guard<std::mutex> lock(m_spsMutex);
        if (!m_latestSpsPps.empty()) {
            m_recorder->OnVideoPacket(m_latestSpsPps.data(), m_latestSpsPps.size(), 0, true, false);
        }
    }
    bool started = m_recorder->Start(outputPath, w, h, 60);
    if (started) {
        uint8_t msg[1] = {12}; // MSG_REQUEST_KEYFRAME
        SendControlRaw(msg, sizeof(msg));
    }
    return started;
}

std::wstring ScrcpySession::StopRecording() {
    if (!m_recorder) return {};
    std::wstring path = m_recorder->GetOutputPath();
    m_recorder->Stop();
    return path;
}

bool ScrcpySession::IsRecording() const {
    return m_recorder && m_recorder->IsRecording();
}

std::string ScrcpySession::GetRecordingDiag() const {
    return m_recorder ? m_recorder->GetDiag() : "";
}

void ScrcpySession::RunAudioLoop(uint16_t audioPort) {
    SOCKET aSock = INVALID_SOCKET;
    for (int i = 0; i < 35 && m_audioActive.load() && m_running.load(); ++i) {
        Sleep(100);
        aSock = ConnectLoopback(audioPort);
        if (aSock != INVALID_SOCKET) {
            DWORD rcvTimeoutMs = 800;
            setsockopt(aSock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&rcvTimeoutMs), sizeof(rcvTimeoutMs));
            uint8_t magic[4]{};
            if (RecvExact(aSock, magic, 4) && memcmp(magic, "AUD0", 4) == 0) {
                DWORD noTimeout = 0;
                setsockopt(aSock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&noTimeout), sizeof(noTimeout));
                break;
            }
            closesocket(aSock);
            aSock = INVALID_SOCKET;
        }
    }
    if (aSock == INVALID_SOCKET) return;

    {
        int rcvBuf = 32768;
        setsockopt(aSock, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcvBuf), sizeof(rcvBuf));
    }

    {
        std::lock_guard<std::mutex> lock(m_ctrlMutex);
        m_audioSock = aSock;
    }

    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = 48000;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 4;
    wfx.nAvgBytesPerSec = 48000 * 4;

    HANDLE hWaveEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    UINT activeOutDevId = m_waveOutDeviceId.load();
    HWAVEOUT hWaveOut = nullptr;
    DWORD_PTR cbParam = reinterpret_cast<DWORD_PTR>(hWaveEvent);
    DWORD cbFlags = hWaveEvent ? CALLBACK_EVENT : CALLBACK_NULL;
    if (waveOutOpen(&hWaveOut, activeOutDevId, &wfx, cbParam, 0, cbFlags) != MMSYSERR_NOERROR) {
        if (waveOutOpen(&hWaveOut, WAVE_MAPPER, &wfx, cbParam, 0, cbFlags) != MMSYSERR_NOERROR) {
            if (hWaveEvent) CloseHandle(hWaveEvent);
            std::lock_guard<std::mutex> lock(m_ctrlMutex);
            if (m_audioSock == aSock) {
                closesocket(m_audioSock);
                m_audioSock = INVALID_SOCKET;
            }
            return;
        }
    }

    constexpr int kNumBufs = 4;
    constexpr int kBufBytes = 4096;
    std::vector<std::vector<int16_t>> buffers(kNumBufs, std::vector<int16_t>(kBufBytes / 2));
    std::vector<WAVEHDR> headers(kNumBufs);
    for (int i = 0; i < kNumBufs; ++i) {
        headers[i].lpData = reinterpret_cast<LPSTR>(buffers[i].data());
        headers[i].dwBufferLength = kBufBytes;
        headers[i].dwFlags = WHDR_DONE;
        waveOutPrepareHeader(hWaveOut, &headers[i], sizeof(WAVEHDR));
    }

    int nextIdx = 0;
    std::vector<uint8_t> recvBuf(kBufBytes);

    int lastWavePct = -1;
    bool lastWaveMuted = false;
    while (m_audioActive.load() && m_running.load()) {
        if (!RecvExact(aSock, recvBuf.data(), kBufBytes)) break;

        if (m_recorder && m_recorder->IsRecording()) {
            m_recorder->OnAudioPcm(recvBuf.data(), kBufBytes);
        }

        // Prevent long-session audio drift/lag by draining stale queued PCM from the TCP socket
        u_long avail = 0;
        if (ioctlsocket(aSock, FIONREAD, &avail) == 0 && avail >= static_cast<u_long>(kBufBytes * 4)) {
            int drained = 0;
            while (avail >= static_cast<u_long>(kBufBytes * 2) && drained < 64 &&
                   m_audioActive.load() && m_running.load()) {
                if (!RecvExact(aSock, recvBuf.data(), kBufBytes)) break;
                if (m_recorder && m_recorder->IsRecording()) {
                    m_recorder->OnAudioPcm(recvBuf.data(), kBufBytes);
                }
                ++drained;
                if (ioctlsocket(aSock, FIONREAD, &avail) != 0) break;
            }
        }

        UINT desiredDevId = m_waveOutDeviceId.load();
        if (desiredDevId != activeOutDevId) {
            waveOutReset(hWaveOut);
            for (int i = 0; i < kNumBufs; ++i) {
                waveOutUnprepareHeader(hWaveOut, &headers[i], sizeof(WAVEHDR));
            }
            waveOutClose(hWaveOut);
            hWaveOut = nullptr;
            activeOutDevId = desiredDevId;
            if (waveOutOpen(&hWaveOut, activeOutDevId, &wfx, cbParam, 0, cbFlags) != MMSYSERR_NOERROR) {
                if (waveOutOpen(&hWaveOut, WAVE_MAPPER, &wfx, cbParam, 0, cbFlags) != MMSYSERR_NOERROR) {
                    break;
                }
            }
            for (int i = 0; i < kNumBufs; ++i) {
                headers[i].dwFlags = WHDR_DONE;
                waveOutPrepareHeader(hWaveOut, &headers[i], sizeof(WAVEHDR));
            }
            nextIdx = 0;
            lastWavePct = -1;
        }

        while ((headers[nextIdx].dwFlags & WHDR_DONE) == 0 && m_audioActive.load() && m_running.load()) {
            if (hWaveEvent) {
                WaitForSingleObject(hWaveEvent, 30);
            } else {
                Sleep(1);
            }
        }
        if (!m_audioActive.load() || !m_running.load()) break;

        bool muted = m_audioMuted.load() || !m_audioEnabled.load();
        int pct = m_audioVolPercent.load();
        if (pct != lastWavePct || muted != lastWaveMuted) {
            lastWavePct = pct;
            lastWaveMuted = muted;
            WORD ch = muted ? 0 : static_cast<WORD>((std::clamp(pct, 0, 100) * 65535) / 100);
            DWORD dwVol = (static_cast<DWORD>(ch) << 16) | ch;
            waveOutSetVolume(hWaveOut, dwVol);
        }
        float gain = muted ? 0.0f : (static_cast<float>(pct) / 100.0f);

        const int16_t* srcSamples = reinterpret_cast<const int16_t*>(recvBuf.data());
        int16_t* dstSamples = buffers[nextIdx].data();
        constexpr int kSampleCount = kBufBytes / 2;
        if (gain == 0.0f) {
            memset(dstSamples, 0, kBufBytes);
        } else if (gain >= 0.99f) {
            memcpy(dstSamples, srcSamples, kBufBytes);
        } else {
            for (int s = 0; s < kSampleCount; ++s) {
                dstSamples[s] = static_cast<int16_t>(srcSamples[s] * gain);
            }
        }

        headers[nextIdx].dwFlags &= ~WHDR_DONE;
        waveOutWrite(hWaveOut, &headers[nextIdx], sizeof(WAVEHDR));
        nextIdx = (nextIdx + 1) % kNumBufs;
    }

    waveOutReset(hWaveOut);
    for (int i = 0; i < kNumBufs; ++i) {
        waveOutUnprepareHeader(hWaveOut, &headers[i], sizeof(WAVEHDR));
    }
    waveOutClose(hWaveOut);
    if (hWaveEvent) CloseHandle(hWaveEvent);
}

void ScrcpySession::WatcherLoop() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    while (m_running.load()) {
        m_forceReconnect.store(false);
        std::string readySerial;
        std::string readyModel;

        if (m_adb && m_adb->IsAvailable()) {
            auto devices = m_adb->ListDevices();
            for (const auto& d : devices) {
                if (d.state == "device") {
                    readySerial = d.serial;
                    readyModel = d.model;
                    break;
                }
            }
        }

        if (!readySerial.empty()) {
            {
                std::lock_guard<std::mutex> lock(m_cfgMutex);
                m_activeSerial = readySerial;
                m_deviceName = readyModel;
            }
            ConnectAndStream(readySerial);
        }

        for (int i = 0; i < 15 && m_running.load() && !m_forceReconnect.load(); ++i) {
            Sleep(100);
        }
    }
    CoUninitialize();
}

bool ScrcpySession::ConnectAndStream(const std::string& serial) {
    auto setDiag = [this](const std::string& d) {
        std::lock_guard<std::mutex> lock(m_cfgMutex);
        m_lastDiag = d;
    };
    std::wstring serverJar = LocateServerPayload();
    if (serverJar.empty()) { setDiag("LocateServerPayload empty"); return false; }

    MirrorStreamConfig cfg = GetStreamConfig();
    const std::string remoteJar = "/data/local/tmp/scrcpy-server.jar";
    const std::string socketName = "msimirror_" + std::to_string(GetCurrentProcessId());

    setDiag("before PushFile");
    if (!m_adb->PushFile(serial, serverJar, remoteJar)) { setDiag("PushFile failed"); return false; }
    setDiag("before ForwardTcp");
    if (!m_adb->ForwardTcp(serial, cfg.localPort, socketName)) { setDiag("ForwardTcp failed"); return false; }
    uint16_t audioPort = static_cast<uint16_t>(cfg.localPort + 1);
    m_adb->ForwardTcp(serial, audioPort, socketName + "_audio");

    setDiag("before Spawn");
    m_serverProc = m_adb->SpawnServerProcess(serial, remoteJar, cfg.maxSize, cfg.bitRate, cfg.maxFps, socketName, cfg.enableAudio);
    if (!m_serverProc) {
        setDiag("SpawnServerProcess failed");
        m_adb->RemoveForwardTcp(serial, cfg.localPort);
        m_adb->RemoveForwardTcp(serial, audioPort);
        return false;
    }

    SOCKET vidSock = INVALID_SOCKET;
    SOCKET ctlSock = INVALID_SOCKET;

    for (int attempt = 0; attempt < 40 && m_running.load(); ++attempt) {
        Sleep(100);
        setDiag("connect attempt " + std::to_string(attempt));
        vidSock = ConnectLoopback(cfg.localPort);
        if (vidSock != INVALID_SOCKET) {
            DWORD rcvTimeoutMs = 1500;
            setsockopt(vidSock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&rcvTimeoutMs), sizeof(rcvTimeoutMs));
            setDiag("recv dummy attempt " + std::to_string(attempt));
            uint8_t dummy = 0;
            int rr = recv(vidSock, reinterpret_cast<char*>(&dummy), 1, 0);
            if (rr == 1) {
                setDiag("connect ctl attempt " + std::to_string(attempt));
                ctlSock = ConnectLoopback(cfg.localPort);
                if (ctlSock != INVALID_SOCKET) {
                    setDiag("Sockets ok at attempt " + std::to_string(attempt));
                    break;
                }
            } else {
                setDiag("recv dummy failed attempt " + std::to_string(attempt) + " rr=" + std::to_string(rr) + " wsa=" + std::to_string(WSAGetLastError()));
            }
            closesocket(vidSock);
            vidSock = INVALID_SOCKET;
        }
    }

    if (vidSock == INVALID_SOCKET) {
        setDiag("vidSock connect failed");
        CloseSockets();
        m_adb->RemoveForwardTcp(serial, cfg.localPort);
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(m_ctrlMutex);
        m_videoSock = vidSock;
        m_ctrlSock = ctlSock;
    }

    // Read 64-byte device name + 12-byte codec header
    uint8_t nameBuf[64]{};
    uint8_t metaBuf[12]{};
    if (!RecvExact(vidSock, nameBuf, 64) || !RecvExact(vidSock, metaBuf, 12)) {
        setDiag("metadata read failed");
        CloseSockets();
        m_adb->RemoveForwardTcp(serial, cfg.localPort);
        return false;
    }

    // Set 500 ms receive timeout so the client-side RESET_VIDEO watchdog can detect silent encoder stalls
    DWORD watchdogTimeoutMs = 500;
    setsockopt(vidSock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&watchdogTimeoutMs), sizeof(watchdogTimeoutMs));

    nameBuf[63] = 0;
    std::string modelName(reinterpret_cast<char*>(nameBuf));
    uint32_t initW = ReadBE32(metaBuf + 4);
    uint32_t initH = ReadBE32(metaBuf + 8);
    if (initW == 0 || initW > 8192) initW = 1080;
    if (initH == 0 || initH > 8192) initH = 2400;

    m_screenWidth.store(static_cast<uint16_t>(initW));
    m_screenHeight.store(static_cast<uint16_t>(initH));
    {
        std::lock_guard<std::mutex> lock(m_cfgMutex);
        if (!modelName.empty()) m_deviceName = modelName;
    }

    H264Decoder decoder;
    if (!decoder.Initialize(m_renderer, initW, initH)) {
        setDiag("H264Decoder init failed");
        CloseSockets();
        m_adb->RemoveForwardTcp(serial, cfg.localPort);
        return false;
    }

    m_connected.store(true);
    setDiag("streaming active");
    if (cfg.enableAudio) {
        std::lock_guard<std::mutex> jlock(m_audioJoinMutex);
        if (m_audioThread.joinable()) {
            m_audioActive.store(false);
            m_audioThread.join();
        }
        m_audioActive.store(true);
        m_audioThread = std::thread(&ScrcpySession::RunAudioLoop, this, static_cast<uint16_t>(cfg.localPort + 1));
    }
    if (m_usePcMic.load()) {
        std::lock_guard<std::mutex> jlock(m_audioJoinMutex);
        if (m_micThread.joinable()) {
            m_micActive.store(false);
            m_micThread.join();
        }
        m_micActive.store(true);
        m_micThread = std::thread(&ScrcpySession::RunMicLoop, this);
    }
    m_adb->SendAndroidKeyEvent(serial, 224); // Wake screen if asleep so live mirror is visible immediately
    if (m_statusCb) {
        m_statusCb(true, serial, GetDeviceName(), initW, initH);
    }

    std::vector<uint8_t> packetBuf(512 * 1024);
    uint8_t hdr[12]{};
    constexpr uint64_t kFlagConfig = 1ULL << 63;
    constexpr uint64_t kFlagKeyFrame = 1ULL << 62;
    ULONGLONG lastFrameTick = GetTickCount64();
    ULONGLONG lastResetSentTick = 0;

    while (m_running.load() && !m_forceReconnect.load()) {
        bool timedOut = false;
        if (!RecvHeaderWithTimeout(vidSock, hdr, 12, timedOut)) {
            if (timedOut) {
                ULONGLONG now = GetTickCount64();
                if (now - lastFrameTick >= 3000 && now - lastResetSentTick >= 3000) {
                    lastResetSentTick = now;
                    m_videoResetCount.fetch_add(1);
                    setDiag("watchdog RESET_VIDEO triggered");
                    if (!SendResetVideo()) {
                        break;
                    }
                }
                if (now - lastFrameTick >= 10000) {
                    setDiag("video stream stalled >10s, reconnecting");
                    break;
                }
                continue;
            }
            break;
        }
        lastFrameTick = GetTickCount64();

        uint64_t ptsAndFlags = ReadBE64(hdr);
        uint32_t pktSize = ReadBE32(hdr + 8);
        if (pktSize == 0 || pktSize > 32 * 1024 * 1024) break;

        if (packetBuf.size() < pktSize) {
            packetBuf.resize(pktSize);
        }
        if (!RecvExact(vidSock, packetBuf.data(), pktSize)) break;

        bool isConfig = (ptsAndFlags & kFlagConfig) != 0;
        bool isKeyFrame = (ptsAndFlags & kFlagKeyFrame) != 0;
        int64_t ptsUs = static_cast<int64_t>(ptsAndFlags & 0x3FFFFFFFFFFFFFFFULL);
        if (isConfig) {
            std::lock_guard<std::mutex> lock(m_spsMutex);
            m_latestSpsPps.assign(packetBuf.data(), packetBuf.data() + pktSize);
        }
        if (m_recorder) {
            m_recorder->OnVideoPacket(packetBuf.data(), pktSize, ptsUs, isConfig, isKeyFrame);
        }
        if (GetStreamConfig().enableVideo) {
            decoder.DecodePacket(packetBuf.data(), pktSize, ptsUs, isConfig);
        }

        uint32_t curW = m_renderer->GetVideoWidth();
        uint32_t curH = m_renderer->GetVideoHeight();
        if (curW > 0 && curH > 0) {
            uint16_t prevW = m_screenWidth.exchange(static_cast<uint16_t>(curW));
            uint16_t prevH = m_screenHeight.exchange(static_cast<uint16_t>(curH));
            if ((prevW != curW || prevH != curH) && m_statusCb) {
                m_statusCb(true, serial, GetDeviceName(), curW, curH);
            }
        }
    }

    m_connected.store(false);
    m_renderer->ClearVideoStream();
    decoder.Shutdown();
    CloseSockets();
    m_adb->RemoveForwardTcp(serial, cfg.localPort);
    m_adb->RemoveForwardTcp(serial, static_cast<uint16_t>(cfg.localPort + 1));

    if (m_statusCb && m_running.load()) {
        m_statusCb(false, "", "", 0, 0);
    }
    return true;
}

bool ScrcpySession::SendControlRaw(const uint8_t* bytes, size_t len) {
    std::lock_guard<std::mutex> lock(m_ctrlMutex);
    if (m_ctrlSock == INVALID_SOCKET) return false;
    size_t sent = 0;
    while (sent < len) {
        int r = send(m_ctrlSock, reinterpret_cast<const char*>(bytes + sent), static_cast<int>(len - sent), 0);
        if (r <= 0) return false;
        sent += static_cast<size_t>(r);
    }
    return true;
}

bool ScrcpySession::SendTouchEvent(uint8_t action, uint64_t pointerId, int32_t x, int32_t y, uint16_t pressure) {
    uint8_t msg[32]{};
    msg[0] = 2; // SC_CONTROL_MSG_TYPE_INJECT_TOUCH_EVENT
    msg[1] = action;
    WriteBE64(msg + 2, pointerId);
    WriteBE32(msg + 10, static_cast<uint32_t>(x));
    WriteBE32(msg + 14, static_cast<uint32_t>(y));
    WriteBE16(msg + 18, m_screenWidth.load());
    WriteBE16(msg + 20, m_screenHeight.load());
    WriteBE16(msg + 22, pressure);
    WriteBE32(msg + 24, 0); // actionButton = 0 for touchscreen events
    WriteBE32(msg + 28, 0); // buttons = 0 so mouse button flags don't interfere with touch routing
    return SendControlRaw(msg, sizeof(msg));
}

bool ScrcpySession::SendKeycodeEvent(uint8_t action, int32_t androidKeycode, int32_t repeat, int32_t metaState) {
    uint8_t msg[14]{};
    msg[0] = 0; // SC_CONTROL_MSG_TYPE_INJECT_KEYCODE
    msg[1] = action;
    WriteBE32(msg + 2, static_cast<uint32_t>(androidKeycode));
    WriteBE32(msg + 6, static_cast<uint32_t>(repeat));
    WriteBE32(msg + 10, static_cast<uint32_t>(metaState));
    return SendControlRaw(msg, sizeof(msg));
}

bool ScrcpySession::SendScrollEvent(int32_t x, int32_t y, int16_t hScroll, int16_t vScroll) {
    uint8_t msg[21]{};
    msg[0] = 3; // SC_CONTROL_MSG_TYPE_INJECT_SCROLL_EVENT
    WriteBE32(msg + 1, static_cast<uint32_t>(x));
    WriteBE32(msg + 5, static_cast<uint32_t>(y));
    WriteBE16(msg + 9, m_screenWidth.load());
    WriteBE16(msg + 11, m_screenHeight.load());
    WriteBE16(msg + 13, static_cast<uint16_t>(hScroll));
    WriteBE16(msg + 15, static_cast<uint16_t>(vScroll));
    WriteBE32(msg + 17, 0);
    return SendControlRaw(msg, sizeof(msg));
}

bool ScrcpySession::SendBackOrScreenOn() {
    uint8_t down[2] = {4, 0};
    uint8_t up[2] = {4, 1};
    bool ok = SendControlRaw(down, 2);
    SendControlRaw(up, 2);
    return ok;
}

bool ScrcpySession::SendRotateDevice() {
    uint8_t msg[1] = {11};
    return SendControlRaw(msg, 1);
}

bool ScrcpySession::SendSetDisplayPower(bool on) {
    uint8_t msg[2] = {10, static_cast<uint8_t>(on ? 1 : 0)};
    return SendControlRaw(msg, 2);
}

bool ScrcpySession::SendResetVideo() {
    uint8_t msg[1] = {17}; // SC_CONTROL_MSG_TYPE_RESET_VIDEO
    return SendControlRaw(msg, 1);
}
