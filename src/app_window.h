#pragma once
#include <windows.h>
#include "json.h"
#include "adb_client.h"
#include <memory>
#include <string>
#include <vector>
#include <mutex>
#include <atomic>

class D3D11Renderer;
class AdbClient;
class ScrcpySession;
class InputEngine;
class WebViewHost;

class AppWindow {
public:
    AppWindow();
    ~AppWindow();

    bool Create(HINSTANCE hInstance, int nCmdShow, bool selfTestMode = false, const std::wstring& selfTestOut = {}, bool verifyFeatures = false);
    int RunMessageLoop();

private:
    static LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK ViewportWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK HudWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    LRESULT HandleMainMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleViewportMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleHudMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void UpdateLayout();
    void SyncOverlayBoundsAndRegion();
    void SyncHudOverlay();
    void UpdateDetectedCategory();
    void HandleWebMessage(const json::Value& msg);
    void BroadcastFullState();
    void SendToast(const std::string& text);

    void ToggleFullscreen();
    void SetPinToTop(bool pin);
    void SetFixWindowSize(bool fix);
    void PromptAndInstallApk();
    void InstallApkFileAsync(const std::wstring& apkPath);
    void TakeScreenshot();
    void ToggleScreenRecording();
    void OpenMediaFolder();

    void FetchAppsAsync(const std::string& serial, bool forceRefresh = false);
    void LoadCachedApps(const std::string& serial);
    void SaveCachedApps(const std::string& serial, const std::vector<AndroidAppInfo>& apps);
    void LoadCustomGames();
    void SaveCustomGames();
    void LoadSettings();
    void SaveSettings();
    void ApplySettingsToDeviceAndStream(const json::Value& prevSettings);
    void RefreshAudioDevices();
    void UpdateDiscordPresence(const std::string& activityText);
    bool IsPinnedGame(const std::string& pkg) const;
    json::Value BuildAppsPayload() const;
    void BroadcastApps();
    bool HandleConfiguredShortcut(UINT vk, bool ctrl, bool shift, bool alt);

    int ScaledPx(int logicalPx) const;
    std::wstring GetCapturesDir() const;
    std::wstring GetConfigDir() const;

    HINSTANCE m_hInst{nullptr};
    HWND m_hwnd{nullptr};
    HWND m_viewportHwnd{nullptr};
    HWND m_overlayHwnd{nullptr};
    HWND m_hudHwnd{nullptr};
    ULONG_PTR m_gdiplusToken{0};

    std::unique_ptr<D3D11Renderer> m_renderer;
    std::unique_ptr<AdbClient> m_adb;
    std::unique_ptr<ScrcpySession> m_session;
    std::unique_ptr<InputEngine> m_input;
    std::unique_ptr<WebViewHost> m_webview;

    UINT m_dpi{96};
    bool m_sidebarOpen{true};
    bool m_pinToTop{false};
    bool m_fixWindowSize{false};
    bool m_fullscreen{false};
    bool m_controlsEditorOpen{false};
    bool m_scriptEditingOpen{false};
    json::Value m_editorDraftJson;
    std::string m_editorSelectedId;
    std::string m_editorHoverNodeKey;
    std::string m_editorHoverBtnKey;
    bool m_hudTrackingLeave{false};
    bool m_dragGhostActive{false};
    std::string m_dragGhostKind;
    float m_dragGhostNormX{0.5f};
    float m_dragGhostNormY{0.5f};

    struct EditorHitTarget {
        std::string kind;
        std::string id;
        std::string ownerNodeKey;
        std::string label;
        float normX{0.5f};
        float normY{0.5f};
        RECT rc{};
        RECT hoverRc{};
    };
    std::vector<EditorHitTarget> m_editorHitTargets;
    RECT m_editorCanvasRect{};
    double m_editorSubX{0.0};
    double m_editorSubY{0.0};
    double m_editorSubW{1.0};
    double m_editorSubH{1.0};
    std::string m_editorDragKind;
    std::string m_editorDragId;
    POINT m_editorDragStartPt{};
    bool m_editorDragMoved{false};
    float m_editorDragOrigX{0.0f};
    float m_editorDragOrigY{0.0f};
    float m_editorDragOrigW{0.0f};
    float m_editorDragOrigH{0.0f};
    bool m_muted{false};
    int m_volume{80};
    bool m_airplaneMode{false};
    bool m_ecoMode{false};
    bool m_ecoSound{false};
    int m_ecoFps{5};
    bool m_onScreenControls{false};
    int m_controlsOpacity{65};

    WINDOWPLACEMENT m_savedPlacement{sizeof(WINDOWPLACEMENT)};
    std::vector<RECT> m_dynamicHitRects;
    bool m_modalCoversAll{false};
    RECT m_currentViewportRect{};

    std::string m_viewMode{"home"}; // "home" (Games + docked mirror) or "mirror" (full viewport)
    int m_mirrorDockLogicalW{290};
    int m_mirrorDockLogicalTop{32};
    int m_mirrorDockLogicalH{617};
    std::wstring m_uiFolder;
    mutable std::mutex m_appsMutex;
    std::vector<AndroidAppInfo> m_installedApps;
    std::vector<std::string> m_pinnedGamePkgs;
    std::string m_appsLoadedSerial;
    bool m_appsLoading{false};
    ULONGLONG m_lastAdbVolumeTick{0};
    std::string m_lastPkgSignature;
    std::string m_deviceSettingsAppliedSerial;
    bool m_pkgPollInFlight{false};
    bool m_batteryPollInFlight{false};
    bool m_lastVideoLandscape{false};
    bool m_hasSavedPortraitRect{false};
    RECT m_savedPortraitRect{};
    int m_batteryLevel{-1};
    double m_batteryTempC{0.0};

    json::Value m_settings;
    std::vector<std::string> m_speakerNames;
    std::vector<std::string> m_micNames;
    std::vector<std::string> m_detectedEncoders;
    bool m_autoRecordStartedForSerial{false};
    HCURSOR m_msiRedCursor{nullptr};
    std::string m_activeGameLabel;
    std::string m_activeGamePkg;
    std::string m_detectedCategory{"general"};
    bool m_fgPollInFlight{false};
    std::mutex m_discordMutex;
    HANDLE m_discordPipe{INVALID_HANDLE_VALUE};
    bool m_discordHandshakeDone{false};

    // Self-test automation support
    std::atomic<bool> m_alive{true};
    std::atomic<int> m_bgWorkers{0};
    bool m_selfTestMode{false};
    bool m_verifyFeatures{false};
    int m_verifyStage{0};
    ULONGLONG m_verifyStageTick{0};
    bool m_recTestOk{false};
    uint64_t m_recTestBytes{0};
    bool m_shotTestOk{false};
    bool m_uiInitialized{false};
    bool m_uiReadyMsgReceived{false};
    std::string m_lastJsError;
    ULONGLONG m_selfTestReadyTick{0};
    std::wstring m_selfTestOutPath;
};
