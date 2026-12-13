#pragma once
#include <windows.h>
#include "json.h"
#include <cstdint>
#include <string>
#include <vector>
#include <map>
#include <mutex>
#include <thread>
#include <atomic>

class ScrcpySession;
class D3D11Renderer;
class AdbClient;

struct KeyTapBinding {
    std::string id;
    std::string kind{"tap"}; // "tap", "repeat", "freelook", "script"
    int vkCode{0};
    std::string label;
    float normX{0.5f};
    float normY{0.5f};
    int repeatCount{5};
    std::string scriptText{"tap 50 50\nWAIT 50"};
    bool showKeys{true};
    uint64_t pointerId{20};
    bool held{false};
};

struct AimPanShootConfig {
    bool enabled{false};
    int startStopVk{VK_XBUTTON2};
    std::string startStopLabel{"X button2"};
    int suspendVk{'X'};
    std::string suspendLabel{"X"};
    float x{0.8331f};
    float y{0.5185f};
    float sensX{1.30f};
    float sensY{1.70f};
    int tweaks{808016450};
    bool accel{false};
    bool crosshair{false};
    std::string crosshairStyle{"Cross"};
    int crosshairSize{1};
    int crosshairOpacity{100};
    std::string crosshairColor{"#FFFFFF"};
    bool fireEnabled{true};
    float fireX{0.1218f};
    float fireY{0.4683f};
    bool lookAroundEnabled{false};
    float freeLookX{-1.0f};
    float freeLookY{-1.0f};
    int freeLookVk{0};
    std::string freeLookLabel;
    bool showKeys{true};
};

struct ControlProfile {
    std::string name{"Standard"};
    std::string category{"fps"}; // "general" or "fps"
    bool builtIn{false};
    bool dpadEnabled{true};
    float dpadX{0.18f};
    float dpadY{0.74f};
    float dpadRadius{0.085f};
    float aimZoneX{0.50f};
    float aimZoneY{0.00f};
    float aimZoneW{0.50f};
    float aimZoneH{1.00f};
    std::vector<std::string> boundPackages;
    AimPanShootConfig aim{};
    std::vector<KeyTapBinding> taps;
};

struct MacroStep {
    uint32_t delayMs{0};
    std::string kind; // "touch" or "key"
    int action{0};    // 0=down, 1=up, 2=move
    float normX{0.0f};
    float normY{0.0f};
    int keycode{0};
};

struct MacroDefinition {
    std::string id;
    std::string name;
    std::string createdAt;
    std::string lastRunAt;
    std::vector<MacroStep> steps;
};

class InputEngine {
public:
    InputEngine(ScrcpySession* session, D3D11Renderer* renderer, AdbClient* adb);
    ~InputEngine();

    // Viewport mouse & raw gaming input
    void OnMouseDown(HWND viewportHwnd, int x, int y, bool rightButton);
    void OnMouseButtonDown(HWND viewportHwnd, int x, int y, UINT vkButton);
    void OnMouseButtonUp(HWND viewportHwnd, int x, int y, UINT vkButton);
    void OnMouseMove(HWND viewportHwnd, int x, int y);
    void OnMouseUp(HWND viewportHwnd, int x, int y, bool rightButton);
    void OnMouseWheel(int x, int y, int wheelDelta);
    void OnRawMouseDelta(HWND viewportHwnd, LONG dx, LONG dy);

    bool OnKeyDown(HWND viewportHwnd, UINT vk, bool isRepeat);
    bool OnKeyUp(HWND viewportHwnd, UINT vk);

    void PollGamepad();

    // Game controls & profile management (Keyboard + Mouse)
    void SetGameControlsEnabled(bool enabled);
    bool IsGameControlsEnabled() const { return m_gameControlsEnabled.load(); }
    void SetScheme(const std::string& schemeName);
    void SelectProfileForPackage(const std::string& pkg);
    void ClearAllMacros();
    bool ReplaceProfilesFromJson(const json::Value& profilesArr, const std::string& active);
    std::string GetScheme() const;
    std::string GetCategory() const;
    void SetCategory(const std::string& category);
    void SetSensitivity(float sx, float sy);
    void SetMouseAimLock(HWND viewportHwnd, bool locked);
    bool IsMouseAimLocked() const { return m_mouseAimLocked.load(); }
    bool IsAimEnabled() const;
    void SetActiveForegroundPackage(const std::string& pkg);
    bool IsProfileActiveForForeground() const;
    void GetOverlaySnapshot(bool& dpadEnabled, float& dpadX, float& dpadY,
                            AimPanShootConfig& outAim, std::vector<KeyTapBinding>& outTaps) const;

