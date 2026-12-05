#include "app_window/app_window_helpers.h"

namespace fs = std::filesystem;
using namespace appwin_detail;

AppWindow::AppWindow() = default;

AppWindow::~AppWindow() {
    m_alive.store(false);
    for (int i = 0; i < 60 && m_bgWorkers.load() > 0; ++i) {
        Sleep(25);
    }
    if (m_session) m_session->Stop();
    if (m_webview) m_webview->Shutdown();
    if (m_renderer) m_renderer->Shutdown();
    if (m_msiRedCursor) {
        DestroyCursor(m_msiRedCursor);
        m_msiRedCursor = nullptr;
    }
    if (m_discordPipe != INVALID_HANDLE_VALUE) {
        CloseHandle(m_discordPipe);
        m_discordPipe = INVALID_HANDLE_VALUE;
    }
    if (m_gdiplusToken) {
        Gdiplus::GdiplusShutdown(m_gdiplusToken);
        m_gdiplusToken = 0;
    }
}

int AppWindow::ScaledPx(int logicalPx) const {
    return MulDiv(logicalPx, static_cast<int>(m_dpi), 96);
}

std::wstring AppWindow::GetCapturesDir() const {
    if (m_settings.isObject() && m_settings.contains("mediaFolder")) {
        std::string custom = m_settings["mediaFolder"].asString();
        if (!custom.empty()) {
            std::wstring w = Utf8ToWide(custom);
            std::error_code ec;
            fs::create_directories(w, ec);
            if (fs::exists(w, ec)) return w;
        }
    }
    wchar_t docs[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_MYPICTURES, nullptr, SHGFP_TYPE_CURRENT, docs))) {
        fs::path dir = fs::path(docs) / L"MSI App Mirror";
        std::error_code ec;
        fs::create_directories(dir, ec);
        return dir.wstring();
    }
    return L".";
}

std::wstring AppWindow::GetConfigDir() const {
    wchar_t appData[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, appData))) {
        fs::path dir = fs::path(appData) / L"MSI App Mirror";
        std::error_code ec;
        fs::create_directories(dir, ec);
        return dir.wstring();
    }
    return L".";
}

bool AppWindow::Create(HINSTANCE hInstance, int nCmdShow, bool selfTestMode, const std::wstring& selfTestOut, bool verifyFeatures) {
    m_hInst = hInstance;
    m_selfTestMode = selfTestMode;
    m_selfTestOutPath = selfTestOut;
    m_verifyFeatures = verifyFeatures;

    Gdiplus::GdiplusStartupInput gsi;
    Gdiplus::GdiplusStartup(&m_gdiplusToken, &gsi, nullptr);
    m_msiRedCursor = CreateMsiRedCursor();

    wchar_t exeDir[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exeDir, MAX_PATH);
    PathRemoveFileSpecW(exeDir);
    m_uiFolder = (fs::path(exeDir) / L"ui").wstring();

    LoadSettings();
    LoadCustomGames();
    RefreshAudioDevices();

    WNDCLASSEXW wcMain{};
    wcMain.cbSize = sizeof(wcMain);
    wcMain.lpfnWndProc = MainWndProc;
    wcMain.hInstance = hInstance;
    wcMain.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(1));
    wcMain.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wcMain.hbrBackground = CreateSolidBrush(RGB(11, 12, 16));
    wcMain.lpszClassName = L"MSIAppMirrorMain";
    RegisterClassExW(&wcMain);

    WNDCLASSEXW wcVp{};
    wcVp.cbSize = sizeof(wcVp);
    wcVp.lpfnWndProc = ViewportWndProc;
    wcVp.hInstance = hInstance;
    wcVp.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wcVp.lpszClassName = L"MSIAppMirrorViewport";
    RegisterClassExW(&wcVp);

    WNDCLASSEXW wcOv{};
    wcOv.cbSize = sizeof(wcOv);
    wcOv.lpfnWndProc = OverlayWndProc;
    wcOv.hInstance = hInstance;
    wcOv.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wcOv.lpszClassName = L"MSIAppMirrorOverlay";
    RegisterClassExW(&wcOv);

    WNDCLASSEXW wcHud{};
    wcHud.cbSize = sizeof(wcHud);
    wcHud.lpfnWndProc = HudWndProc;
    wcHud.hInstance = hInstance;
    wcHud.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wcHud.lpszClassName = L"MSIAppMirrorHud";
    RegisterClassExW(&wcHud);

    int initW = 1280, initH = 760;
    DWORD style = WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_CLIPCHILDREN;
    m_hwnd = CreateWindowExW(
        WS_EX_APPWINDOW, L"MSIAppMirrorMain", L"MSI App Mirror", style,
        CW_USEDEFAULT, CW_USEDEFAULT, initW, initH, nullptr, nullptr, hInstance, this);
    if (!m_hwnd) return false;

    m_dpi = GetDpiForWindow(m_hwnd);
    if (m_dpi == 0) m_dpi = 96;

    MARGINS margins{1, 1, 1, 1};
    DwmExtendFrameIntoClientArea(m_hwnd, &margins);
    BOOL dark = TRUE;
    DwmSetWindowAttribute(m_hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));

    m_viewportHwnd = CreateWindowExW(
        0, L"MSIAppMirrorViewport", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        0, 0, 100, 100, m_hwnd, nullptr, hInstance, this);

    m_overlayHwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"MSIAppMirrorOverlay", L"", WS_POPUP | WS_VISIBLE,
        0, 0, 100, 100, m_hwnd, nullptr, hInstance, this);
    SetLayeredWindowAttributes(m_overlayHwnd, 0, 255, LWA_ALPHA);

    m_hudHwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"MSIAppMirrorHud", L"", WS_POPUP,
        0, 0, 100, 100, m_hwnd, nullptr, hInstance, this);

    m_renderer = std::make_unique<D3D11Renderer>();
    m_renderer->Initialize(m_viewportHwnd, 640, 480);

    m_adb = std::make_unique<AdbClient>();
    m_session = std::make_unique<ScrcpySession>(m_adb.get(), m_renderer.get());
    m_input = std::make_unique<InputEngine>(m_session.get(), m_renderer.get(), m_adb.get());

    fs::path cfgDir = fs::path(GetConfigDir());
    m_input->LoadProfilesFromDisk((cfgDir / L"profiles.json").wstring());
    m_input->LoadMacrosFromDisk((cfgDir / L"macros.json").wstring());

    ApplySettingsToDeviceAndStream(json::Value{});

    m_webview = std::make_unique<WebViewHost>();
    m_webview->Initialize(
        m_overlayHwnd,
        m_uiFolder,
        [this](const json::Value& msg) { HandleWebMessage(msg); },
        [this]() {
            m_uiInitialized = true;
            BroadcastFullState();
            BroadcastApps();
        });

    UpdateLayout();
    ShowWindow(m_hwnd, selfTestMode ? SW_SHOWNOACTIVATE : nCmdShow);
    UpdateWindow(m_hwnd);
    SyncOverlayBoundsAndRegion();

    m_session->StartAutoConnect([this](bool connected, const std::string& serial, const std::string&, uint32_t, uint32_t) {
        if (!m_alive.load()) return;
        PostMessageW(m_hwnd, WM_APP + 20, connected ? 1 : 0, 0);
        if (connected && !serial.empty()) {
            LoadCachedApps(serial);
            FetchAppsAsync(serial, false);
        }
    });

    SetTimer(m_hwnd, 1, 250, nullptr);
    SetTimer(m_hwnd, 2, 16, nullptr);
    return true;
}

int AppWindow::RunMessageLoop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}
