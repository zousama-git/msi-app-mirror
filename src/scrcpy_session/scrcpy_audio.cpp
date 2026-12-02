#include "scrcpy_session/scrcpy_helpers.h"

namespace fs = std::filesystem;
using namespace scrcpy_detail;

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

    UINT activeOutDevId = m_waveOutDeviceId.load();
    HWAVEOUT hWaveOut = nullptr;
    if (waveOutOpen(&hWaveOut, activeOutDevId, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        if (waveOutOpen(&hWaveOut, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
            std::lock_guard<std::mutex> lock(m_ctrlMutex);
            if (m_audioSock == aSock) {
                closesocket(m_audioSock);
                m_audioSock = INVALID_SOCKET;
            }
            return;
        }
    }

    constexpr int kNumBufs = 6;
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

        UINT desiredDevId = m_waveOutDeviceId.load();
        if (desiredDevId != activeOutDevId) {
            waveOutReset(hWaveOut);
            for (int i = 0; i < kNumBufs; ++i) {
                waveOutUnprepareHeader(hWaveOut, &headers[i], sizeof(WAVEHDR));
            }
            waveOutClose(hWaveOut);
            hWaveOut = nullptr;
            activeOutDevId = desiredDevId;
            if (waveOutOpen(&hWaveOut, activeOutDevId, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
                if (waveOutOpen(&hWaveOut, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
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

        if (m_recorder && m_recorder->IsRecording()) {
            m_recorder->OnAudioPcm(recvBuf.data(), kBufBytes);
        }

        int waitSpins = 0;
        while ((headers[nextIdx].dwFlags & WHDR_DONE) == 0 && m_audioActive.load() && waitSpins < 20) {
            Sleep(2);
            ++waitSpins;
        }
        if (!m_audioActive.load()) break;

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
}