    void LoadProfilesFromDisk(const std::wstring& path);
    void SaveProfilesToDisk() const;
    json::Value ExportBindingsJson() const;
    json::Value ExportProfilesJson() const;
    void ImportBindingsJson(const json::Value& obj);
    bool ImportProfileJson(const json::Value& profileObj);
    bool CreateProfile(const std::string& name, const std::string& category = "general");
    bool RenameProfile(const std::string& oldName, const std::string& newName);
    bool DuplicateProfile(const std::string& srcName, const std::string& newName);
    bool DeleteProfile(const std::string& name);
    void ResetActiveProfile();
    void ResetAllProfilesToDefault();

    // Android Navigation shortcuts
    void TriggerAndroidBack();
    void TriggerAndroidHome();
    void TriggerAndroidRecents();

    // Macro Recording & Playback
    void LoadMacrosFromDisk(const std::wstring& path);
    void SaveMacrosToDisk(const std::wstring& path) const;
    json::Value ExportMacrosJson() const;
    json::Value ExportMacroLogsJson() const;

    void StartMacroRecording();
    MacroDefinition StopMacroRecording(const std::string& customName = {});
    bool IsRecordingMacro() const { return m_recordingMacro.load(); }
    size_t GetRecordedStepCount() const;

    bool PlayMacroById(const std::string& id);
    void StopMacroPlayback();
    bool DeleteMacroById(const std::string& id);
    bool RenameMacroById(const std::string& id, const std::string& newName);
    bool ImportMacroJson(const json::Value& macroObj);

private:
    void InitBuiltInProfiles();
    ControlProfile MakeDefaultStandardProfile();
    ControlProfile MakeEmptyProfile(const std::string& name);
    bool IsProfileActiveForForegroundLocked() const;
    void ApplyProfileLocked(const ControlProfile& p);

    void UpdateWasdJoystick();
    void SendNormalizedTouch(uint8_t action, uint64_t pointerId, float normX, float normY);
    void ExecuteScriptText(const std::string& scriptText);
    void RecordStep(const std::string& kind, int action, float normX, float normY, int keycode);
    void AppendMacroLog(const std::string& entry);
    int MapWinVkToAndroidKeycode(UINT vk) const;

    ScrcpySession* m_session{nullptr};
    D3D11Renderer* m_renderer{nullptr};
    AdbClient* m_adb{nullptr};

    std::atomic<bool> m_gameControlsEnabled{true};
    std::atomic<bool> m_mouseAimLocked{false};
    bool m_aimSuspendedByKey{false};
    std::string m_activeScheme{"Standard"};

    bool m_leftMouseDown{false};
    bool m_wasdState[4]{false, false, false, false}; // W, A, S, D
    bool m_wasdActive{false};
    float m_dpadCenterX{0.18f};
    float m_dpadCenterY{0.74f};
    float m_dpadRadius{0.085f};
    bool m_dpadEnabled{true};

    float m_aimPxX{700.0f};
    float m_aimPxY{420.0f};
    bool m_aimTouchActive{false};
    int64_t m_aimLastSendQpc{0};
    float m_aimPendingDx{0.0f};
    float m_aimPendingDy{0.0f};
    float m_aimZoneX{0.50f};
    float m_aimZoneY{0.00f};
    float m_aimZoneW{0.50f};
    float m_aimZoneH{1.00f};
    std::vector<std::string> m_boundPackages;
    std::string m_activeForegroundPkg;
    AimPanShootConfig m_aimConfig{};

    mutable std::mutex m_bindMutex;
    std::vector<KeyTapBinding> m_bindings;
    std::vector<ControlProfile> m_profiles;
    std::wstring m_profilesFilePath;

    // Repeated tap active threads
    std::atomic<bool> m_repeatStop{false};

    // Macro state
    mutable std::mutex m_macroMutex;
    std::vector<MacroDefinition> m_macros;
    std::vector<std::string> m_macroLogs;
    std::vector<MacroStep> m_recordedSteps;
    std::atomic<bool> m_recordingMacro{false};
    std::atomic<bool> m_playingMacro{false};
    ULONGLONG m_lastMacroStepTick{0};
    std::thread m_macroThread;
    std::wstring m_macrosFilePath;
};
