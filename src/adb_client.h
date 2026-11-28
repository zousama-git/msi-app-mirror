#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <mutex>

struct AdbDeviceInfo {
    std::string serial;
    std::string state; // "device", "offline", "unauthorized"
    std::string model;
};

struct AndroidAppInfo {
    std::string packageName;
    std::string label;
    bool isGame{false};
    std::string iconRelPath; // e.g. "app_icons/com.dts.freefireth.png"
};

struct BatteryTelemetry {
    int level{-1};
    double tempC{0.0};
    bool valid{false};
};

class AdbClient {
public:
    AdbClient();
    ~AdbClient();

    bool FindAdbExecutable();
    void SetCustomAdbPath(const std::wstring& path);
    std::wstring GetAdbPath() const { return m_adbPath; }
    bool IsAvailable() const { return !m_adbPath.empty(); }

    std::vector<AdbDeviceInfo> ListDevices();
    bool ConnectWireless(const std::string& hostPort, std::string& outMessage);

    bool PushFile(const std::string& serial, const std::wstring& localPath, const std::string& remotePath);
    bool ForwardTcp(const std::string& serial, uint16_t localPort, const std::string& remoteAbstract);
    void RemoveForwardTcp(const std::string& serial, uint16_t localPort);

    HANDLE SpawnServerProcess(const std::string& serial, const std::string& remoteJarPath,
                              int maxSize, int bitRate, int maxFps, const std::string& socketName, bool enableAudio = true);
    void KillRemoteServers(const std::string& serial);

    // App launcher inventory, launching, & recent tasks
    std::vector<AndroidAppInfo> FetchInstalledAppsWithIcons(
        const std::string& serial,
        const std::wstring& serverJarPath,
        const std::wstring& iconOutputDir);
    bool LaunchApp(const std::string& serial, const std::string& packageName);
    std::string GetForegroundPackage(const std::string& serial);
    std::vector<std::string> GetRecentPackages(const std::string& serial);
    bool ForceStopApp(const std::string& serial, const std::string& packageName);
    std::string QueryPackageSignature(const std::string& serial);

    // Sidebar device actions
    bool InstallApk(const std::string& serial, const std::wstring& apkPath, std::string& outMessage);
    int TrimMemory(const std::string& serial);
    int ClearAppCaches(const std::string& serial);
    bool SetAirplaneMode(const std::string& serial, bool enabled);
    bool SetRotationMode(const std::string& serial, const std::string& mode);
    bool SetDeviceVolume(const std::string& serial, int volumePercent, bool muted);
    int GetDeviceVolumePercent(const std::string& serial);
    bool SendAndroidKeyEvent(const std::string& serial, int keycode);

    // Settings & diagnostics actions
    BatteryTelemetry GetBatteryTelemetry(const std::string& serial);
    bool SetPerformanceMode(const std::string& serial, bool enabled);
    bool SetFastAnimations(const std::string& serial, bool enabled);
    bool SetCustomDisplaySize(const std::string& serial, int width, int height);
    bool SetCustomDensity(const std::string& serial, int dpi);
    bool SetPointerSpeed(const std::string& serial, int speed);
    bool SetTapSoundEnabled(const std::string& serial, bool enabled);
    bool SetShowTouches(const std::string& serial, bool enabled);
    bool SetPointerLocation(const std::string& serial, bool enabled);
    std::vector<std::string> ListVideoEncoders(const std::string& serial);
    std::string GetAdbClientVersion();
    bool SendFileToDevice(const std::string& serial, const std::wstring& localPath, std::string& outRemotePath);
    bool RestartAdbServer();

    bool StartScreenRecording(const std::string& serial);
    bool StopScreenRecording(const std::string& serial, const std::wstring& localMp4Out);
    bool IsRecording() const { return m_recordingActive; }

private:
    bool RunCommand(const std::wstring& args, std::string& stdOut, DWORD timeoutMs = 10000);
    std::wstring BuildSerialPrefix(const std::string& serial) const;
    int64_t QueryDeviceMemAvailableMB(const std::string& serial);

    std::wstring m_adbPath;
    std::mutex m_recordMutex;
    HANDLE m_recordProc{nullptr};
    std::string m_recordSerial;
    bool m_recordingActive{false};
};
