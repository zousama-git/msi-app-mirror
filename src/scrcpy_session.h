#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <cstdint>
#include <string>
#include <thread>
#include <atomic>
#include <mutex>
#include <functional>

class AdbClient;
class D3D11Renderer;
class H264Decoder;
class Mp4Recorder;

struct MirrorStreamConfig {
    int maxSize{1920};
    int bitRate{12000000};
    int maxFps{120};
    uint16_t localPort{27183};
    bool enableVideo{true};
    bool enableAudio{true};
};

class ScrcpySession {
public:
    using StatusCallback = std::function<void(bool connected, const std::string& serial, const std::string& deviceName, uint32_t width, uint32_t height)>;

    ScrcpySession(AdbClient* adb, D3D11Renderer* renderer);
    ~ScrcpySession();

    void StartAutoConnect(StatusCallback onStatusChanged);
    void Stop();

    void UpdateStreamConfig(const MirrorStreamConfig& cfg);
    MirrorStreamConfig GetStreamConfig() const;

    bool IsConnected() const { return m_connected.load(); }
    std::string GetLastDiag() const;
    std::string GetActiveSerial() const;
    std::string GetDeviceName() const;
    uint16_t GetScreenWidth() const { return m_screenWidth.load(); }
    uint16_t GetScreenHeight() const { return m_screenHeight.load(); }

    // Low-latency scrcpy binary control protocol senders
    bool SendTouchEvent(uint8_t action, uint64_t pointerId, int32_t x, int32_t y, uint16_t pressure);
    bool SendKeycodeEvent(uint8_t action, int32_t androidKeycode, int32_t repeat = 0, int32_t metaState = 0);
    bool SendScrollEvent(int32_t x, int32_t y, int16_t hScroll, int16_t vScroll);
    bool SendBackOrScreenOn();
    bool SendRotateDevice();
    bool SendSetDisplayPower(bool on);
    bool SendResetVideo();

    uint32_t GetVideoResetCount() const { return m_videoResetCount.load(); }

    void RequestReconnect();
    void SetAudioOutputVolume(int volumePercent, bool muted);
    void SetAudioEnabled(bool enabled);
    void SetWaveOutDeviceId(UINT deviceId);
    void SetWaveInDeviceId(UINT deviceId, bool usePcMic);

    // Native Windows MP4 recording from live H.264 + PCM stream
    bool StartRecording(const std::wstring& outputPath);
    std::wstring StopRecording();
    bool IsRecording() const;
    std::string GetRecordingDiag() const;

private:
    void WatcherLoop();
    bool ConnectAndStream(const std::string& serial);
    void RunAudioLoop(uint16_t audioPort);
    void RunMicLoop();
    bool SendControlRaw(const uint8_t* bytes, size_t len);
    void CloseSockets();

    AdbClient* m_adb{nullptr};
    D3D11Renderer* m_renderer{nullptr};
    StatusCallback m_statusCb;

    mutable std::mutex m_cfgMutex;
    MirrorStreamConfig m_config{};
    std::string m_activeSerial;
    std::string m_deviceName;
    std::string m_lastDiag;

    std::mutex m_ctrlMutex;
    SOCKET m_videoSock{INVALID_SOCKET};
    SOCKET m_ctrlSock{INVALID_SOCKET};
    SOCKET m_audioSock{INVALID_SOCKET};
    HANDLE m_serverProc{nullptr};
    std::atomic<int> m_audioVolPercent{80};
    std::atomic<bool> m_audioMuted{false};
    std::atomic<bool> m_audioEnabled{true};
    std::atomic<UINT> m_waveOutDeviceId{0xFFFFFFFFu}; // WAVE_MAPPER
    std::atomic<UINT> m_waveInDeviceId{0xFFFFFFFFu};  // WAVE_MAPPER
    std::atomic<bool> m_usePcMic{false};
    std::atomic<bool> m_audioActive{false};
    std::atomic<bool> m_micActive{false};
    std::mutex m_audioJoinMutex;
    std::thread m_audioThread;
    std::thread m_micThread;

    std::unique_ptr<Mp4Recorder> m_recorder;
    std::mutex m_spsMutex;
    std::vector<uint8_t> m_latestSpsPps;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_connected{false};
    std::atomic<bool> m_forceReconnect{false};
    std::atomic<uint16_t> m_screenWidth{1080};
    std::atomic<uint16_t> m_screenHeight{2400};
    std::atomic<uint32_t> m_videoResetCount{0};

    std::thread m_watcherThread;
};
