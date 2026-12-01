#include "scrcpy_session/scrcpy_helpers.h"

namespace fs = std::filesystem;
using namespace scrcpy_detail;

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

    // Reset receive timeout to blocking for continuous video stream
    DWORD noTimeout = 0;
    setsockopt(vidSock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&noTimeout), sizeof(noTimeout));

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

    while (m_running.load() && !m_forceReconnect.load()) {
        if (!RecvExact(vidSock, hdr, 12)) break;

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


