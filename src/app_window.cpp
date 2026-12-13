#include "app_window.h"
#include "app_paths.h"
#include "version.h"
#include "d3d11_renderer.h"
#include "h264_decoder.h"
#include "adb_client.h"
#include "scrcpy_session.h"
#include "input_engine.h"
#include "webview_host.h"

#include <windowsx.h>
#include <dwmapi.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <mmsystem.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <winhttp.h>
#include <objidl.h>
#include <gdiplus.h>
#include <wincodec.h>
#include <filesystem>
#include <fstream>
#include <ctime>
#include <cmath>
#include <algorithm>
#include <cctype>

namespace fs = std::filesystem;

namespace {
constexpr UINT WM_APP_POST_JSON = WM_APP + 10;
constexpr int kTopBarLogicalH = 32;
constexpr int kSidebarLogicalW = 32;
constexpr int kResizeBorderLogical = 5;

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

std::wstring TimestampFilename(const wchar_t* prefix, const wchar_t* ext) {
    std::time_t t = std::time(nullptr);
    std::tm tmBuf{};
    localtime_s(&tmBuf, &t);
    wchar_t buf[64]{};
    wcsftime(buf, ARRAYSIZE(buf), L"%Y%m%d_%H%M%S", &tmBuf);
    return std::wstring(prefix) + L"_" + buf + ext;
}

bool SaveHbitmapToPng(HBITMAP hbm, UINT width, UINT height, const std::wstring& path) {
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
        return false;
    }
    Microsoft::WRL::ComPtr<IWICBitmap> wicBmp;
    if (FAILED(wic->CreateBitmapFromHBITMAP(hbm, nullptr, WICBitmapIgnoreAlpha, &wicBmp))) {
        return false;
    }
    Microsoft::WRL::ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) {
        return false;
    }
    Microsoft::WRL::ComPtr<IWICBitmapEncoder> enc;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) ||
        FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache))) {
        return false;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(enc->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr))) {
        return false;
    }
    frame->SetSize(width, height);
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    frame->SetPixelFormat(&pf);
    if (FAILED(frame->WriteSource(wicBmp.Get(), nullptr))) return false;
    return SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
}

void PlayShutterSound() {
    static std::vector<BYTE> s_wav;
    if (s_wav.empty()) {
        const DWORD sampleRate = 44100;
        const DWORD numSamples = static_cast<DWORD>(sampleRate * 0.12); // 120 ms crisp double-click shutter
        const DWORD dataSize = numSamples * sizeof(int16_t);
        s_wav.resize(44 + dataSize, 0);
        auto writeU32 = [&](size_t off, DWORD v) { memcpy(s_wav.data() + off, &v, 4); };
        auto writeU16 = [&](size_t off, WORD v)  { memcpy(s_wav.data() + off, &v, 2); };

        memcpy(s_wav.data() + 0, "RIFF", 4);
        writeU32(4, 36 + dataSize);
        memcpy(s_wav.data() + 8, "WAVEfmt ", 8);
        writeU32(16, 16);
        writeU16(20, 1); // PCM
        writeU16(22, 1); // mono
        writeU32(24, sampleRate);
        writeU32(28, sampleRate * 2);
        writeU16(32, 2);
        writeU16(34, 16);
        memcpy(s_wav.data() + 36, "data", 4);
        writeU32(40, dataSize);

        auto* samples = reinterpret_cast<int16_t*>(s_wav.data() + 44);
        uint32_t rng = 0x12345678u;
        for (DWORD i = 0; i < numSamples; ++i) {
            double t = static_cast<double>(i) / sampleRate;
            rng = rng * 1664525u + 1013904223u;
            double noise = (static_cast<int32_t>(rng) / 2147483648.0);
            double sig = 0.0;
            // First curtain click at 0..24ms
            if (t < 0.025) {
                double env = std::exp(-t * 210.0);
                sig += env * (0.55 * std::sin(2.0 * 3.1415926 * 2200.0 * t) + 0.45 * noise);
            }
            // Second crisp shutter snap at 42..115ms
            if (t >= 0.042) {
                double dt = t - 0.042;
                double env = std::exp(-dt * 145.0);
                sig += env * (0.60 * std::sin(2.0 * 3.1415926 * 3400.0 * dt) +
                              0.25 * std::sin(2.0 * 3.1415926 * 1400.0 * dt) +
                              0.40 * noise);
            }
            int v = static_cast<int>(std::clamp(sig, -1.0, 1.0) * 26000.0);
            samples[i] = static_cast<int16_t>(v);
        }
    }
    PlaySoundW(reinterpret_cast<LPCWSTR>(s_wav.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

int ParseBitrateBps(const std::string& txt) {
    if (txt.empty()) return 12000000;
    double val = std::atof(txt.c_str());
    if (val <= 0.0) return 12000000;
    char last = static_cast<char>(std::toupper(static_cast<unsigned char>(txt.back())));
    if (last == 'M') val *= 1000000.0;
    else if (last == 'K') val *= 1000.0;
    return std::clamp(static_cast<int>(val), 500000, 60000000);
}

json::Value DefaultSettingsJson() {
    json::Object s;
    // 1. Performance
    s["fpsLimit"] = 0; // 0 = Automatic, else 30..240
    s["showFps"] = true;
    s["performanceMode"] = false;
    s["fastAnimations"] = false;
    s["monitorBattery"] = false;
    // 2. Display
    s["maxSize"] = 1920; // 0 = Automatic
    s["screenOrientation"] = "auto"; // auto, 0, 90, 180, 270
    s["customWidth"] = 0;
    s["customHeight"] = 0;
    s["pixelDensity"] = 0; // 0 = default, 160, 240, 320, or custom
    s["cursorStyle"] = "msi"; // system, msi
    // 3. Graphics & Stream
    s["enableVideoStream"] = true;
    s["videoBitrate"] = "12M";
    s["videoCodec"] = "h264"; // h264, h265, av1
    s["videoBufferMs"] = 0;
    s["graphicsRenderer"] = "auto"; // auto, d3d, opengl, opengles2, software
    s["videoEncoder"] = "";
    // 4. Game settings
    s["fullscreenAllApps"] = false;
    s["fullscreenGames"] = json::Object{};
    // 5. Devices
    s["enableAudioStream"] = true;
    s["audioCodec"] = "opus"; // opus, aac, flac, raw
    s["speakerDevice"] = "Windows default";
    s["micDevice"] = "Windows default";
    // 6. Controls & Input
    s["inputProtocol"] = "uhid"; // uhid, sdk
    s["enableKeyboardInput"] = true;
    s["enableMouseInput"] = true;
    s["lockCursorInMirror"] = false;
    s["forwardEveryMouseClick"] = false;
    s["pointerSpeed"] = -99; // -99 = Leave unchanged, else -7..+1
    // 7. Preferences
    s["language"] = "English (United States)";
    s["turnOffDeviceScreen"] = false;
    s["discordConnect"] = false;
    s["discordAppId"] = "1579037416805900391";
    s["discordPublicKey"] = "0212d1c688175e186d1d5468a8b271059d2a288c12f29858e61c123c31385953";
    s["escExitFullscreen"] = true;
    s["escUnlockCursor"] = true;
    s["mediaFolder"] = "";
    // 8. Shortcuts
    json::Object sc;
    sc["bossKey"] = "Ctrl + Shift + H";
    sc["toggleFullscreen"] = "F11";
    sc["openSettings"] = "Ctrl + Shift + I";
    sc["volumeUp"] = "Ctrl + Shift + Up";
    sc["volumeDown"] = "Ctrl + Shift + Down";
    sc["muteUnmute"] = "Ctrl + Shift + M";
    sc["takeScreenshot"] = "Ctrl + Shift + S";
    sc["toggleRecording"] = "Ctrl + Shift + R";
    sc["toggleAirplane"] = "Ctrl + Shift + A";
    sc["home"] = "Ctrl + Shift + 1";
    sc["back"] = "PgUp";
    s["shortcuts"] = std::move(sc);
    // 10. Advanced
    s["connectLocal5555"] = false;
    s["showTouches"] = false;
    s["pointerLocation"] = false;
    return json::Value(std::move(s));
}

HCURSOR CreateMsiRedCursor() {
    constexpr int W = 32, H = 32;
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = W;
    bi.bV5Height = -H; // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    uint32_t* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP colorBmp = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (!colorBmp || !bits) return nullptr;

    memset(bits, 0, W * H * 4);
    {
        Gdiplus::Bitmap bmp(W, H, W * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(bits));
        Gdiplus::Graphics gfx(&bmp);
        gfx.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        gfx.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

        // Crisp symmetric MSI stealth chevron pointer (matches uploaded cursor asset)
        Gdiplus::PointF pts[] = {
            {3.0f, 2.0f},
            {3.0f, 22.0f},
            {9.5f, 15.0f},
            {18.5f, 15.0f},
        };
        Gdiplus::SolidBrush fillBrush(Gdiplus::Color(255, 0xEB, 0x2C, 0x43));
        Gdiplus::Pen borderPen(Gdiplus::Color(255, 0x9B, 0x11, 0x22), 1.4f);
        borderPen.SetLineJoin(Gdiplus::LineJoinMiter);
        gfx.FillPolygon(&fillBrush, pts, 4);
        gfx.DrawPolygon(&borderPen, pts, 4);
    }
    HBITMAP maskBmp = CreateBitmap(W, H, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = FALSE;
    ii.xHotspot = 3;
    ii.yHotspot = 2;
    ii.hbmMask = maskBmp;
    ii.hbmColor = colorBmp;
    HCURSOR cur = CreateIconIndirect(&ii);
    DeleteObject(colorBmp);
    DeleteObject(maskBmp);
    return cur;
}

bool IsFpsPackageOrLabel(const std::string& pkg, const std::string& label) {
    std::string comb = pkg + " " + label;
    std::transform(comb.begin(), comb.end(), comb.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    static const char* kFpsKeywords[] = {
        "freefire", "free fire", "pubg", "cod", "callofduty", "standoff", "criticalops",
        "bloodstrike", "apex", "valorant", "fortnite", "arena", "shooter", "sniper", "fps", "moderncombat"
    };
    for (const char* kw : kFpsKeywords) {
        if (comb.find(kw) != std::string::npos) return true;
    }
    return false;
}

} // namespace

AppWindow::AppWindow() = default;

AppWindow::~AppWindow() {
    m_alive.store(false);
    if (m_session) m_session->Stop();
    for (int i = 0; i < 40 && m_bgWorkers.load() > 0; ++i) {
        Sleep(50);
    }
    if (m_discordPipe != INVALID_HANDLE_VALUE) {
        CloseHandle(m_discordPipe);
        m_discordPipe = INVALID_HANDLE_VALUE;
    }
    if (m_msiRedCursor) {
        DestroyCursor(m_msiRedCursor);
        m_msiRedCursor = nullptr;
    }
    if (m_webview) m_webview->Shutdown();
    if (m_renderer) m_renderer->Shutdown();
    if (m_gdiplusToken) {
        Gdiplus::GdiplusShutdown(m_gdiplusToken);
        m_gdiplusToken = 0;
    }
}

int AppWindow::ScaledPx(int logicalPx) const {
    return MulDiv(logicalPx, static_cast<int>(m_dpi), 96);
}

std::wstring AppWindow::GetCapturesDir() const {
    std::string customDir = m_settings["mediaFolder"].asString();
    if (!customDir.empty()) {
        fs::path customPath = fs::path(Utf8ToWide(customDir));
        std::error_code ec;
        fs::create_directories(customPath, ec);
        if (!ec && fs::exists(customPath)) {
            return customPath.wstring();
        }
    }
    fs::path dir = app_paths::GetWritableDataRoot() / L"captures";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir.wstring();
}

std::wstring AppWindow::GetConfigDir() const {
    fs::path dir = app_paths::GetWritableDataRoot() / L"config";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir.wstring();
}

bool AppWindow::Create(HINSTANCE hInstance, int nCmdShow, bool selfTestMode, const std::wstring& selfTestOut, bool verifyFeatures) {
    m_hInst = hInstance;
    m_selfTestMode = selfTestMode;
    m_verifyFeatures = verifyFeatures;
    m_selfTestOutPath = selfTestOut;

    HICON appIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(101));

    WNDCLASSEXW wcMain{};
    wcMain.cbSize = sizeof(wcMain);
    wcMain.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wcMain.lpfnWndProc = MainWndProc;
    wcMain.hInstance = hInstance;
    wcMain.hIcon = appIcon;
    wcMain.hIconSm = appIcon;
    wcMain.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wcMain.hbrBackground = CreateSolidBrush(RGB(0, 0, 0));
    wcMain.lpszClassName = L"MSIAppMirrorMainWnd";
    RegisterClassExW(&wcMain);

    WNDCLASSEXW wcVp{};
    wcVp.cbSize = sizeof(wcVp);
    wcVp.style = CS_HREDRAW | CS_VREDRAW;
    wcVp.lpfnWndProc = ViewportWndProc;
    wcVp.hInstance = hInstance;
    wcVp.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wcVp.hbrBackground = nullptr;
    wcVp.lpszClassName = L"MSIAppMirrorViewportWnd";
    RegisterClassExW(&wcVp);

    Gdiplus::GdiplusStartupInput gdiStartupInput;
    if (m_gdiplusToken == 0) {
        Gdiplus::GdiplusStartup(&m_gdiplusToken, &gdiStartupInput, nullptr);
    }

    WNDCLASSEXW wcOv{};
    wcOv.cbSize = sizeof(wcOv);
    wcOv.style = CS_HREDRAW | CS_VREDRAW;
    wcOv.lpfnWndProc = OverlayWndProc;
    wcOv.hInstance = hInstance;
    wcOv.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wcOv.hbrBackground = nullptr;
    wcOv.lpszClassName = L"MSIAppMirrorOverlayWnd";
    RegisterClassExW(&wcOv);

    WNDCLASSEXW wcHud{};
    wcHud.cbSize = sizeof(wcHud);
    wcHud.style = CS_HREDRAW | CS_VREDRAW;
    wcHud.lpfnWndProc = HudWndProc;
    wcHud.hInstance = hInstance;
    wcHud.lpszClassName = L"MSIAppMirrorHudWnd";
    RegisterClassExW(&wcHud);

    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);
    int initW = 1152;
    int initH = 682;
    int posX = std::max(20, (screenW - initW) / 2);
    int posY = std::max(20, (screenH - initH) / 2);

    m_hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        L"MSIAppMirrorMainWnd",
        MSI_APP_MIRROR_NAME_W,
        WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN,
        posX, posY, initW, initH,
        nullptr, nullptr, hInstance, this);
    if (!m_hwnd) return false;

    m_dpi = GetDpiForWindow(m_hwnd);

    BOOL dark = TRUE;
    DwmSetWindowAttribute(m_hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    DWORD cornerPref = 1; // DWMWCP_DONOTROUND (sharp gaming window frame)
    DwmSetWindowAttribute(m_hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &cornerPref, sizeof(cornerPref));
    DWORD noDwmBorder = 0xFFFFFFFE; // DWMWA_COLOR_NONE (eliminates white focus border)
    DwmSetWindowAttribute(m_hwnd, 34 /* DWMWA_BORDER_COLOR */, &noDwmBorder, sizeof(noDwmBorder));

    DragAcceptFiles(m_hwnd, TRUE);

    // Register high-resolution raw mouse input for zero-latency FPS camera aim
    RAWINPUTDEVICE rid{};
    rid.usUsagePage = 0x01;
    rid.usUsage = 0x02;
    rid.dwFlags = 0;
    rid.hwndTarget = m_hwnd;
    RegisterRawInputDevices(&rid, 1, sizeof(rid));

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    int topH = ScaledPx(kTopBarLogicalH);
    int sideW = ScaledPx(kSidebarLogicalW);
    int vpW = std::max(1, static_cast<int>(rc.right - rc.left) - sideW - 2);
    int vpH = std::max(1, static_cast<int>(rc.bottom - rc.top) - topH - 1);

    // Native Win32 Direct3D 11 child HWND in the center
    m_viewportHwnd = CreateWindowExW(
        0,
        L"MSIAppMirrorViewportWnd",
        L"",
        WS_CHILD | WS_VISIBLE,
        1, topH, vpW, vpH,
        m_hwnd, nullptr, hInstance, this);
    if (!m_viewportHwnd) return false;

    // Owned borderless popup HWND for WebView2 chrome + popovers/modals with hole-punched center HRGN
    POINT clientTL{0, 0};
    ClientToScreen(m_hwnd, &clientTL);
#ifndef WS_EX_NOREDIRECTIONBITMAP
#define WS_EX_NOREDIRECTIONBITMAP 0x00200000L
#endif
    m_overlayHwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP,
        L"MSIAppMirrorOverlayWnd",
        L"MSIAppMirrorChrome",
        WS_POPUP | WS_CLIPCHILDREN,
        clientTL.x, clientTL.y, rc.right - rc.left, rc.bottom - rc.top,
        m_hwnd, nullptr, hInstance, this);
    if (!m_overlayHwnd) return false;
    DwmSetWindowAttribute(m_overlayHwnd, 34 /* DWMWA_BORDER_COLOR */, &noDwmBorder, sizeof(noDwmBorder));

    m_hudHwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"MSIAppMirrorHudWnd",
        L"",
        WS_POPUP,
        clientTL.x, clientTL.y, 100, 100,
        m_hwnd, nullptr, hInstance, this);

    m_renderer = std::make_unique<D3D11Renderer>();
    if (!m_renderer->Initialize(m_viewportHwnd, static_cast<uint32_t>(vpW), static_cast<uint32_t>(vpH))) {
        return false;
    }

    m_adb = std::make_unique<AdbClient>();
    m_session = std::make_unique<ScrcpySession>(m_adb.get(), m_renderer.get());
    m_input = std::make_unique<InputEngine>(m_session.get(), m_renderer.get(), m_adb.get());
    m_input->LoadMacrosFromDisk((fs::path(GetConfigDir()) / L"macros.json").wstring());
    m_input->LoadProfilesFromDisk((fs::path(GetConfigDir()) / L"controls_profiles.json").wstring());
    m_msiRedCursor = CreateMsiRedCursor();
    LoadCustomGames();
    LoadSettings();
    m_sidebarOpen = m_settings["sidebarOpen"].asBool(true);
    m_pinToTop = m_settings["pinToTop"].asBool(false);
    m_fixWindowSize = m_settings["fixWindowSize"].asBool(false);
    m_onScreenControls = m_settings["onScreenControls"].asBool(false);
    m_controlsOpacity = std::clamp(m_settings["controlsOpacity"].asInt(65), 5, 100);
    m_ecoMode = m_settings["ecoMode"].asBool(false);
    m_ecoSound = m_settings["ecoSound"].asBool(false);
    m_ecoFps = std::clamp(m_settings["ecoFps"].asInt(5), 1, 30);
    if (m_input) {
        m_input->SetGameControlsEnabled(m_settings["gameControlsEnabled"].asBool(true));
    }
    if (m_renderer && m_ecoMode) {
        m_renderer->SetEcoMode(m_ecoMode, m_ecoFps);
    }
    if (m_pinToTop) {
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        SetWindowPos(m_overlayHwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    RefreshAudioDevices();
    ApplySettingsToDeviceAndStream(DefaultSettingsJson());

    // Locate UI folder
    wchar_t exeDir[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exeDir, MAX_PATH);
    PathRemoveFileSpecW(exeDir);
    fs::path uiPath = fs::path(exeDir) / L"ui";
    if (!fs::exists(uiPath / L"index.html")) {
        uiPath = fs::path(exeDir) / L".." / L"ui";
    }
    m_uiFolder = fs::weakly_canonical(uiPath).wstring();
    const std::wstring appIconsDir = app_paths::IsDirectoryWritable(m_uiFolder)
        ? (fs::path(m_uiFolder) / L"app_icons").wstring()
        : (app_paths::GetWritableDataRoot() / L"app_icons").wstring();

    m_webview = std::make_unique<WebViewHost>();
    m_webview->Initialize(
        m_overlayHwnd,
        m_uiFolder,
        [this](const json::Value& msg) { HandleWebMessage(msg); },
        [this]() {
            BroadcastFullState();
            BroadcastApps();
            if (m_session && m_session->IsConnected()) {
                FetchAppsAsync(m_session->GetActiveSerial(), false);
            }
            m_uiInitialized = true;
            m_selfTestReadyTick = GetTickCount64();
        },
        appIconsDir);

    ShowWindow(m_hwnd, nCmdShow);
    UpdateWindow(m_hwnd);
    ShowWindow(m_overlayHwnd, SW_SHOWNOACTIVATE);
    UpdateLayout();
    SetTimer(m_hwnd, 1, 500, nullptr);   // FPS & video aspect watcher
    SetTimer(m_hwnd, 2, 4000, nullptr);  // Auto-refresh installed/uninstalled apps
    SetTimer(m_hwnd, 3, 10000, nullptr); // Battery & temperature telemetry poll

    m_session->StartAutoConnect([this](bool connected, const std::string& serial, const std::string& deviceName, uint32_t w, uint32_t h) {
        json::Object ev;
        ev["type"] = "device_status";
        ev["connected"] = connected;
        ev["serial"] = serial;
        ev["deviceName"] = deviceName;
        ev["videoWidth"] = static_cast<int>(w);
        ev["videoHeight"] = static_cast<int>(h);
        auto* heapStr = new std::string(json::stringify(json::Value(std::move(ev))));
        PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(heapStr), 0);
    });

    return true;
}

int AppWindow::RunMessageLoop() {
    MSG msg{};
    while (true) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                return static_cast<int>(msg.wParam);
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (m_input) {
            m_input->PollGamepad();
        }
        if (m_renderer) {
            m_renderer->RenderFrame();
        }

        bool appsReady = false;
        {
            std::lock_guard<std::mutex> lock(m_appsMutex);
            appsReady = !m_appsLoading && !m_installedApps.empty();
        }
        ULONGLONG elapsed = GetTickCount64() - m_selfTestReadyTick;
        if (m_selfTestMode && m_verifyFeatures && m_uiInitialized && m_renderer && m_renderer->HasVideoFrame()) {
            ULONGLONG now = GetTickCount64();
            if (m_verifyStage == 0 && elapsed > 1800) {
                fs::path shotOut = fs::path(GetCapturesDir()) / L"VerifyShot.png";
                m_shotTestOk = m_renderer->CaptureScreenshotPng(shotOut.wstring());
                if (m_shotTestOk) PlayShutterSound();
                ToggleScreenRecording();
                if (m_session && m_session->IsConnected()) {
                    m_session->SendTouchEvent(0, 1, 500, 1200, 100);
                    m_session->SendTouchEvent(2, 1, 500, 1100, 100);
                    m_session->SendTouchEvent(1, 1, 500, 1100, 0);
                }
                m_verifyStage = 1;
                m_verifyStageTick = now;
            } else if (m_verifyStage == 1 && (now - m_verifyStageTick > 2200)) {
                ToggleScreenRecording();
                std::error_code ec;
                for (const auto& entry : fs::directory_iterator(GetCapturesDir(), ec)) {
                    if (entry.path().extension() == L".mp4") {
                        auto sz = fs::file_size(entry.path(), ec);
                        if (!ec && sz > m_recTestBytes) {
                            m_recTestBytes = sz;
                            m_recTestOk = (sz > 1024);
                        }
                    }
                }
                if (m_webview && m_webview->IsReady()) {
                    json::Object ev;
                    ev["type"] = "open_settings";
                    m_webview->PostJson(json::Value(std::move(ev)));
                }
                m_verifyStage = 2;
                m_verifyStageTick = now;
            } else if (m_verifyStage == 2 && (now - m_verifyStageTick > 700)) {
                if (m_overlayHwnd && !m_selfTestOutPath.empty()) {
                    RECT wndRc{};
                    GetWindowRect(m_hwnd, &wndRc);
                    int w = wndRc.right - wndRc.left;
                    int h = wndRc.bottom - wndRc.top;
                    HDC ovDc = GetDC(nullptr);
                    HDC ovMem = CreateCompatibleDC(ovDc);
                    HBITMAP ovBm = CreateCompatibleBitmap(ovDc, w, h);
                    HGDIOBJ ovOld = SelectObject(ovMem, ovBm);
                    PrintWindow(m_overlayHwnd, ovMem, PW_RENDERFULLCONTENT);
                    SelectObject(ovMem, ovOld);
                    SaveHbitmapToPng(ovBm, static_cast<UINT>(w), static_cast<UINT>(h), m_selfTestOutPath + L".settings.png");
                    DeleteObject(ovBm);
                    DeleteDC(ovMem);
                    ReleaseDC(nullptr, ovDc);
                }
                if (m_input) {
                    m_input->SetScheme("Standard");
                    BroadcastFullState();
                }
                if (m_webview && m_webview->IsReady()) {
                    json::Object ev;
                    ev["type"] = "open_controls_editor";
                    m_webview->PostJson(json::Value(std::move(ev)));
                }
                m_verifyStage = 3;
                m_verifyStageTick = now;
            } else if (m_verifyStage == 3 && (now - m_verifyStageTick > 700)) {
                if (m_overlayHwnd && !m_selfTestOutPath.empty()) {
                    RECT wndRc{};
                    GetWindowRect(m_hwnd, &wndRc);
                    int w = wndRc.right - wndRc.left;
                    int h = wndRc.bottom - wndRc.top;
                    HDC ovDc = GetDC(nullptr);
                    HDC ovMem = CreateCompatibleDC(ovDc);
                    HBITMAP ovBm = CreateCompatibleBitmap(ovDc, w, h);
                    HGDIOBJ ovOld = SelectObject(ovMem, ovBm);
                    PrintWindow(m_overlayHwnd, ovMem, PW_RENDERFULLCONTENT);
                    SelectObject(ovMem, ovOld);
                    SaveHbitmapToPng(ovBm, static_cast<UINT>(w), static_cast<UINT>(h), m_selfTestOutPath + L".controls.png");
                    DeleteObject(ovBm);
                    DeleteDC(ovMem);
                    ReleaseDC(nullptr, ovDc);
                }
                if (m_input) {
                    m_input->SetScheme("Standard");
                    BroadcastFullState();
                }
                m_verifyStage = 4;
                m_verifyStageTick = now;
            }
        }
        bool readyToCapture = (!m_verifyFeatures || m_verifyStage >= 4 || elapsed > 14000);
        if (m_selfTestMode && m_uiInitialized && readyToCapture &&
            ((elapsed > 5500) || (elapsed > 2200 && m_renderer && m_renderer->HasVideoFrame() && appsReady))) {
            // Verify H264Decoder DXVA MFT initialization as part of self-test
            H264Decoder testDecoder;
            bool decoderOk = testDecoder.Initialize(m_renderer.get(), 1920, 1080);
            testDecoder.Shutdown();

            if (!m_selfTestOutPath.empty()) {
                RECT wndRc{};
                GetWindowRect(m_hwnd, &wndRc);
                int w = wndRc.right - wndRc.left;
                int h = wndRc.bottom - wndRc.top;

                if (!IsIconic(m_hwnd)) {
                    SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    SetWindowPos(m_overlayHwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    if (m_hudHwnd && IsWindowVisible(m_hudHwnd)) {
                        SetWindowPos(m_hudHwnd, m_overlayHwnd, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    }
                    DwmFlush();
                }

                HDC screenDc = GetDC(nullptr);
                HDC memDc = CreateCompatibleDC(screenDc);
                HBITMAP hbm = CreateCompatibleBitmap(screenDc, w, h);
                HGDIOBJ old = SelectObject(memDc, hbm);
                BitBlt(memDc, 0, 0, w, h, screenDc, wndRc.left, wndRc.top, SRCCOPY);
                if (m_overlayHwnd) {
                    HDC ovDc = GetDC(nullptr);
                    HDC ovMem = CreateCompatibleDC(ovDc);
                    HBITMAP ovBm = CreateCompatibleBitmap(ovDc, w, h);
                    HGDIOBJ ovOld = SelectObject(ovMem, ovBm);
                    PrintWindow(m_overlayHwnd, ovMem, PW_RENDERFULLCONTENT);
                    SelectObject(ovMem, ovOld);
                    SaveHbitmapToPng(ovBm, static_cast<UINT>(w), static_cast<UINT>(h), m_selfTestOutPath + L".overlay.png");

                    if (IsIconic(m_hwnd)) {
                        HRGN ovRgn = CreateRectRgn(0, 0, w, h);
                        if (GetWindowRgn(m_overlayHwnd, ovRgn) != ERROR) {
                            ovOld = SelectObject(ovMem, ovBm);
                            SelectClipRgn(memDc, ovRgn);
                            BitBlt(memDc, 0, 0, w, h, ovMem, 0, 0, SRCCOPY);
                            SelectClipRgn(memDc, nullptr);
                            SelectObject(ovMem, ovOld);
                        }
                        DeleteObject(ovRgn);
                    }
                    DeleteObject(ovBm);
                    DeleteDC(ovMem);
                    ReleaseDC(nullptr, ovDc);
                }
                SelectObject(memDc, old);
                SaveHbitmapToPng(hbm, static_cast<UINT>(w), static_cast<UINT>(h), m_selfTestOutPath);
                DeleteObject(hbm);
                DeleteDC(memDc);
                ReleaseDC(nullptr, screenDc);

                // Also write self-test JSON diagnostics next to screenshot
                json::Object report;
                report["app"] = MSI_APP_MIRROR_NAME;
                report["version"] = MSI_APP_MIRROR_VERSION;
                report["d3d11Adapter"] = WideToUtf8(m_renderer->GetAdapterName());
                report["h264HardwareMftReady"] = decoderOk;
                report["webview2Ready"] = m_webview && m_webview->IsReady();
                report["uiReadyMsgReceived"] = m_uiReadyMsgReceived;
                report["lastJsError"] = m_lastJsError;
                report["overlayVisible"] = (m_overlayHwnd && IsWindowVisible(m_overlayHwnd) != FALSE);
                report["viewMode"] = m_viewMode;
                report["modalCoversAll"] = m_modalCoversAll;
                report["hitRectsCount"] = static_cast<int>(m_dynamicHitRects.size());
                if (m_overlayHwnd) {
                    RECT ovRc{};
                    GetWindowRect(m_overlayHwnd, &ovRc);
                    report["ovRect"] = std::to_string(ovRc.left) + "," + std::to_string(ovRc.top) + "," + std::to_string(ovRc.right - ovRc.left) + "x" + std::to_string(ovRc.bottom - ovRc.top);
                }
                report["adbFound"] = m_adb && m_adb->IsAvailable();
                report["adbPath"] = m_adb ? WideToUtf8(m_adb->GetAdbPath()) : "";
                report["sessionConnected"] = m_session && m_session->IsConnected();
                report["sessionDiag"] = m_session ? m_session->GetLastDiag() : "";
                report["deviceName"] = m_session ? m_session->GetDeviceName() : "";
                report["hasVideoFrame"] = m_renderer && m_renderer->HasVideoFrame();
                report["shotTestOk"] = m_shotTestOk;
                report["recTestOk"] = m_recTestOk;
                report["recTestBytes"] = static_cast<double>(m_recTestBytes);
                report["recDiag"] = m_session ? m_session->GetRecordingDiag() : "";
                report["verifyStage"] = m_verifyStage;
                report["videoWidth"] = m_renderer ? static_cast<int>(m_renderer->GetVideoWidth()) : 0;
                report["videoHeight"] = m_renderer ? static_cast<int>(m_renderer->GetVideoHeight()) : 0;
                {
                    std::lock_guard<std::mutex> lock(m_appsMutex);
                    report["appsCount"] = static_cast<int>(m_installedApps.size());
                }
                std::ofstream ofs(m_selfTestOutPath + L".json", std::ios::trunc);
                ofs << json::stringify(json::Value(std::move(report)));
            }
            DestroyWindow(m_hwnd);
            m_selfTestMode = false;
        }

        Sleep(1);
    }
}

void AppWindow::UpdateLayout() {
    if (!m_hwnd || !m_viewportHwnd) return;
    if (IsIconic(m_hwnd)) {
        if (m_overlayHwnd) ShowWindow(m_overlayHwnd, SW_HIDE);
        return;
    }

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    int clientW = std::max(1, static_cast<int>(rc.right - rc.left));
    int clientH = std::max(1, static_cast<int>(rc.bottom - rc.top));

    if (m_fullscreen) {
        m_currentViewportRect = {0, 0, clientW, clientH};
        SetWindowPos(m_viewportHwnd, nullptr, 0, 0, clientW, clientH, SWP_NOZORDER | SWP_NOACTIVATE);
        if (m_renderer) m_renderer->Resize(static_cast<uint32_t>(clientW), static_cast<uint32_t>(clientH));
    } else if (m_viewMode == "home") {
        int topH = ScaledPx(kTopBarLogicalH);
        int sideW = m_sidebarOpen ? ScaledPx(kSidebarLogicalW) : 0;
        int border = IsZoomed(m_hwnd) ? 0 : 1;
        int centerW = std::max(1, clientW - sideW - border * 2);
        int availH = std::max(1, clientH - topH - border);

        uint32_t vidW = m_renderer ? m_renderer->GetVideoWidth() : 0;
        uint32_t vidH = m_renderer ? m_renderer->GetVideoHeight() : 0;
        if ((vidW == 0 || vidH == 0) && m_session && m_session->IsConnected()) {
            vidW = m_session->GetScreenWidth();
            vidH = m_session->GetScreenHeight();
        }
        if (vidW == 0 || vidH == 0) {
            vidW = 1080;
            vidH = 2400;
        }

        bool isLandscape = (vidW > vidH);
        int minGamesColW = isLandscape ? ScaledPx(204) : ScaledPx(220);

        // Match mirror pane width and aspect ratio tightly to device stream (zero black bars)
        int dockW = static_cast<int>(std::round(static_cast<double>(availH) * vidW / std::max<uint32_t>(1, vidH)));
        int vpH = availH;
        int maxAllowedDockW = std::max(ScaledPx(140), centerW - minGamesColW);
        if (dockW > maxAllowedDockW) {
            dockW = maxAllowedDockW;
            vpH = std::clamp(static_cast<int>(std::round(static_cast<double>(dockW) * vidH / std::max<uint32_t>(1, vidW))), 1, availH);
        }
        int minAllowedDockW = ScaledPx(120);
        if (dockW < minAllowedDockW && centerW > minAllowedDockW + ScaledPx(140)) {
            dockW = minAllowedDockW;
            vpH = std::clamp(static_cast<int>(std::round(static_cast<double>(dockW) * vidH / std::max<uint32_t>(1, vidW))), 1, availH);
        }

        int vpTopOffset = (availH - vpH) / 2;
        int vpX = border + centerW - dockW;
        int vpY = topH + vpTopOffset;
        int vpW = std::max(1, dockW);

        double dpr = static_cast<double>(m_dpi) / 96.0;
        m_mirrorDockLogicalW = std::max(100, static_cast<int>(std::round(vpW / dpr)));
        m_mirrorDockLogicalTop = static_cast<int>(std::round(vpY / dpr));
        m_mirrorDockLogicalH = std::max(60, static_cast<int>(std::round(vpH / dpr)));

        m_currentViewportRect = {vpX, vpY, vpX + vpW, vpY + vpH};
        SetWindowPos(m_viewportHwnd, nullptr, vpX, vpY, vpW, vpH, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
        if (m_renderer) {
            m_renderer->Resize(static_cast<uint32_t>(vpW), static_cast<uint32_t>(vpH));
            m_renderer->RenderFrame();
        }
    } else if (m_controlsEditorOpen) {
        int topH = ScaledPx(kTopBarLogicalH);
        int sideW = m_sidebarOpen ? ScaledPx(kSidebarLogicalW) : 0;
        int editorSideW = ScaledPx(248);
        int border = IsZoomed(m_hwnd) ? 0 : 1;
        int availW = std::max(1, clientW - sideW - editorSideW - border * 2);
        int availH = std::max(1, clientH - topH - border);

        uint32_t vidW = m_renderer ? m_renderer->GetVideoWidth() : 0;
        uint32_t vidH = m_renderer ? m_renderer->GetVideoHeight() : 0;
        if ((vidW == 0 || vidH == 0) && m_session && m_session->IsConnected()) {
            vidW = m_session->GetScreenWidth();
            vidH = m_session->GetScreenHeight();
        }
        int vpW = availW;
        int vpH = availH;
        if (vidW > 0 && vidH > 0) {
            double videoAspect = static_cast<double>(vidW) / static_cast<double>(vidH);
            double availAspect = static_cast<double>(availW) / static_cast<double>(availH);
            if (availAspect > videoAspect) {
                vpH = availH;
                vpW = std::max(1, static_cast<int>(std::round(availH * videoAspect)));
            } else {
                vpW = availW;
                vpH = std::max(1, static_cast<int>(std::round(availW / videoAspect)));
            }
        }
        int vpX = border + (availW - vpW) / 2;
        int vpY = topH + (availH - vpH) / 2;

        m_currentViewportRect = {vpX, vpY, vpX + vpW, vpY + vpH};
        SetWindowPos(m_viewportHwnd, nullptr, vpX, vpY, vpW, vpH, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
        if (m_renderer) {
            m_renderer->Resize(static_cast<uint32_t>(vpW), static_cast<uint32_t>(vpH));
            m_renderer->RenderFrame();
        }
    } else {
        int topH = ScaledPx(kTopBarLogicalH);
        int sideW = m_sidebarOpen ? ScaledPx(kSidebarLogicalW) : 0;
        int border = IsZoomed(m_hwnd) ? 0 : 1;

        int vpX = border;
        int vpY = topH;
        int vpW = std::max(1, clientW - sideW - border * 2);
        int vpH = std::max(1, clientH - topH - border);

        m_currentViewportRect = {vpX, vpY, vpX + vpW, vpY + vpH};
        SetWindowPos(m_viewportHwnd, nullptr, vpX, vpY, vpW, vpH, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
        if (m_renderer) {
            m_renderer->Resize(static_cast<uint32_t>(vpW), static_cast<uint32_t>(vpH));
            m_renderer->RenderFrame();
        }
    }

    SyncOverlayBoundsAndRegion();
}

void AppWindow::SyncOverlayBoundsAndRegion() {
    if (!m_hwnd || !m_overlayHwnd) return;
    if (IsIconic(m_hwnd)) {
        ShowWindow(m_overlayHwnd, SW_HIDE);
        return;
    }
    if (!IsWindowVisible(m_overlayHwnd)) {
        ShowWindow(m_overlayHwnd, SW_SHOWNOACTIVATE);
    }

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    int clientW = std::max(1, static_cast<int>(rc.right - rc.left));
    int clientH = std::max(1, static_cast<int>(rc.bottom - rc.top));

    POINT pt{0, 0};
    ClientToScreen(m_hwnd, &pt);

    HWND insertAfter = m_pinToTop ? HWND_TOPMOST : HWND_NOTOPMOST;
    SetWindowPos(m_overlayHwnd, insertAfter, pt.x, pt.y, clientW, clientH, SWP_NOACTIVATE);
    if (m_webview) {
        m_webview->Resize(clientW, clientH);
        m_webview->NotifyParentMoved();
    }

    // Build exact HRGN for WebView2 overlay so D3D11 viewport has zero occlusion & direct Win32 input
    if (m_modalCoversAll) {
        HRGN fullRgn = CreateRectRgn(0, 0, clientW, clientH);
        SetWindowRgn(m_overlayHwnd, fullRgn, TRUE);
        SyncHudOverlay();
        return;
    }

    int resizePad = (!m_fullscreen && !IsZoomed(m_hwnd) && !m_fixWindowSize) ? ScaledPx(3) : 0;

    if (m_viewMode == "home" && !m_fullscreen) {
        HRGN masterRgn = CreateRectRgn(resizePad, resizePad, clientW - resizePad, clientH - resizePad);
        HRGN vpHole = CreateRectRgn(
            m_currentViewportRect.left, m_currentViewportRect.top,
            m_currentViewportRect.right, m_currentViewportRect.bottom);
        CombineRgn(masterRgn, masterRgn, vpHole, RGN_DIFF);
        DeleteObject(vpHole);

        for (const auto& r : m_dynamicHitRects) {
            HRGN sub = CreateRectRgn(r.left, r.top, r.right, r.bottom);
            CombineRgn(masterRgn, masterRgn, sub, RGN_OR);
            DeleteObject(sub);
        }
        SetWindowRgn(m_overlayHwnd, masterRgn, TRUE);
        SyncHudOverlay();
        return;
    }

    HRGN masterRgn = CreateRectRgn(0, 0, 0, 0);

    if (!m_fullscreen) {
        int topH = ScaledPx(kTopBarLogicalH);
        int sideW = m_sidebarOpen ? ScaledPx(kSidebarLogicalW) : 0;

        HRGN topRgn = CreateRectRgn(resizePad, resizePad, clientW - resizePad, topH);
        CombineRgn(masterRgn, masterRgn, topRgn, RGN_OR);
        DeleteObject(topRgn);

        if (sideW > 0) {
            HRGN sideRgn = CreateRectRgn(clientW - sideW, topH, clientW - resizePad, clientH - resizePad);
            CombineRgn(masterRgn, masterRgn, sideRgn, RGN_OR);
            DeleteObject(sideRgn);
        }
    }

    // Union any open popover, toast, floating pill, or on-screen keybind rects reported by WebView2
    for (const auto& r : m_dynamicHitRects) {
        HRGN sub = CreateRectRgn(r.left, r.top, r.right, r.bottom);
        CombineRgn(masterRgn, masterRgn, sub, RGN_OR);
        DeleteObject(sub);
    }

    SetWindowRgn(m_overlayHwnd, masterRgn, TRUE);
    SyncHudOverlay();
}

void AppWindow::SyncHudOverlay() {
    if (!m_hwnd || !m_hudHwnd || !m_gdiplusToken) return;
    if (IsIconic(m_hwnd) || m_modalCoversAll || !m_input) {
        ShowWindow(m_hudHwnd, SW_HIDE);
        return;
    }

    // Toggle click-through ex-style: interactive in Edit Controls mode, transparent click-through during gameplay
    {
        LONG_PTR ex = GetWindowLongPtrW(m_hudHwnd, GWL_EXSTYLE);
        if (m_controlsEditorOpen) {
            if (ex & WS_EX_TRANSPARENT) {
                SetWindowLongPtrW(m_hudHwnd, GWL_EXSTYLE, ex & ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT));
            }
        } else {
            if (!(ex & WS_EX_TRANSPARENT)) {
                SetWindowLongPtrW(m_hudHwnd, GWL_EXSTYLE, ex | WS_EX_TRANSPARENT);
            }
        }
    }

    if (m_controlsEditorOpen) {
        RECT clientRc{};
        GetClientRect(m_hwnd, &clientRc);
        int clientW = std::max(1, static_cast<int>(clientRc.right - clientRc.left));
        int clientH = std::max(1, static_cast<int>(clientRc.bottom - clientRc.top));
        int topH = ScaledPx(kTopBarLogicalH);
        int sideW = m_sidebarOpen ? ScaledPx(kSidebarLogicalW) : 0;
        int editorSideW = ScaledPx(248);
        int border = IsZoomed(m_hwnd) ? 0 : 1;

        int canvasX = border;
        int canvasY = topH;
        int canvasW = std::max(24, clientW - sideW - editorSideW - border * 2);
        int canvasH = std::max(24, clientH - topH - border);
        m_editorCanvasRect = {canvasX, canvasY, canvasX + canvasW, canvasY + canvasH};

        double vpRelX = static_cast<double>(m_currentViewportRect.left - canvasX);
        double vpRelY = static_cast<double>(m_currentViewportRect.top - canvasY);
        double vpW = static_cast<double>(m_currentViewportRect.right - m_currentViewportRect.left);
        double vpH = static_cast<double>(m_currentViewportRect.bottom - m_currentViewportRect.top);
        double subX = vpRelX, subY = vpRelY, subW = std::max(1.0, vpW), subH = std::max(1.0, vpH);
        uint32_t vidW = m_renderer ? m_renderer->GetVideoWidth() : 0;
        uint32_t vidH = m_renderer ? m_renderer->GetVideoHeight() : 0;
        if (vidW > 0 && vidH > 0 && vpW > 1.0 && vpH > 1.0) {
            double vidAspect = static_cast<double>(vidW) / static_cast<double>(vidH);
            double vpAspect = vpW / vpH;
            if (vpAspect > vidAspect) {
                subW = vpH * vidAspect;
                subX = vpRelX + (vpW - subW) * 0.5;
            } else {
                subH = vpW / vidAspect;
                subY = vpRelY + (vpH - subH) * 0.5;
            }
        }
        m_editorSubX = subX;
        m_editorSubY = subY;
        m_editorSubW = std::max(1.0, subW);
        m_editorSubH = std::max(1.0, subH);

        m_editorHitTargets.clear();

        HDC screenDc = GetDC(nullptr);
        HDC memDc = CreateCompatibleDC(screenDc);
        BITMAPV5HEADER bi{};
        bi.bV5Size = sizeof(BITMAPV5HEADER);
        bi.bV5Width = canvasW;
        bi.bV5Height = -canvasH;
        bi.bV5Planes = 1;
        bi.bV5BitCount = 32;
        bi.bV5Compression = BI_BITFIELDS;
        bi.bV5RedMask   = 0x00FF0000;
        bi.bV5GreenMask = 0x0000FF00;
        bi.bV5BlueMask  = 0x000000FF;
        bi.bV5AlphaMask = 0xFF000000;
        uint32_t* bits = nullptr;
        HBITMAP dib = CreateDIBSection(screenDc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0);
        if (!dib || !bits) {
            if (dib) DeleteObject(dib);
            DeleteDC(memDc);
            ReleaseDC(nullptr, screenDc);
            return;
        }
        // Explicitly clear entire 32-bit alpha surface so zero stale pixels or black rectangles ever appear
        memset(bits, 0, static_cast<size_t>(canvasW) * canvasH * 4);
        HGDIOBJ oldBmp = SelectObject(memDc, dib);

        const float scale = static_cast<float>(m_dpi) / 96.0f;
        const json::Value draft = m_editorDraftJson.isObject() ? m_editorDraftJson : m_input->ExportBindingsJson();

        {
            Gdiplus::Bitmap bmp(canvasW, canvasH, canvasW * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(bits));
            Gdiplus::Graphics g(&bmp);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

            // 1. Full-screen semi-transparent dark dim overlay across the Edit Controls canvas
            const BYTE dimAlpha = m_scriptEditingOpen ? 82 : 132;
            Gdiplus::SolidBrush dimBrush(Gdiplus::Color(dimAlpha, 8, 10, 15));
            g.FillRectangle(&dimBrush, 0, 0, canvasW, canvasH);

            // Subtle dashed viewport frame
            {
                Gdiplus::Pen vpPen(Gdiplus::Color(115, 229, 37, 58), 1.0f);
                vpPen.SetDashStyle(Gdiplus::DashStyleDash);
                g.DrawRectangle(&vpPen,
                    static_cast<float>(subX), static_cast<float>(subY),
                    std::max(1.0f, static_cast<float>(subW - 1.0)),
                    std::max(1.0f, static_cast<float>(subH - 1.0)));
            }

            Gdiplus::FontFamily ff(L"Segoe UI");
            Gdiplus::Font fontKey(&ff, 11.0f * scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
            Gdiplus::Font fontSmall(&ff, 10.0f * scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
            Gdiplus::StringFormat sf;
            sf.SetAlignment(Gdiplus::StringAlignmentCenter);
            sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);

            auto makeCapsule = [](Gdiplus::GraphicsPath& path, float x, float y, float w, float h) {
                float d = std::min(w, h);
                if (d < 2.0f) {
                    path.AddRectangle(Gdiplus::RectF(x, y, w, h));
                    return;
                }
                path.AddArc(x, y, d, d, 90.0f, 180.0f);
                path.AddArc(x + w - d, y, d, d, 270.0f, 180.0f);
                path.CloseFigure();
            };

            auto makeRoundRect = [](Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
                float d = std::min({r * 2.0f, w, h});
                if (d < 1.0f) {
                    path.AddRectangle(Gdiplus::RectF(x, y, w, h));
                    return;
                }
                path.AddArc(x, y, d, d, 180.0f, 90.0f);
                path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
                path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
                path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
                path.CloseFigure();
            };

            auto toRect = [](float x, float y, float w, float h, int pad = 0) -> RECT {
                return RECT{
                    static_cast<LONG>(std::floor(x)) - pad,
                    static_cast<LONG>(std::floor(y)) - pad,
                    static_cast<LONG>(std::ceil(x + w)) + pad,
                    static_cast<LONG>(std::ceil(y + h)) + pad
                };
            };

            auto clampCenter = [&](float& cx, float& cy, float halfW, float halfH) {
                float margin = 10.0f * scale;
                float minX = halfW + margin;
                float maxX = std::max(minX, static_cast<float>(canvasW) - halfW - margin);
                float minY = halfH + margin;
                float maxY = std::max(minY, static_cast<float>(canvasH) - halfH - margin);
                cx = std::clamp(cx, minX, maxX);
                cy = std::clamp(cy, minY, maxY);
            };

            auto drawGearIcon = [&](float cx, float cy, float btnR, const std::string& btnKey, const std::string& ownerKey, const std::string& targetId) {
                bool hov = (m_editorHoverBtnKey == btnKey);
                Gdiplus::SolidBrush bg(Gdiplus::Color(245, 24, 25, 28));
                Gdiplus::Pen border(hov ? Gdiplus::Color(255, 229, 37, 58) : Gdiplus::Color(235, 92, 98, 114), 1.3f * scale);
                g.FillEllipse(&bg, cx - btnR, cy - btnR, btnR * 2.0f, btnR * 2.0f);
                g.DrawEllipse(&border, cx - btnR, cy - btnR, btnR * 2.0f, btnR * 2.0f);

                Gdiplus::Color icCol = hov ? Gdiplus::Color(255, 229, 37, 58) : Gdiplus::Color(245, 240, 242, 246);
                Gdiplus::Pen icPen(icCol, 1.3f * scale);
                float rIn = btnR * 0.28f;
                float rMid = btnR * 0.48f;
                float rOut = btnR * 0.68f;
                for (int i = 0; i < 8; ++i) {
                    float ang = static_cast<float>(i) * 0.78539816f;
                    float ca = std::cos(ang), sa = std::sin(ang);
                    g.DrawLine(&icPen, cx + ca * rMid, cy + sa * rMid, cx + ca * rOut, cy + sa * rOut);
                }
                g.DrawEllipse(&icPen, cx - rMid, cy - rMid, rMid * 2.0f, rMid * 2.0f);
                Gdiplus::SolidBrush holeBrush(Gdiplus::Color(245, 24, 25, 28));
                g.FillEllipse(&holeBrush, cx - rIn, cy - rIn, rIn * 2.0f, rIn * 2.0f);

                EditorHitTarget ht;
                ht.kind = targetId.empty() ? "aim_gear" : "script_gear";
                ht.id = targetId;
                ht.ownerNodeKey = ownerKey;
                ht.rc = toRect(cx - btnR, cy - btnR, btnR * 2.0f, btnR * 2.0f, 2);
                ht.hoverRc = ht.rc;
                m_editorHitTargets.push_back(std::move(ht));
            };

            auto drawDeleteBadge = [&](float cx, float cy, const std::string& delKind, const std::string& id, const std::string& ownerKey) {
                float br = 8.5f * scale;
                std::string btnKey = delKind + ":" + id;
                bool hov = (m_editorHoverBtnKey == btnKey);
                Gdiplus::SolidBrush bg(hov ? Gdiplus::Color(250, 229, 37, 58) : Gdiplus::Color(242, 36, 39, 48));
                Gdiplus::Pen border(hov ? Gdiplus::Color(255, 255, 255, 255) : Gdiplus::Color(235, 100, 108, 124), 1.2f * scale);
                g.FillEllipse(&bg, cx - br, cy - br, br * 2.0f, br * 2.0f);
                g.DrawEllipse(&border, cx - br, cy - br, br * 2.0f, br * 2.0f);
                Gdiplus::Pen xPen(Gdiplus::Color(255, 255, 255, 255), 1.5f * scale);
                float d = br * 0.38f;
                g.DrawLine(&xPen, cx - d, cy - d, cx + d, cy + d);
                g.DrawLine(&xPen, cx + d, cy - d, cx - d, cy + d);

                EditorHitTarget ht;
                ht.kind = delKind;
                ht.id = id;
                ht.ownerNodeKey = ownerKey;
                ht.rc = toRect(cx - br, cy - br, br * 2.0f, br * 2.0f, 3);
                ht.hoverRc = ht.rc;
                m_editorHitTargets.push_back(std::move(ht));
            };

            auto measureKeyPill = [&](const std::string& label, float minW, float padX) -> float {
                std::wstring wl = Utf8ToWide(label.empty() ? "?" : label);
                Gdiplus::RectF bound;
                g.MeasureString(wl.c_str(), -1, &fontKey, Gdiplus::PointF(0, 0), &bound);
                return std::max(minW, bound.Width + padX);
            };

            auto drawWhiteKeyPill = [&](float cx, float cy, const std::string& label, bool activeBorder, float* outW = nullptr, float* outH = nullptr) {
                std::string disp = label.empty() ? "?" : label;
                float ph = 24.0f * scale;
                float pw = measureKeyPill(disp, 28.0f * scale, 16.0f * scale);
                float x0 = cx - pw * 0.5f;
                float y0 = cy - ph * 0.5f;

                // Soft per-pixel alpha drop shadow
                Gdiplus::GraphicsPath shPath;
                makeCapsule(shPath, x0, y0 + 2.0f * scale, pw, ph);
                Gdiplus::SolidBrush shBrush(Gdiplus::Color(95, 0, 0, 0));
                g.FillPath(&shBrush, &shPath);

                Gdiplus::GraphicsPath path;
                makeCapsule(path, x0, y0, pw, ph);
                Gdiplus::SolidBrush fill(Gdiplus::Color(252, 255, 255, 255));
                Gdiplus::Pen pen(activeBorder ? Gdiplus::Color(255, 229, 37, 58) : Gdiplus::Color(245, 213, 217, 226), 1.7f * scale);
                g.FillPath(&fill, &path);
                g.DrawPath(&pen, &path);

                std::wstring wl = Utf8ToWide(disp);
                Gdiplus::SolidBrush txt(disp == "?" ? Gdiplus::Color(255, 229, 37, 58) : Gdiplus::Color(255, 21, 23, 29));
                g.DrawString(wl.c_str(), -1, &fontKey, Gdiplus::RectF(x0, y0, pw, ph), &sf, &txt);
                if (outW) *outW = pw;
                if (outH) *outH = ph;
            };

            if (!m_scriptEditingOpen) {
                const auto& aimObj = draft["aim"];
                const bool aimEnabled = aimObj.isObject() && aimObj["enabled"].asBool(false);

                // 2. Aim Zone dashed rectangle + label + 8 resize handles
                if (aimEnabled) {
                    float zx = std::clamp(static_cast<float>(draft["aimZoneX"].asDouble(0.50)), 0.0f, 0.92f);
                    float zy = std::clamp(static_cast<float>(draft["aimZoneY"].asDouble(0.00)), 0.0f, 0.92f);
                    float zw = std::clamp(static_cast<float>(draft["aimZoneW"].asDouble(0.50)), 0.08f, 1.0f - zx);
                    float zh = std::clamp(static_cast<float>(draft["aimZoneH"].asDouble(1.00)), 0.08f, 1.0f - zy);
                    float rx = static_cast<float>(subX + zx * subW);
                    float ry = static_cast<float>(subY + zy * subH);
                    float rw = std::max(20.0f, static_cast<float>(zw * subW));
                    float rh = std::max(20.0f, static_cast<float>(zh * subH));

                    Gdiplus::SolidBrush azFill(Gdiplus::Color(24, 91, 80, 246));
                    Gdiplus::Pen azPen(Gdiplus::Color(215, 91, 80, 246), 1.6f * scale);
                    azPen.SetDashStyle(Gdiplus::DashStyleDash);
                    g.FillRectangle(&azFill, rx, ry, rw, rh);
                    g.DrawRectangle(&azPen, rx, ry, rw, rh);

                    // "Aim Zone" pill header inside top-left
                    float lw = 64.0f * scale, lh = 19.0f * scale;
                    float lx = rx + 5.0f * scale, ly = ry + 4.0f * scale;
                    Gdiplus::GraphicsPath lblPath;
                    makeRoundRect(lblPath, lx, ly, lw, lh, 3.5f * scale);
                    Gdiplus::SolidBrush lblFill(Gdiplus::Color(232, 91, 80, 246));
                    g.FillPath(&lblFill, &lblPath);
                    Gdiplus::SolidBrush lblTxt(Gdiplus::Color(255, 255, 255, 255));
                    g.DrawString(L"Aim Zone", -1, &fontSmall, Gdiplus::RectF(lx, ly, lw, lh), &sf, &lblTxt);

                    EditorHitTarget azMove;
                    azMove.kind = "az_move";
                    azMove.ownerNodeKey = "az";
                    azMove.rc = toRect(lx, ly, lw, lh, 3);
                    azMove.hoverRc = azMove.rc;
                    m_editorHitTargets.push_back(std::move(azMove));

                    struct HPos { const char* id; float x; float y; };
                    HPos handles[8] = {
                        {"nw", rx, ry}, {"n", rx + rw * 0.5f, ry}, {"ne", rx + rw, ry},
                        {"e", rx + rw, ry + rh * 0.5f}, {"se", rx + rw, ry + rh},
                        {"s", rx + rw * 0.5f, ry + rh}, {"sw", rx, ry + rh}, {"w", rx, ry + rh * 0.5f}
                    };
                    float hs = 9.0f * scale;
                    Gdiplus::SolidBrush hFill(Gdiplus::Color(255, 91, 80, 246));
                    Gdiplus::Pen hBorder(Gdiplus::Color(255, 255, 255, 255), 1.1f * scale);
                    for (const auto& hp : handles) {
                        float hx = std::clamp(hp.x - hs * 0.5f, 1.0f, std::max(1.0f, static_cast<float>(canvasW) - hs - 1.0f));
                        float hy = std::clamp(hp.y - hs * 0.5f, 1.0f, std::max(1.0f, static_cast<float>(canvasH) - hs - 1.0f));
                        g.FillRectangle(&hFill, hx, hy, hs, hs);
                        g.DrawRectangle(&hBorder, hx, hy, hs, hs);
                        EditorHitTarget ht;
                        ht.kind = "az_handle";
                        ht.id = hp.id;
                        ht.ownerNodeKey = "az";
                        ht.rc = toRect(hx, hy, hs, hs, 4);
                        ht.hoverRc = ht.rc;
                        m_editorHitTargets.push_back(std::move(ht));
                    }
                }

                // 3. D-Pad ring + W/A/S/D keycaps
                if (draft["dpadEnabled"].asBool(false)) {
                    float nx = static_cast<float>(draft["dpadX"].asDouble(0.18));
                    float ny = static_cast<float>(draft["dpadY"].asDouble(0.74));
                    float ringR = 56.0f * scale;
                    float cx = static_cast<float>(subX + nx * subW);
                    float cy = static_cast<float>(subY + ny * subH);
                    clampCenter(cx, cy, ringR, ringR);
                    const std::string ownerKey = "dpad";
                    bool hov = (m_editorHoverNodeKey == ownerKey);

                    Gdiplus::SolidBrush sh(Gdiplus::Color(80, 0, 0, 0));
                    g.FillEllipse(&sh, cx - ringR, cy - ringR + 2.5f * scale, ringR * 2.0f, ringR * 2.0f);

                    Gdiplus::SolidBrush ringFill(Gdiplus::Color(135, 15, 17, 22));
                    Gdiplus::Pen ringPen(Gdiplus::Color(255, 229, 37, 58), (hov ? 2.6f : 2.0f) * scale);
                    g.FillEllipse(&ringFill, cx - ringR, cy - ringR, ringR * 2.0f, ringR * 2.0f);
                    g.DrawEllipse(&ringPen, cx - ringR, cy - ringR, ringR * 2.0f, ringR * 2.0f);

                    float capSz = 24.0f * scale;
                    float off = ringR - 8.0f * scale - capSz * 0.5f;
                    struct Cap { const wchar_t* t; float dx; float dy; };
                    Cap caps[4] = {{L"W", 0.0f, -off}, {L"S", 0.0f, off}, {L"A", -off, 0.0f}, {L"D", off, 0.0f}};
                    Gdiplus::SolidBrush capFill(Gdiplus::Color(252, 255, 255, 255));
                    Gdiplus::SolidBrush capTxt(Gdiplus::Color(255, 21, 23, 29));
                    for (const auto& c : caps) {
                        Gdiplus::GraphicsPath cp;
                        makeRoundRect(cp, cx + c.dx - capSz * 0.5f, cy + c.dy - capSz * 0.5f, capSz, capSz, 3.5f * scale);
                        g.FillPath(&capFill, &cp);
                        g.DrawString(c.t, -1, &fontKey, Gdiplus::RectF(cx + c.dx - capSz * 0.5f, cy + c.dy - capSz * 0.5f, capSz, capSz), &sf, &capTxt);
                    }

                    EditorHitTarget ht;
                    ht.kind = "drag_dpad";
                    ht.ownerNodeKey = ownerKey;
                    ht.label = "W/A/S/D";
                    ht.normX = nx;
                    ht.normY = ny;
                    ht.rc = toRect(cx - ringR, cy - ringR, ringR * 2.0f, ringR * 2.0f, 0);
                    ht.hoverRc = toRect(cx - ringR, cy - ringR, ringR * 2.0f, ringR * 2.0f, static_cast<int>(12 * scale));
                    m_editorHitTargets.push_back(std::move(ht));

                    if (hov) {
                        drawDeleteBadge(cx + ringR * 0.72f, cy - ringR * 0.72f, "delete_dpad", "dpad", ownerKey);
                    }
                }

                // 4. Aim, pan and shoot node + X/Y steppers + gear + Fire mouse + Free look eye
                if (aimEnabled) {
                    float nx = static_cast<float>(aimObj["x"].asDouble(0.65));
                    float ny = static_cast<float>(aimObj["y"].asDouble(0.50));
                    float coreR = 26.0f * scale;
                    float stepW = 46.0f * scale;
                    float gap = 8.0f * scale;
                    float totalHalfW = coreR + gap + stepW;
                    float totalHalfH = coreR + 10.0f * scale;
                    float cx = static_cast<float>(subX + nx * subW);
                    float cy = static_cast<float>(subY + ny * subH);
                    clampCenter(cx, cy, totalHalfW, totalHalfH);
                    const std::string ownerKey = "aim";
                    bool hov = (m_editorHoverNodeKey == ownerKey);

                    Gdiplus::SolidBrush coreSh(Gdiplus::Color(90, 0, 0, 0));
                    g.FillEllipse(&coreSh, cx - coreR, cy - coreR + 2.0f * scale, coreR * 2.0f, coreR * 2.0f);
                    Gdiplus::SolidBrush coreFill(Gdiplus::Color(150, 18, 20, 26));
                    Gdiplus::Pen corePen(Gdiplus::Color(255, 229, 37, 58), (hov ? 2.5f : 2.0f) * scale);
                    g.FillEllipse(&coreFill, cx - coreR, cy - coreR, coreR * 2.0f, coreR * 2.0f);
                    g.DrawEllipse(&corePen, cx - coreR, cy - coreR, coreR * 2.0f, coreR * 2.0f);

                    std::string aimLbl = aimObj["startStopLabel"].asString("F1");
                    drawWhiteKeyPill(cx, cy, aimLbl, hov);

                    EditorHitTarget ht;
                    ht.kind = "drag_aim";
                    ht.ownerNodeKey = ownerKey;
                    ht.label = aimLbl;
                    ht.normX = nx;
                    ht.normY = ny;
                    ht.rc = toRect(cx - coreR, cy - coreR, coreR * 2.0f, coreR * 2.0f, 0);
                    ht.hoverRc = toRect(cx - totalHalfW, cy - totalHalfH, totalHalfW * 2.0f, totalHalfH * 2.0f, 6);
                    m_editorHitTargets.push_back(std::move(ht));

                    // Stepper helper (left X, right Y)
                    auto drawStepper = [&](float sx, const std::wstring& txt, const std::string& upKind, const std::string& dnKind) {
                        float bw = stepW, bh = 42.0f * scale;
                        Gdiplus::GraphicsPath spBg;
                        makeRoundRect(spBg, sx - bw * 0.5f, cy - bh * 0.5f, bw, bh, 6.0f * scale);
                        Gdiplus::SolidBrush spFill(Gdiplus::Color(155, 16, 18, 24));
                        g.FillPath(&spFill, &spBg);

                        bool hovUp = (m_editorHoverBtnKey == upKind);
                        bool hovDn = (m_editorHoverBtnKey == dnKind);
                        Gdiplus::SolidBrush upCol(hovUp ? Gdiplus::Color(255, 229, 37, 58) : Gdiplus::Color(235, 232, 234, 239));
                        Gdiplus::SolidBrush dnCol(hovDn ? Gdiplus::Color(255, 229, 37, 58) : Gdiplus::Color(235, 232, 234, 239));
                        float aw = 4.5f * scale, ah = 4.5f * scale;
                        Gdiplus::PointF triUp[3] = {{sx, cy - 16.0f * scale}, {sx - aw, cy - 16.0f * scale + ah}, {sx + aw, cy - 16.0f * scale + ah}};
                        Gdiplus::PointF triDn[3] = {{sx, cy + 16.0f * scale}, {sx - aw, cy + 16.0f * scale - ah}, {sx + aw, cy + 16.0f * scale - ah}};
                        g.FillPolygon(&upCol, triUp, 3);
                        g.FillPolygon(&dnCol, triDn, 3);

                        Gdiplus::SolidBrush valTxt(Gdiplus::Color(255, 255, 255, 255));
                        g.DrawString(txt.c_str(), -1, &fontSmall, Gdiplus::RectF(sx - bw * 0.5f, cy - 8.0f * scale, bw, 16.0f * scale), &sf, &valTxt);

                        EditorHitTarget hu;
                        hu.kind = upKind;
                        hu.ownerNodeKey = ownerKey;
                        hu.rc = toRect(sx - bw * 0.5f, cy - bh * 0.5f, bw, bh * 0.38f, 2);
                        hu.hoverRc = hu.rc;
                        m_editorHitTargets.push_back(std::move(hu));

                        EditorHitTarget hd;
                        hd.kind = dnKind;
                        hd.ownerNodeKey = ownerKey;
                        hd.rc = toRect(sx - bw * 0.5f, cy + bh * 0.12f, bw, bh * 0.38f, 2);
                        hd.hoverRc = hd.rc;
                        m_editorHitTargets.push_back(std::move(hd));
                    };

                    wchar_t bufX[32]{}, bufY[32]{};
                    swprintf_s(bufX, L"X %.2f", aimObj["sensX"].asDouble(1.30));
                    swprintf_s(bufY, L"%.2f Y", aimObj["sensY"].asDouble(1.70));
                    drawStepper(cx - coreR - gap - stepW * 0.5f, bufX, "aim_step_x_up", "aim_step_x_down");
                    drawStepper(cx + coreR + gap + stepW * 0.5f, bufY, "aim_step_y_up", "aim_step_y_down");

                    // Aim gear button at bottom-right of core circle
                    drawGearIcon(cx + coreR * 0.72f, cy + coreR * 0.72f, 9.5f * scale, "aim_gear:", ownerKey, "");

                    // Fire with left click mouse icon
                    if (aimObj["fireEnabled"].asBool(true)) {
                        float fnx = static_cast<float>(aimObj["fireX"].asDouble(0.74));
                        float fny = static_cast<float>(aimObj["fireY"].asDouble(0.72));
                        float mw = 24.0f * scale, mh = 33.0f * scale;
                        float fcx = static_cast<float>(subX + fnx * subW);
                        float fcy = static_cast<float>(subY + fny * subH);
                        clampCenter(fcx, fcy, mw * 0.5f + 6.0f * scale, mh * 0.5f + 6.0f * scale);
                        const std::string fOwner = "fire";
                        bool fHov = (m_editorHoverNodeKey == fOwner);

                        float mx0 = fcx - mw * 0.5f, my0 = fcy - mh * 0.5f;
                        auto makeVerticalMouse = [](Gdiplus::GraphicsPath& path, float x, float y, float w, float h) {
                            float d = std::min(w, h);
                            path.AddArc(x, y, d, d, 180.0f, 180.0f);
                            path.AddArc(x, y + h - d, d, d, 0.0f, 180.0f);
                            path.CloseFigure();
                        };
                        Gdiplus::GraphicsPath shMouse;
                        makeVerticalMouse(shMouse, mx0, my0 + 2.0f * scale, mw, mh);
                        Gdiplus::SolidBrush shB(Gdiplus::Color(105, 0, 0, 0));
                        g.FillPath(&shB, &shMouse);

                        Gdiplus::GraphicsPath mouseBody;
                        makeVerticalMouse(mouseBody, mx0, my0, mw, mh);
                        Gdiplus::SolidBrush mFill(Gdiplus::Color(245, 24, 25, 28));
                        g.FillPath(&mFill, &mouseBody);

                        // Highlighted red left mouse button quadrant
                        {
                            Gdiplus::Region clipRgn(&mouseBody);
                            clipRgn.Intersect(Gdiplus::RectF(mx0, my0, mw * 0.5f, mh * 0.44f));
                            Gdiplus::SolidBrush redBtn(Gdiplus::Color(245, 229, 37, 58));
                            g.FillRegion(&redBtn, &clipRgn);
                        }

                        Gdiplus::Pen mPen(fHov ? Gdiplus::Color(255, 229, 37, 58) : Gdiplus::Color(245, 232, 234, 239), 1.7f * scale);
                        g.DrawPath(&mPen, &mouseBody);
                        g.DrawLine(&mPen, fcx, my0, fcx, my0 + mh * 0.44f);
                        g.DrawLine(&mPen, mx0, my0 + mh * 0.44f, mx0 + mw, my0 + mh * 0.44f);

                        EditorHitTarget fht;
                        fht.kind = "drag_fire";
                        fht.ownerNodeKey = fOwner;
                        fht.label = "Left click (Fire)";
                        fht.normX = fnx;
                        fht.normY = fny;
                        fht.rc = toRect(mx0, my0, mw, mh, 2);
                        fht.hoverRc = toRect(mx0, my0, mw, mh, static_cast<int>(10 * scale));
                        m_editorHitTargets.push_back(std::move(fht));

                        if (fHov) {
                            drawDeleteBadge(mx0 + mw + 2.0f * scale, my0 - 2.0f * scale, "delete_fire", "fire", fOwner);
                        }
                    }

                    // Free look eye node
                    if (aimObj["lookAroundEnabled"].asBool(false)) {
                        float lnx = static_cast<float>(aimObj["freeLookX"].asDouble(0.78));
                        float lny = static_cast<float>(aimObj["freeLookY"].asDouble(0.25));
                        if (lnx < 0.0f) lnx = 0.78f;
                        if (lny < 0.0f) lny = 0.25f;
                        std::string flLbl = aimObj["freeLookLabel"].asString("Alt");
                        if (flLbl.empty()) flLbl = "Alt";
                        float pillW = measureKeyPill(flLbl, 28.0f * scale, 16.0f * scale);
                        float halfW = std::max(18.0f * scale, pillW * 0.5f) + 6.0f * scale;
                        float halfH = 26.0f * scale;
                        float lcx = static_cast<float>(subX + lnx * subW);
                        float lcy = static_cast<float>(subY + lny * subH);
                        clampCenter(lcx, lcy, halfW, halfH);
                        const std::string lOwner = "freelook";
                        bool lHov = (m_editorHoverNodeKey == lOwner);

                        float eyeY = lcy - 11.0f * scale;
                        float ew = 28.0f * scale, eh = 15.0f * scale;
                        Gdiplus::GraphicsPath eyePath;
                        eyePath.AddBezier(lcx - ew * 0.5f, eyeY, lcx - ew * 0.22f, eyeY - eh * 0.8f, lcx + ew * 0.22f, eyeY - eh * 0.8f, lcx + ew * 0.5f, eyeY);
                        eyePath.AddBezier(lcx + ew * 0.5f, eyeY, lcx + ew * 0.22f, eyeY + eh * 0.8f, lcx - ew * 0.22f, eyeY + eh * 0.8f, lcx - ew * 0.5f, eyeY);
                        eyePath.CloseFigure();
                        Gdiplus::SolidBrush eyeFill(Gdiplus::Color(220, 24, 25, 28));
                        Gdiplus::Pen eyePen(lHov ? Gdiplus::Color(255, 229, 37, 58) : Gdiplus::Color(245, 255, 255, 255), 1.8f * scale);
                        g.FillPath(&eyeFill, &eyePath);
                        g.DrawPath(&eyePen, &eyePath);
                        Gdiplus::SolidBrush iris(Gdiplus::Color(255, 229, 37, 58));
                        float ir = 3.8f * scale;
                        g.FillEllipse(&iris, lcx - ir, eyeY - ir, ir * 2.0f, ir * 2.0f);

                        drawWhiteKeyPill(lcx, lcy + 11.0f * scale, flLbl, lHov);

                        EditorHitTarget lht;
                        lht.kind = "drag_freelook";
                        lht.ownerNodeKey = lOwner;
                        lht.label = flLbl;
                        lht.normX = lnx;
                        lht.normY = lny;
                        lht.rc = toRect(lcx - halfW, lcy - halfH, halfW * 2.0f, halfH * 2.0f, 0);
                        lht.hoverRc = toRect(lcx - halfW, lcy - halfH, halfW * 2.0f, halfH * 2.0f, static_cast<int>(10 * scale));
                        m_editorHitTargets.push_back(std::move(lht));

                        if (lHov) {
                            drawDeleteBadge(lcx + halfW - 2.0f * scale, lcy - halfH + 2.0f * scale, "delete_freelook", "freelook", lOwner);
                        }
                    }
                }

                // 5. Tap / Repeat / Script nodes
                if (draft.contains("taps") && draft["taps"].isArray()) {
                    for (const auto& t : draft["taps"].asArray()) {
                        std::string id = t["id"].asString();
                        std::string kind = t["kind"].asString("tap");
                        std::string lbl = t["label"].asString("?");
                        if (lbl.empty()) lbl = "?";
                        float tnx = static_cast<float>(t["x"].asDouble(0.50));
                        float tny = static_cast<float>(t["y"].asDouble(0.50));
                        std::string ownerKey = "tap:" + id;
                        bool hov = (m_editorHoverNodeKey == ownerKey);
                        bool sel = (!m_editorSelectedId.empty() && m_editorSelectedId == id);
                        bool active = hov || sel;

                        float tcx = static_cast<float>(subX + tnx * subW);
                        float tcy = static_cast<float>(subY + tny * subH);
                        float pw = 0.0f, ph = 0.0f;

                        if (kind == "script") {
                            std::wstring wl = Utf8ToWide(lbl);
                            Gdiplus::RectF bound;
                            g.MeasureString(wl.c_str(), -1, &fontKey, Gdiplus::PointF(0, 0), &bound);
                            ph = 26.0f * scale;
                            float iconW = 16.0f * scale;
                            pw = std::max(46.0f * scale, bound.Width + iconW + 20.0f * scale);
                            clampCenter(tcx, tcy, pw * 0.5f + 8.0f * scale, ph * 0.5f + 8.0f * scale);
                            float x0 = tcx - pw * 0.5f, y0 = tcy - ph * 0.5f;

                            Gdiplus::GraphicsPath shP;
                            makeCapsule(shP, x0, y0 + 2.0f * scale, pw, ph);
                            Gdiplus::SolidBrush shB(Gdiplus::Color(110, 0, 0, 0));
                            g.FillPath(&shB, &shP);

                            Gdiplus::GraphicsPath path;
                            makeCapsule(path, x0, y0, pw, ph);
                            Gdiplus::SolidBrush fill(Gdiplus::Color(246, 24, 25, 28));
                            Gdiplus::Pen pen(Gdiplus::Color(255, 229, 37, 58), (active ? 2.2f : 1.7f) * scale);
                            g.FillPath(&fill, &path);
                            g.DrawPath(&pen, &path);

                            // </> vector code icon
                            Gdiplus::Pen codePen(Gdiplus::Color(255, 229, 37, 58), 1.5f * scale);
                            float ix = x0 + 10.0f * scale, iy = tcy;
                            g.DrawLine(&codePen, ix + 3.0f * scale, iy - 3.5f * scale, ix, iy);
                            g.DrawLine(&codePen, ix, iy, ix + 3.0f * scale, iy + 3.5f * scale);
                            g.DrawLine(&codePen, ix + 10.5f * scale, iy - 3.5f * scale, ix + 13.5f * scale, iy);
                            g.DrawLine(&codePen, ix + 13.5f * scale, iy, ix + 10.5f * scale, iy + 3.5f * scale);
                            g.DrawLine(&codePen, ix + 8.0f * scale, iy - 4.2f * scale, ix + 5.5f * scale, iy + 4.2f * scale);

                            Gdiplus::SolidBrush txt(Gdiplus::Color(255, 255, 255, 255));
                            g.DrawString(wl.c_str(), -1, &fontKey,
                                Gdiplus::RectF(x0 + iconW + 6.0f * scale, y0, pw - iconW - 12.0f * scale, ph), &sf, &txt);

                            EditorHitTarget tht;
                            tht.kind = "drag_tap";
                            tht.id = id;
                            tht.ownerNodeKey = ownerKey;
                            tht.label = lbl;
                            tht.normX = tnx;
                            tht.normY = tny;
                            tht.rc = toRect(x0, y0, pw, ph, 2);
                            tht.hoverRc = toRect(x0, y0, pw, ph, static_cast<int>(11 * scale));
                            m_editorHitTargets.push_back(std::move(tht));

                            drawGearIcon(x0 + pw - 2.0f * scale, y0 + ph - 1.0f * scale, 8.5f * scale, "script_gear:" + id, ownerKey, id);
                            if (active) {
                                drawDeleteBadge(x0 + pw + 1.0f * scale, y0 - 2.0f * scale, "delete_tap", id, ownerKey);
                            }
                        } else if (kind == "repeat") {
                            float estW = measureKeyPill(lbl, 28.0f * scale, 16.0f * scale) + 10.0f * scale;
                            float estH = 34.0f * scale;
                            clampCenter(tcx, tcy, estW * 0.5f + 6.0f * scale, estH * 0.5f + 6.0f * scale);

                            drawWhiteKeyPill(tcx, tcy, lbl, active, &pw, &ph);
                            float rw = pw + 10.0f * scale, rh = ph + 10.0f * scale;
                            Gdiplus::GraphicsPath rPath;
                            makeCapsule(rPath, tcx - rw * 0.5f, tcy - rh * 0.5f, rw, rh);
                            Gdiplus::Pen rPen(Gdiplus::Color(255, 229, 37, 58), 2.0f * scale);
                            g.DrawPath(&rPen, &rPath);

                            EditorHitTarget tht;
                            tht.kind = "drag_tap";
                            tht.id = id;
                            tht.ownerNodeKey = ownerKey;
                            tht.label = lbl;
                            tht.normX = tnx;
                            tht.normY = tny;
                            tht.rc = toRect(tcx - rw * 0.5f, tcy - rh * 0.5f, rw, rh, 2);
                            tht.hoverRc = toRect(tcx - rw * 0.5f, tcy - rh * 0.5f, rw, rh, static_cast<int>(10 * scale));
                            m_editorHitTargets.push_back(std::move(tht));

                            if (active) {
                                drawDeleteBadge(tcx + rw * 0.5f + 1.0f * scale, tcy - rh * 0.5f - 1.0f * scale, "delete_tap", id, ownerKey);
                            }
                        } else {
                            float estW = measureKeyPill(lbl, 28.0f * scale, 16.0f * scale);
                            float estH = 24.0f * scale;
                            clampCenter(tcx, tcy, estW * 0.5f + 6.0f * scale, estH * 0.5f + 6.0f * scale);
                            drawWhiteKeyPill(tcx, tcy, lbl, active, &pw, &ph);

                            EditorHitTarget tht;
                            tht.kind = "drag_tap";
                            tht.id = id;
                            tht.ownerNodeKey = ownerKey;
                            tht.label = lbl;
                            tht.normX = tnx;
                            tht.normY = tny;
                            tht.rc = toRect(tcx - pw * 0.5f, tcy - ph * 0.5f, pw, ph, 2);
                            tht.hoverRc = toRect(tcx - pw * 0.5f, tcy - ph * 0.5f, pw, ph, static_cast<int>(10 * scale));
                            m_editorHitTargets.push_back(std::move(tht));

                            if (active) {
                                drawDeleteBadge(tcx + pw * 0.5f + 2.0f * scale, tcy - ph * 0.5f - 2.0f * scale, "delete_tap", id, ownerKey);
                            }
                        }
                    }
                }
            }

            // 6. Palette drag-and-drop preview ghost over canvas
            if (m_dragGhostActive) {
                float gx = static_cast<float>(subX + m_dragGhostNormX * subW);
                float gy = static_cast<float>(subY + m_dragGhostNormY * subH);
                float gr = 17.0f * scale;
                clampCenter(gx, gy, gr, gr);
                Gdiplus::SolidBrush gFill(Gdiplus::Color(215, 24, 25, 28));
                Gdiplus::Pen gPen(Gdiplus::Color(255, 229, 37, 58), 2.0f * scale);
                g.FillEllipse(&gFill, gx - gr, gy - gr, gr * 2.0f, gr * 2.0f);
                g.DrawEllipse(&gPen, gx - gr, gy - gr, gr * 2.0f, gr * 2.0f);
                Gdiplus::SolidBrush gDot(Gdiplus::Color(255, 229, 37, 58));
                g.FillEllipse(&gDot, gx - 3.5f * scale, gy - 3.5f * scale, 7.0f * scale, 7.0f * scale);
            }
        }

        POINT ptDst{canvasX, canvasY};
        ClientToScreen(m_hwnd, &ptDst);
        POINT ptSrc{0, 0};
        SIZE szWnd{canvasW, canvasH};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(m_hudHwnd, screenDc, &ptDst, &szWnd, memDc, &ptSrc, 0, &bf, ULW_ALPHA);
        SetWindowPos(m_hudHwnd, m_overlayHwnd, ptDst.x, ptDst.y, canvasW, canvasH, SWP_NOACTIVATE | SWP_SHOWWINDOW);

        SelectObject(memDc, oldBmp);
        DeleteObject(dib);
        DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);
        return;
    }

    if (!m_session || !m_session->IsConnected()) {
        ShowWindow(m_hudHwnd, SW_HIDE);
        return;
    }

    bool gcEnabled = m_input->IsGameControlsEnabled() && m_input->IsProfileActiveForForeground();
    bool dpadEnabled = false;
    float dpadX = 0.18f, dpadY = 0.74f;
    AimPanShootConfig aim{};
    std::vector<KeyTapBinding> taps;
    m_input->GetOverlaySnapshot(dpadEnabled, dpadX, dpadY, aim, taps);

    bool showBadges = gcEnabled && m_onScreenControls;
    bool showCrosshair = gcEnabled && aim.enabled && aim.crosshair;
    if (!showBadges && !showCrosshair) {
        // Keep WS_EX_LAYERED window shown with 0-alpha content to avoid Win32 hide/unhide stale surface quirks
        HDC screenDc = GetDC(nullptr);
        HDC memDc = CreateCompatibleDC(screenDc);
        BITMAPV5HEADER bi{};
        bi.bV5Size = sizeof(BITMAPV5HEADER);
        bi.bV5Width = 1;
        bi.bV5Height = -1;
        bi.bV5Planes = 1;
        bi.bV5BitCount = 32;
        bi.bV5Compression = BI_BITFIELDS;
        bi.bV5RedMask = 0x00FF0000;
        bi.bV5GreenMask = 0x0000FF00;
        bi.bV5BlueMask = 0x000000FF;
        bi.bV5AlphaMask = 0xFF000000;
        uint32_t* bits = nullptr;
        HBITMAP dib = CreateDIBSection(screenDc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0);
        if (dib && bits) {
            bits[0] = 0;
            HGDIOBJ oldBmp = SelectObject(memDc, dib);
            POINT ptDst{m_currentViewportRect.left, m_currentViewportRect.top};
            ClientToScreen(m_hwnd, &ptDst);
            POINT ptSrc{0, 0};
            SIZE szWnd{1, 1};
            BLENDFUNCTION bf{AC_SRC_OVER, 0, 0, AC_SRC_ALPHA};
            UpdateLayeredWindow(m_hudHwnd, screenDc, &ptDst, &szWnd, memDc, &ptSrc, 0, &bf, ULW_ALPHA);
            SelectObject(memDc, oldBmp);
        }
        if (dib) DeleteObject(dib);
        DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);
        return;
    }

    int vpW = m_currentViewportRect.right - m_currentViewportRect.left;
    int vpH = m_currentViewportRect.bottom - m_currentViewportRect.top;
    if (vpW <= 20 || vpH <= 20) {
        ShowWindow(m_hudHwnd, SW_HIDE);
        return;
    }

    // Match D3D11Renderer aspect-fitted video sub-rect inside viewport HWND
    double subX = 0.0, subY = 0.0, subW = static_cast<double>(vpW), subH = static_cast<double>(vpH);
    uint32_t vidW = m_renderer ? m_renderer->GetVideoWidth() : 0;
    uint32_t vidH = m_renderer ? m_renderer->GetVideoHeight() : 0;
    if (vidW > 0 && vidH > 0) {
        double vidAspect = static_cast<double>(vidW) / static_cast<double>(vidH);
        double vpAspect = static_cast<double>(vpW) / static_cast<double>(vpH);
        if (vpAspect > vidAspect) {
            subW = vpH * vidAspect;
            subX = (vpW - subW) * 0.5;
        } else {
            subH = vpW / vidAspect;
            subY = (vpH - subH) * 0.5;
        }
    }

    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = vpW;
    bi.bV5Height = -vpH;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;
    uint32_t* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screenDc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);
        return;
    }
    memset(bits, 0, static_cast<size_t>(vpW) * vpH * 4);
    HGDIOBJ oldBmp = SelectObject(memDc, dib);

    {
        Gdiplus::Bitmap bmp(vpW, vpH, vpW * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(bits));
        Gdiplus::Graphics g(&bmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

        BYTE alpha = static_cast<BYTE>(std::clamp(m_controlsOpacity, 10, 100) * 255 / 100);
        Gdiplus::FontFamily ff(L"Segoe UI");
        Gdiplus::Font font(&ff, 10.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::StringFormat sf;
        sf.SetAlignment(Gdiplus::StringAlignmentCenter);
        sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);

        auto drawPill = [&](const std::string& label, float nx, float ny, bool isScript = false) {
            if (label.empty() || label == "?") return;
            std::wstring wl = Utf8ToWide(label);
            Gdiplus::RectF bound;
            g.MeasureString(wl.c_str(), -1, &font, Gdiplus::PointF(0, 0), &bound);
            float pw = std::max(24.0f, bound.Width + 14.0f);
            float ph = 20.0f;
            float cx = static_cast<float>(subX + nx * subW);
            float cy = static_cast<float>(subY + ny * subH);
            float x0 = std::clamp(cx - pw * 0.5f, 2.0f, std::max(2.0f, static_cast<float>(vpW) - pw - 2.0f));
            float y0 = std::clamp(cy - ph * 0.5f, 2.0f, std::max(2.0f, static_cast<float>(vpH) - ph - 2.0f));
            float r = ph * 0.5f;

            Gdiplus::GraphicsPath path;
            path.AddArc(x0, y0, r * 2, r * 2, 90, 180);
            path.AddArc(x0 + pw - r * 2, y0, r * 2, r * 2, 270, 180);
            path.CloseFigure();

            Gdiplus::SolidBrush fill(Gdiplus::Color(alpha, 245, 247, 250));
            Gdiplus::Pen pen(isScript ? Gdiplus::Color(alpha, 229, 37, 58) : Gdiplus::Color(alpha, 30, 34, 42), 1.2f);
            g.FillPath(&fill, &path);
            g.DrawPath(&pen, &path);

            Gdiplus::SolidBrush txtBrush(Gdiplus::Color(alpha, 20, 22, 28));
            Gdiplus::RectF tr(x0, y0, pw, ph);
            g.DrawString(wl.c_str(), -1, &font, tr, &sf, &txtBrush);
        };

        if (showBadges) {
            if (dpadEnabled) {
                float cx = static_cast<float>(subX + dpadX * subW);
                float cy = static_cast<float>(subY + dpadY * subH);
                float ringR = static_cast<float>(std::min(subW, subH) * 0.085);
                Gdiplus::Pen ringPen(Gdiplus::Color(alpha, 229, 37, 58), 1.6f);
                g.DrawEllipse(&ringPen, cx - ringR, cy - ringR, ringR * 2.0f, ringR * 2.0f);
                drawPill("W/A/S/D", dpadX, dpadY);
            }
            if (aim.enabled && aim.showKeys) {
                drawPill(aim.startStopLabel, aim.x, aim.y);
                if (aim.fireEnabled) {
                    drawPill("Left click", aim.fireX, aim.fireY);
                }
                if (aim.lookAroundEnabled && aim.freeLookX >= 0.0f && aim.freeLookY >= 0.0f) {
                    drawPill(aim.freeLookLabel.empty() ? "Alt" : aim.freeLookLabel, aim.freeLookX, aim.freeLookY);
                }
            }
            for (const auto& t : taps) {
                if (t.showKeys) {
                    drawPill(t.label, t.normX, t.normY, t.kind == "script");
                }
            }
        }

        if (showCrosshair) {
            float cx = static_cast<float>(subX + subW * 0.5);
            float cy = static_cast<float>(subY + subH * 0.5);
            BYTE ca = static_cast<BYTE>(std::clamp(aim.crosshairOpacity, 5, 100) * 255 / 100);
            int r = 255, gr = 153, b = 0;
            if (aim.crosshairColor.size() == 7 && aim.crosshairColor[0] == '#') {
                unsigned int hex = 0;
                if (sscanf_s(aim.crosshairColor.c_str() + 1, "%x", &hex) == 1) {
                    r = (hex >> 16) & 0xFF;
                    gr = (hex >> 8) & 0xFF;
                    b = hex & 0xFF;
                }
            }
            float sz = static_cast<float>(std::clamp(aim.crosshairSize, 1, 20) * 3);
            Gdiplus::Pen cp(Gdiplus::Color(ca, r, gr, b), 2.0f);
            Gdiplus::SolidBrush cb(Gdiplus::Color(ca, r, gr, b));
            if (aim.crosshairStyle == "Dot") {
                g.FillEllipse(&cb, cx - sz * 0.35f, cy - sz * 0.35f, sz * 0.7f, sz * 0.7f);
            } else if (aim.crosshairStyle == "Circle") {
                g.DrawEllipse(&cp, cx - sz, cy - sz, sz * 2.0f, sz * 2.0f);
                g.FillEllipse(&cb, cx - 2.0f, cy - 2.0f, 4.0f, 4.0f);
            } else {
                g.DrawLine(&cp, cx - sz, cy, cx - 3.0f, cy);
                g.DrawLine(&cp, cx + 3.0f, cy, cx + sz, cy);
                g.DrawLine(&cp, cx, cy - sz, cx, cy - 3.0f);
                g.DrawLine(&cp, cx, cy + 3.0f, cx, cy + sz);
            }
        }
    }

    POINT ptDst{m_currentViewportRect.left, m_currentViewportRect.top};
    ClientToScreen(m_hwnd, &ptDst);
    POINT ptSrc{0, 0};
    SIZE szWnd{vpW, vpH};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(m_hudHwnd, screenDc, &ptDst, &szWnd, memDc, &ptSrc, 0, &bf, ULW_ALPHA);
    SetWindowPos(m_hudHwnd, m_overlayHwnd, ptDst.x, ptDst.y, vpW, vpH, SWP_NOACTIVATE | SWP_SHOWWINDOW);

    SelectObject(memDc, oldBmp);
    DeleteObject(dib);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
}

void AppWindow::UpdateDetectedCategory() {
    bool isFps = IsFpsPackageOrLabel(m_activeGamePkg, m_activeGameLabel) || (m_input && m_input->IsAimEnabled());
    m_detectedCategory = isFps ? "fps" : "general";
}

void AppWindow::BroadcastFullState() {
    if (!m_webview || !m_webview->IsReady()) return;

    json::Object state;
    state["type"] = "state_sync";
    state["appName"] = MSI_APP_MIRROR_NAME;
    state["version"] = MSI_APP_MIRROR_VERSION;
    state["versionDisplay"] = MSI_APP_MIRROR_VERSION_DISPLAY;
    state["sidebarOpen"] = m_sidebarOpen;
    state["maximized"] = IsZoomed(m_hwnd) != FALSE;
    state["fullscreen"] = m_fullscreen;
    state["pinToTop"] = m_pinToTop;
    state["fixWindowSize"] = m_fixWindowSize;
    state["volume"] = m_volume;
    state["muted"] = m_muted;
    state["airplaneMode"] = m_airplaneMode;
    state["ecoMode"] = m_ecoMode;
    state["ecoSound"] = m_ecoSound;
    state["ecoFps"] = m_ecoFps;
    state["gameControls"] = m_input ? m_input->IsGameControlsEnabled() : true;
    state["onScreenControls"] = m_onScreenControls;
    state["controlsOpacity"] = m_controlsOpacity;
    state["scheme"] = m_input ? m_input->GetScheme() : "Default";
    state["recording"] = (m_session && m_session->IsRecording());
    state["recordingMacro"] = m_input ? m_input->IsRecordingMacro() : false;
    state["gpuName"] = m_renderer ? WideToUtf8(m_renderer->GetAdapterName()) : "Direct3D 11";
    state["adbAvailable"] = m_adb ? m_adb->IsAvailable() : false;
    state["connected"] = m_session ? m_session->IsConnected() : false;
    state["deviceName"] = m_session ? m_session->GetDeviceName() : "";
    state["serial"] = m_session ? m_session->GetActiveSerial() : "";
    state["viewMode"] = m_viewMode;
    state["isLandscape"] = m_lastVideoLandscape;
    state["mirrorDockWidth"] = m_mirrorDockLogicalW;
    state["mirrorDockTop"] = m_mirrorDockLogicalTop;
    state["mirrorDockHeight"] = m_mirrorDockLogicalH;
    double dpr = static_cast<double>(m_dpi) / 96.0;
    double vpX = static_cast<double>(m_currentViewportRect.left);
    double vpY = static_cast<double>(m_currentViewportRect.top);
    double vpW = static_cast<double>(m_currentViewportRect.right - m_currentViewportRect.left);
    double vpH = static_cast<double>(m_currentViewportRect.bottom - m_currentViewportRect.top);
    double activeX = vpX, activeY = vpY, activeW = vpW, activeH = vpH;
    uint32_t activeVidW = m_renderer ? m_renderer->GetVideoWidth() : 0;
    uint32_t activeVidH = m_renderer ? m_renderer->GetVideoHeight() : 0;
    if (activeVidW > 0 && activeVidH > 0 && vpW > 0.0 && vpH > 0.0) {
        double vidAspect = static_cast<double>(activeVidW) / static_cast<double>(activeVidH);
        double vpAspect = vpW / vpH;
        if (vpAspect > vidAspect) {
            activeW = vpH * vidAspect;
            activeX = vpX + (vpW - activeW) * 0.5;
        } else {
            activeH = vpW / vidAspect;
            activeY = vpY + (vpH - activeH) * 0.5;
        }
    }
    json::Object vpObj;
    vpObj["x"] = activeX / dpr;
    vpObj["y"] = activeY / dpr;
    vpObj["w"] = activeW / dpr;
    vpObj["h"] = activeH / dpr;
    state["vpRect"] = std::move(vpObj);
    state["videoResets"] = m_session ? static_cast<int>(m_session->GetVideoResetCount()) : 0;
    state["appsLoading"] = m_appsLoading;
    state["settings"] = m_settings;
    state["batteryLevel"] = m_batteryLevel;
    state["batteryTempC"] = m_batteryTempC;
    {
        json::Array spkArr;
        for (const auto& s : m_speakerNames) spkArr.push_back(s);
        state["speakersList"] = std::move(spkArr);
        json::Array micArr;
        for (const auto& m : m_micNames) micArr.push_back(m);
        state["micsList"] = std::move(micArr);
        json::Array encArr;
        for (const auto& e : m_detectedEncoders) encArr.push_back(e);
        state["detectedEncoders"] = std::move(encArr);
    }
    if (m_input) {
        UpdateDetectedCategory();
        state["bindings"] = m_input->ExportBindingsJson();
        state["profiles"] = m_input->ExportProfilesJson();
        state["activeCategory"] = m_input->GetCategory();
        state["detectedCategory"] = m_detectedCategory;
        state["profileActiveForApp"] = m_input->IsProfileActiveForForeground();
        state["macros"] = m_input->ExportMacrosJson();
        state["macroLogs"] = m_input->ExportMacroLogsJson();
        state["macroStepCount"] = static_cast<int>(m_input->GetRecordedStepCount());
    }
    state["controlsEditorOpen"] = m_controlsEditorOpen;
    state["activeGamePkg"] = m_activeGamePkg;
    state["activeGameLabel"] = m_activeGameLabel;
    m_webview->PostJson(json::Value(std::move(state)));
    SyncHudOverlay();
}

void AppWindow::SendToast(const std::string& text) {
    if (!m_webview || !m_webview->IsReady()) return;
    json::Object msg;
    msg["type"] = "toast";
    msg["text"] = text;
    m_webview->PostJson(json::Value(std::move(msg)));
}

void AppWindow::ToggleFullscreen() {
    m_fullscreen = !m_fullscreen;
    if (m_fullscreen) {
        GetWindowPlacement(m_hwnd, &m_savedPlacement);
        HMONITOR mon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(mon, &mi);
        SetWindowPos(m_hwnd, HWND_TOP,
            mi.rcMonitor.left, mi.rcMonitor.top,
            mi.rcMonitor.right - mi.rcMonitor.left,
            mi.rcMonitor.bottom - mi.rcMonitor.top,
            SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        SendToast("Press F11 or Esc to exit fullscreen");
    } else {
        SetWindowPlacement(m_hwnd, &m_savedPlacement);
        SetWindowPos(m_hwnd, m_pinToTop ? HWND_TOPMOST : HWND_NOTOPMOST,
            0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
    UpdateLayout();
    BroadcastFullState();
}

void AppWindow::SetPinToTop(bool pin) {
    m_pinToTop = pin;
    m_settings["pinToTop"] = m_pinToTop;
    SaveSettings();
    HWND z = pin ? HWND_TOPMOST : HWND_NOTOPMOST;
    SetWindowPos(m_hwnd, z, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(m_overlayHwnd, z, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    BroadcastFullState();
}

void AppWindow::SetFixWindowSize(bool fix) {
    m_fixWindowSize = fix;
    m_settings["fixWindowSize"] = m_fixWindowSize;
    SaveSettings();
    SyncOverlayBoundsAndRegion();
    BroadcastFullState();
}

void AppWindow::PromptAndInstallApk() {
    wchar_t fileBuf[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFilter = L"Android Package (*.apk)\0*.apk\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"Select APK to Install";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

    if (GetOpenFileNameW(&ofn)) {
        InstallApkFileAsync(fileBuf);
    }
}

void AppWindow::InstallApkFileAsync(const std::wstring& apkPath) {
    std::string filename = WideToUtf8(fs::path(apkPath).filename().wstring());
    SendToast("Installing " + filename + "...");

    std::thread([this, apkPath, filename]() {
        std::string serial = m_session ? m_session->GetActiveSerial() : "";
        if (serial.empty() && m_adb) {
            auto devs = m_adb->ListDevices();
            if (!devs.empty()) serial = devs[0].serial;
        }
        std::string outMsg;
        bool ok = (!serial.empty() && m_adb) ? m_adb->InstallApk(serial, apkPath, outMsg) : false;

        if (ok && !serial.empty()) {
            json::Object refreshEv;
            refreshEv["type"] = "trigger_apps_refresh";
            refreshEv["serial"] = serial;
            auto* rStr = new std::string(json::stringify(json::Value(std::move(refreshEv))));
            PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(rStr), 0);
        }

        json::Object ev;
        ev["type"] = "toast";
        ev["text"] = ok ? ("Installed " + filename) :
                     (serial.empty() ? "No Android device connected via ADB" : ("APK install failed: " + filename));
        auto* heapStr = new std::string(json::stringify(json::Value(std::move(ev))));
        PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(heapStr), 0);
    }).detach();
}

void AppWindow::TakeScreenshot() {
    fs::path outFile = fs::path(GetCapturesDir()) / TimestampFilename(L"Screenshot", L".png");
    if (m_renderer && m_renderer->CaptureScreenshotPng(outFile.wstring())) {
        PlayShutterSound();
        SendToast("Screenshot saved: " + WideToUtf8(outFile.wstring()));
    } else {
        SendToast("Failed to capture screenshot");
    }
}

void AppWindow::ToggleScreenRecording() {
    if (!m_session) return;
    if (!m_session->IsRecording()) {
        if (!m_session->IsConnected()) {
            SendToast("Connect an Android device to record gameplay");
            return;
        }
        fs::path outMp4 = fs::path(GetCapturesDir()) / TimestampFilename(L"Gameplay", L".mp4");
        if (m_session->StartRecording(outMp4.wstring())) {
            SendToast("Screen recording started");
        } else {
            SendToast("Unable to start screen recording");
        }
    } else {
        std::wstring saved = m_session->StopRecording();
        if (!saved.empty() && fs::exists(saved)) {
            SendToast("Recording saved: " + WideToUtf8(saved));
        } else {
            SendToast("Recording stopped (no frames captured)");
        }
    }
    BroadcastFullState();
}

void AppWindow::OpenMediaFolder() {
    std::wstring dir = GetCapturesDir();
    ShellExecuteW(m_hwnd, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool AppWindow::IsPinnedGame(const std::string& pkg) const {
    return std::find(m_pinnedGamePkgs.begin(), m_pinnedGamePkgs.end(), pkg) != m_pinnedGamePkgs.end();
}

void AppWindow::LoadCustomGames() {
    std::ifstream ifs(fs::path(GetConfigDir()) / L"custom_games.json");
    if (!ifs.is_open()) return;
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    auto parsed = json::parse(content);
    if (!parsed.isArray()) return;
    std::lock_guard<std::mutex> lock(m_appsMutex);
    m_pinnedGamePkgs.clear();
    for (const auto& v : parsed.asArray()) {
        if (v.isString()) m_pinnedGamePkgs.push_back(v.asString());
    }
}

void AppWindow::SaveCustomGames() {
    json::Array arr;
    {
        std::lock_guard<std::mutex> lock(m_appsMutex);
        for (const auto& p : m_pinnedGamePkgs) arr.push_back(p);
    }
    std::ofstream ofs(fs::path(GetConfigDir()) / L"custom_games.json", std::ios::trunc);
    if (ofs.is_open()) ofs << json::stringify(json::Value(std::move(arr)));
}

void AppWindow::LoadSettings() {
    m_settings = DefaultSettingsJson();
    std::ifstream ifs(fs::path(GetConfigDir()) / L"settings.json");
    if (!ifs.is_open()) return;
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    auto parsed = json::parse(content);
    if (!parsed.isObject()) return;

    auto& dst = m_settings.asObjectMut();
    for (const auto& [k, v] : parsed.asObject()) {
        if (k == "shortcuts" && v.isObject() && dst["shortcuts"].isObject()) {
            auto& scDst = dst["shortcuts"].asObjectMut();
            for (const auto& [sk, sv] : v.asObject()) {
                scDst[sk] = sv;
            }
        } else {
            dst[k] = v;
        }
    }
}

void AppWindow::SaveSettings() {
    std::ofstream ofs(fs::path(GetConfigDir()) / L"settings.json", std::ios::trunc);
    if (ofs.is_open()) ofs << json::stringify(m_settings);
}

void AppWindow::RefreshAudioDevices() {
    auto enumWasapi = [](EDataFlow flow, std::vector<std::string>& outNames) {
        IMMDeviceEnumerator* pEnum = nullptr;
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pEnum));
        if (FAILED(hr) || !pEnum) return false;
        IMMDeviceCollection* pCol = nullptr;
        hr = pEnum->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &pCol);
        if (SUCCEEDED(hr) && pCol) {
            UINT count = 0;
            pCol->GetCount(&count);
            for (UINT i = 0; i < count; ++i) {
                IMMDevice* pDev = nullptr;
                if (SUCCEEDED(pCol->Item(i, &pDev)) && pDev) {
                    IPropertyStore* pProps = nullptr;
                    if (SUCCEEDED(pDev->OpenPropertyStore(STGM_READ, &pProps)) && pProps) {
                        PROPVARIANT varName;
                        PropVariantInit(&varName);
                        if (SUCCEEDED(pProps->GetValue(PKEY_Device_FriendlyName, &varName)) && varName.vt == VT_LPWSTR && varName.pwszVal) {
                            std::string name = WideToUtf8(varName.pwszVal);
                            if (!name.empty() && std::find(outNames.begin(), outNames.end(), name) == outNames.end()) {
                                outNames.push_back(name);
                            }
                        }
                        PropVariantClear(&varName);
                        pProps->Release();
                    }
                    pDev->Release();
                }
            }
            pCol->Release();
        }
        pEnum->Release();
        return true;
    };

    m_speakerNames.clear();
    m_speakerNames.push_back("Windows default");
    if (!enumWasapi(eRender, m_speakerNames)) {
        UINT outCount = waveOutGetNumDevs();
        for (UINT i = 0; i < outCount; ++i) {
            WAVEOUTCAPSW caps{};
            if (waveOutGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
                std::string name = WideToUtf8(caps.szPname);
                if (!name.empty()) m_speakerNames.push_back(name);
            }
        }
    }
    m_speakerNames.push_back("Phone speaker");

    m_micNames.clear();
    m_micNames.push_back("Windows default");
    if (!enumWasapi(eCapture, m_micNames)) {
        UINT inCount = waveInGetNumDevs();
        for (UINT i = 0; i < inCount; ++i) {
            WAVEINCAPSW caps{};
            if (waveInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
                std::string name = WideToUtf8(caps.szPname);
                if (!name.empty()) m_micNames.push_back(name);
            }
        }
    }
    m_micNames.push_back("Phone microphone");
}

void AppWindow::UpdateDiscordPresence(const std::string& activityText) {
    bool enabled = m_settings["discordConnect"].asBool(false);
    std::string appId = m_settings["discordAppId"].asString("1579037416805900391");
    std::string stateLine = activityText;
    if (stateLine.empty()) {
        std::string dev = m_session ? m_session->GetDeviceName() : "";
        stateLine = !dev.empty() ? ("Mirroring " + dev) : "Idle";
    }

    m_bgWorkers.fetch_add(1);
    std::thread([this, enabled, appId, stateLine]() {
        std::lock_guard<std::mutex> lock(m_discordMutex);
        if (!enabled) {
            if (m_discordPipe != INVALID_HANDLE_VALUE) {
                CloseHandle(m_discordPipe);
                m_discordPipe = INVALID_HANDLE_VALUE;
            }
            m_discordHandshakeDone = false;
            m_bgWorkers.fetch_sub(1);
            return;
        }
        if (m_alive.load()) {
            auto sendFrame = [&](HANDLE pipe, uint32_t op, const std::string& jsonBody) -> bool {
                uint32_t hdr[2] = {op, static_cast<uint32_t>(jsonBody.size())};
                DWORD written = 0;
                if (!WriteFile(pipe, hdr, 8, &written, nullptr) || written != 8) return false;
                if (!WriteFile(pipe, jsonBody.data(), static_cast<DWORD>(jsonBody.size()), &written, nullptr)) return false;
                return written == static_cast<DWORD>(jsonBody.size());
            };
            auto drainReply = [&](HANDLE pipe) {
                DWORD avail = 0;
                for (int w = 0; w < 25; ++w) {
                    if (PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr) && avail >= 8) break;
                    Sleep(20);
                }
                if (avail >= 8) {
                    uint8_t buf[2048]{};
                    DWORD rd = 0;
                    ReadFile(pipe, buf, sizeof(buf), &rd, nullptr);
                }
            };

            if (m_discordPipe == INVALID_HANDLE_VALUE) {
                for (int idx = 0; idx < 10; ++idx) {
                    std::wstring pipeName = L"\\\\.\\pipe\\discord-ipc-" + std::to_wstring(idx);
                    m_discordPipe = CreateFileW(pipeName.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
                    if (m_discordPipe != INVALID_HANDLE_VALUE) break;
                }
                m_discordHandshakeDone = false;
            }

            if (m_discordPipe != INVALID_HANDLE_VALUE) {
                if (!m_discordHandshakeDone) {
                    json::Object hs;
                    hs["v"] = 1;
                    hs["client_id"] = appId;
                    if (sendFrame(m_discordPipe, 0, json::stringify(json::Value(std::move(hs))))) {
                        drainReply(m_discordPipe);
                        m_discordHandshakeDone = true;
                    } else {
                        CloseHandle(m_discordPipe);
                        m_discordPipe = INVALID_HANDLE_VALUE;
                    }
                }
                if (m_discordPipe != INVALID_HANDLE_VALUE && m_discordHandshakeDone) {
                    static const long long s_startSec = std::chrono::duration_cast<std::chrono::seconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count();
                    json::Object ts;
                    ts["start"] = static_cast<double>(s_startSec);
                    json::Object act;
                    act["details"] = "MSI App Mirror";
                    act["state"] = stateLine;
                    act["timestamps"] = std::move(ts);
                    json::Object args;
                    args["pid"] = static_cast<int>(GetCurrentProcessId());
                    args["activity"] = std::move(act);
                    json::Object cmd;
                    cmd["cmd"] = "SET_ACTIVITY";
                    cmd["args"] = std::move(args);
                    cmd["nonce"] = std::to_string(GetTickCount64());
                    if (sendFrame(m_discordPipe, 1, json::stringify(json::Value(std::move(cmd))))) {
                        drainReply(m_discordPipe);
                    } else {
                        CloseHandle(m_discordPipe);
                        m_discordPipe = INVALID_HANDLE_VALUE;
                        m_discordHandshakeDone = false;
                    }
                }
            }
        }
        m_bgWorkers.fetch_sub(1);
    }).detach();
}

void AppWindow::ApplySettingsToDeviceAndStream(const json::Value& prevSettings) {
    if (m_session) {
        MirrorStreamConfig cfg = m_session->GetStreamConfig();
        int maxSz = m_settings["maxSize"].asInt(1920);
        cfg.maxSize = (maxSz <= 0) ? 0 : maxSz;
        cfg.bitRate = ParseBitrateBps(m_settings["videoBitrate"].asString("12M"));
        int fpsLim = m_settings["fpsLimit"].asInt(0);
        cfg.maxFps = (fpsLim <= 0) ? 120 : std::clamp(fpsLim, 30, 240);
        cfg.enableVideo = m_settings["enableVideoStream"].asBool(true);

        std::string spk = m_settings["speakerDevice"].asString("Windows default");
        bool phoneSpeaker = (spk == "Phone speaker");
        cfg.enableAudio = !phoneSpeaker && m_settings["enableAudioStream"].asBool(true);
        m_session->SetAudioEnabled(cfg.enableAudio);

        auto matchAudioName = [](const std::string& full, const std::string& cap31) -> bool {
            if (full.empty() || cap31.empty()) return false;
            if (full.find(cap31) != std::string::npos || cap31.find(full) != std::string::npos) return true;
            auto p1 = full.find('(');
            auto p2 = cap31.find('(');
            if (p1 != std::string::npos && p2 != std::string::npos) {
                std::string s1 = full.substr(p1 + 1);
                std::string s2 = cap31.substr(p2 + 1);
                if (s2.size() >= 6 && s1.find(s2.substr(0, std::min<size_t>(s2.size(), 12))) != std::string::npos) return true;
            }
            return false;
        };

        UINT devId = WAVE_MAPPER;
        if (!phoneSpeaker && spk != "Windows default") {
            UINT outCount = waveOutGetNumDevs();
            for (UINT i = 0; i < outCount; ++i) {
                WAVEOUTCAPSW caps{};
                if (waveOutGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
                    if (matchAudioName(spk, WideToUtf8(caps.szPname))) {
                        devId = i;
                        break;
                    }
                }
            }
        }
        m_session->SetWaveOutDeviceId(devId);

        std::string mic = m_settings["micDevice"].asString("Windows default");
        bool usePcMic = (mic != "Phone microphone");
        UINT micDevId = WAVE_MAPPER;
        if (usePcMic && mic != "Windows default") {
            UINT inCount = waveInGetNumDevs();
            for (UINT i = 0; i < inCount; ++i) {
                WAVEINCAPSW caps{};
                if (waveInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
                    if (matchAudioName(mic, WideToUtf8(caps.szPname))) {
                        micDevId = i;
                        break;
                    }
                }
            }
        }
        m_session->SetWaveInDeviceId(micDevId, usePcMic);
        m_session->UpdateStreamConfig(cfg);

        bool turnOff = m_settings["turnOffDeviceScreen"].asBool(false);
        if (turnOff != prevSettings["turnOffDeviceScreen"].asBool(false) && m_session->IsConnected()) {
            m_session->SendSetDisplayPower(!turnOff);
        }
    }

    if (m_settings["discordConnect"].asBool(false) != prevSettings["discordConnect"].asBool(false)) {
        UpdateDiscordPresence(!m_activeGameLabel.empty() ? ("Playing " + m_activeGameLabel) : "");
    }

    std::string serial = m_session ? m_session->GetActiveSerial() : "";
    if (!serial.empty() && m_adb) {
        json::Value cur = m_settings;
        json::Value prev = prevSettings;
        m_bgWorkers.fetch_add(1);
        std::thread([this, serial, cur, prev]() {
            if (m_alive.load()) {
                if (cur["performanceMode"].asBool(false) != prev["performanceMode"].asBool(false)) {
                    m_adb->SetPerformanceMode(serial, cur["performanceMode"].asBool(false));
                }
                if (cur["fastAnimations"].asBool(false) != prev["fastAnimations"].asBool(false)) {
                    m_adb->SetFastAnimations(serial, cur["fastAnimations"].asBool(false));
                }
                int cw = cur["customWidth"].asInt(0);
                int ch = cur["customHeight"].asInt(0);
                int prevCw = prev["customWidth"].asInt(0);
                int prevCh = prev["customHeight"].asInt(0);
                if (cw != prevCw || ch != prevCh) {
                    if (cw >= 240 && ch >= 240) {
                        m_adb->SetCustomDisplaySize(serial, cw, ch);
                        if (m_session && m_session->IsConnected()) {
                            m_session->RequestReconnect();
                        }
                    } else if (prevCw > 0 || prevCh > 0) {
                        m_adb->SetCustomDisplaySize(serial, 0, 0);
                        if (m_session && m_session->IsConnected()) {
                            m_session->RequestReconnect();
                        }
                    }
                }
                int dpiVal = cur["pixelDensity"].asInt(0);
                int prevDpi = prev["pixelDensity"].asInt(0);
                if (dpiVal != prevDpi) {
                    m_adb->SetCustomDensity(serial, dpiVal > 0 ? dpiVal : 0);
                }
                std::string orient = cur["screenOrientation"].asString("auto");
                if (orient != prev["screenOrientation"].asString("auto")) {
                    m_adb->SetRotationMode(serial, orient);
                }
                int ptrSpeed = cur["pointerSpeed"].asInt(-99);
                if (ptrSpeed != prev["pointerSpeed"].asInt(-99) && ptrSpeed != -99) {
                    m_adb->SetPointerSpeed(serial, ptrSpeed);
                }
                if (cur["showTouches"].asBool(false) != prev["showTouches"].asBool(false)) {
                    m_adb->SetShowTouches(serial, cur["showTouches"].asBool(false));
                }
                if (cur["pointerLocation"].asBool(false) != prev["pointerLocation"].asBool(false)) {
                    m_adb->SetPointerLocation(serial, cur["pointerLocation"].asBool(false));
                }
                if (cur["connectLocal5555"].asBool(false) && !prev["connectLocal5555"].asBool(false)) {
                    std::string msgOut;
                    m_adb->ConnectWireless("127.0.0.1:5555", msgOut);
                }
            }
            m_bgWorkers.fetch_sub(1);
        }).detach();
    }
}

void AppWindow::LoadCachedApps(const std::string& serial) {
    if (serial.empty()) return;
    fs::path cacheFile = fs::path(GetConfigDir()) / (L"apps_" + Utf8ToWide(serial) + L".json");
    std::ifstream ifs(cacheFile);
    if (!ifs.is_open()) return;
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    auto parsed = json::parse(content);
    if (!parsed.isArray()) return;

    std::lock_guard<std::mutex> lock(m_appsMutex);
    m_installedApps.clear();
    for (const auto& item : parsed.asArray()) {
        AndroidAppInfo app;
        app.packageName = item["packageName"].asString();
        app.label = item["label"].asString();
        app.isGame = item["isGame"].asBool(false);
        app.iconRelPath = item["icon"].asString();
        if (!app.packageName.empty()) m_installedApps.push_back(std::move(app));
    }
}

void AppWindow::SaveCachedApps(const std::string& serial, const std::vector<AndroidAppInfo>& apps) {
    if (serial.empty()) return;
    json::Array arr;
    for (const auto& app : apps) {
        json::Object o;
        o["packageName"] = app.packageName;
        o["label"] = app.label;
        o["isGame"] = app.isGame;
        o["icon"] = app.iconRelPath;
        arr.push_back(std::move(o));
    }
    fs::path cacheFile = fs::path(GetConfigDir()) / (L"apps_" + Utf8ToWide(serial) + L".json");
    std::ofstream ofs(cacheFile, std::ios::trunc);
    if (ofs.is_open()) ofs << json::stringify(json::Value(std::move(arr)));
}

json::Value AppWindow::BuildAppsPayload() const {
    std::lock_guard<std::mutex> lock(m_appsMutex);
    json::Object root;
    root["type"] = "apps_sync";
    root["loading"] = m_appsLoading;
    json::Array arr;
    for (const auto& app : m_installedApps) {
        json::Object o;
        o["packageName"] = app.packageName;
        o["label"] = app.label;
        bool pinned = IsPinnedGame(app.packageName);
        o["isGame"] = app.isGame || pinned;
        o["pinned"] = pinned;
        o["icon"] = app.iconRelPath;
        arr.push_back(std::move(o));
    }
    root["apps"] = std::move(arr);
    return json::Value(std::move(root));
}

void AppWindow::BroadcastApps() {
    if (!m_webview || !m_webview->IsReady()) return;
    m_webview->PostJson(BuildAppsPayload());
}

void AppWindow::FetchAppsAsync(const std::string& serial, bool forceRefresh) {
    if (serial.empty() || !m_adb) return;
    {
        std::lock_guard<std::mutex> lock(m_appsMutex);
        if (m_appsLoading) return;
        if (!forceRefresh && m_appsLoadedSerial == serial && !m_installedApps.empty()) {
            return;
        }
        m_appsLoading = true;
    }

    LoadCachedApps(serial);
    BroadcastApps();

    std::wstring iconDir = app_paths::IsDirectoryWritable(m_uiFolder)
        ? (fs::path(m_uiFolder) / L"app_icons").wstring()
        : (app_paths::GetWritableDataRoot() / L"app_icons").wstring();
    wchar_t exeDir[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exeDir, MAX_PATH);
    PathRemoveFileSpecW(exeDir);
    fs::path serverJar = fs::path(exeDir) / L"scrcpy-server";

    m_bgWorkers.fetch_add(1);
    std::thread([this, serial, iconDir, jar = serverJar.wstring()]() {
        if (m_alive.load()) {
            auto apps = m_adb->FetchInstalledAppsWithIcons(serial, jar, iconDir);
            for (int retry = 0; retry < 2 && apps.empty() && m_alive.load(); ++retry) {
                Sleep(1500); // device may still be busy starting the mirror server
                apps = m_adb->FetchInstalledAppsWithIcons(serial, jar, iconDir);
            }
            if (m_alive.load()) {
                {
                    std::lock_guard<std::mutex> lock(m_appsMutex);
                    if (!apps.empty()) {
                        m_installedApps = apps;
                        m_appsLoadedSerial = serial;
                        SaveCachedApps(serial, apps);
                    }
                    m_appsLoading = false;
                }
                auto* heapStr = new std::string(json::stringify(BuildAppsPayload()));
                PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(heapStr), 0);
            }
        }
        m_bgWorkers.fetch_sub(1);
    }).detach();
}

void AppWindow::HandleWebMessage(const json::Value& msg) {
    std::string type = msg["type"].asString();

    if (type == "ui_ready") {
        m_uiReadyMsgReceived = true;
        BroadcastFullState();
    } else if (type == "js_error") {
        m_lastJsError = msg["message"].asString();
    } else if (type == "set_hit_rects") {
        m_dynamicHitRects.clear();
        m_modalCoversAll = msg["modalFull"].asBool(false);
        double dpr = static_cast<double>(m_dpi) / 96.0;
        if (msg.contains("rects") && msg["rects"].isArray()) {
            for (const auto& r : msg["rects"].asArray()) {
                RECT pxRect{};
                pxRect.left   = static_cast<LONG>(std::floor(r["x"].asDouble() * dpr));
                pxRect.top    = static_cast<LONG>(std::floor(r["y"].asDouble() * dpr));
                pxRect.right  = static_cast<LONG>(std::ceil((r["x"].asDouble() + r["w"].asDouble()) * dpr));
                pxRect.bottom = static_cast<LONG>(std::ceil((r["y"].asDouble() + r["h"].asDouble()) * dpr));
                m_dynamicHitRects.push_back(pxRect);
            }
        }
        SyncOverlayBoundsAndRegion();
    } else if (type == "window_drag") {
        ReleaseCapture();
        SetForegroundWindow(m_hwnd);
        SendMessageW(m_hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
    } else if (type == "window_minimize") {
        ShowWindow(m_hwnd, SW_MINIMIZE);
    } else if (type == "window_maximize_toggle") {
        if (!m_fixWindowSize) {
            ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
            BroadcastFullState();
        }
    } else if (type == "window_close") {
        DestroyWindow(m_hwnd);
    } else if (type == "toggle_sidebar") {
        m_sidebarOpen = !m_sidebarOpen;
        m_settings["sidebarOpen"] = m_sidebarOpen;
        SaveSettings();
        UpdateLayout();
        BroadcastFullState();
    } else if (type == "set_pin_to_top") {
        SetPinToTop(msg["value"].asBool(!m_pinToTop));
    } else if (type == "set_fix_window_size") {
        SetFixWindowSize(msg["value"].asBool(!m_fixWindowSize));
    } else if (type == "toggle_fullscreen") {
        ToggleFullscreen();
    } else if (type == "nav_back") {
        if (m_input) m_input->TriggerAndroidBack();
        SetFocus(m_hwnd);
    } else if (type == "nav_home") {
        if (m_fullscreen) {
            ToggleFullscreen();
        }
        if (m_viewMode != "home") {
            m_viewMode = "home";
            UpdateLayout();
            BroadcastFullState();
        } else if (m_input) {
            m_input->TriggerAndroidHome();
        }
        SetFocus(m_hwnd);
    } else if (type == "nav_recents") {
        std::string serial = m_session ? m_session->GetActiveSerial() : "";
        if (serial.empty() && m_adb) {
            auto devs = m_adb->ListDevices();
            if (!devs.empty()) serial = devs[0].serial;
        }
        if (serial.empty()) {
            SendToast("Connect an Android device to view recent apps");
        } else if (m_adb) {
            std::thread([this, serial]() {
                auto pkgs = m_adb->GetRecentPackages(serial);
                json::Object resp;
                resp["type"] = "show_recents";
                json::Array arr;
                std::lock_guard<std::mutex> lock(m_appsMutex);
                for (const auto& pkg : pkgs) {
                    json::Object item;
                    item["packageName"] = pkg;
                    item["label"] = pkg;
                    item["icon"] = "";
                    for (const auto& a : m_installedApps) {
                        if (a.packageName == pkg) {
                            item["label"] = a.label;
                            item["icon"] = a.iconRelPath;
                            break;
                        }
                    }
                    arr.push_back(std::move(item));
                }
                resp["tasks"] = std::move(arr);
                auto* heapStr = new std::string(json::stringify(json::Value(std::move(resp))));
                PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(heapStr), 0);
            }).detach();
        }
    } else if (type == "force_stop_app") {
        std::string pkg = msg["packageName"].asString();
        std::string serial = m_session ? m_session->GetActiveSerial() : "";
        if (serial.empty() && m_adb) {
            auto devs = m_adb->ListDevices();
            if (!devs.empty()) serial = devs[0].serial;
        }
        if (!serial.empty() && !pkg.empty() && m_adb) {
            std::thread([this, serial, pkg]() {
                m_adb->ForceStopApp(serial, pkg);
            }).detach();
        }
    } else if (type == "clear_recent_apps") {
        std::string serial = m_session ? m_session->GetActiveSerial() : "";
        if (serial.empty() && m_adb) {
            auto devs = m_adb->ListDevices();
            if (!devs.empty()) serial = devs[0].serial;
        }
        if (!serial.empty() && m_adb && msg.contains("packages") && msg["packages"].isArray()) {
            std::vector<std::string> pkgs;
            for (const auto& p : msg["packages"].asArray()) {
                if (p.isString()) pkgs.push_back(p.asString());
            }
            std::thread([this, serial, pkgs = std::move(pkgs)]() {
                for (const auto& pkg : pkgs) {
                    m_adb->ForceStopApp(serial, pkg);
                }
            }).detach();
        }
    } else if (type == "set_volume") {
        bool wasMuted = m_muted;
        if (msg.contains("volume")) m_volume = std::clamp(msg["volume"].asInt(m_volume), 0, 100);
        if (msg.contains("muted")) m_muted = msg["muted"].asBool(m_muted);
        if (wasMuted && !m_muted && m_volume == 0) {
            m_volume = 50;
        }
        if (m_session) {
            m_session->SetAudioOutputVolume(m_volume, m_muted);
        }
        bool commitAdb = msg["commit"].asBool(true);
        ULONGLONG now = GetTickCount64();
        if (commitAdb || (now - m_lastAdbVolumeTick > 140)) {
            m_lastAdbVolumeTick = now;
            std::string serial = m_session ? m_session->GetActiveSerial() : "";
            if (serial.empty() && m_adb) {
                auto devs = m_adb->ListDevices();
                if (!devs.empty()) serial = devs[0].serial;
            }
            if (!serial.empty() && m_adb) {
                int vol = m_volume;
                bool muted = m_muted;
                m_bgWorkers.fetch_add(1);
                std::thread([this, serial, vol, muted]() {
                    if (m_alive.load() && m_adb) {
                        m_adb->SetDeviceVolume(serial, vol, muted);
                    }
                    m_bgWorkers.fetch_sub(1);
                }).detach();
            }
        }
        if (msg["syncUi"].asBool(true)) {
            BroadcastFullState();
        }
    } else if (type == "set_game_controls") {
        if (msg.contains("enabled") && m_input) {
            bool en = msg["enabled"].asBool(true);
            m_input->SetGameControlsEnabled(en);
            m_settings["gameControlsEnabled"] = en;
            SaveSettings();
        }
        if (msg.contains("onScreen")) {
            m_onScreenControls = msg["onScreen"].asBool(false);
            m_settings["onScreenControls"] = m_onScreenControls;
            SaveSettings();
        }
        if (msg.contains("opacity")) {
            m_controlsOpacity = std::clamp(msg["opacity"].asInt(65), 5, 100);
            m_settings["controlsOpacity"] = m_controlsOpacity;
            SaveSettings();
        }
        if (msg.contains("scheme") && m_input) {
            m_input->SetScheme(msg["scheme"].asString("Standard"));
        }
        if (msg.contains("category") && m_input) {
            m_input->SetCategory(msg["category"].asString("general"));
        }
        if (msg.contains("sensX") && msg.contains("sensY") && m_input) {
            m_input->SetSensitivity(static_cast<float>(msg["sensX"].asDouble(1.30)),
                                    static_cast<float>(msg["sensY"].asDouble(1.70)));
        }
        if (msg.contains("bindings") && m_input) {
            m_input->ImportBindingsJson(msg["bindings"]);
        }
        UpdateDetectedCategory();
        SyncHudOverlay();
        BroadcastFullState();
    } else if (type == "set_controls_editor_open") {
        m_controlsEditorOpen = msg["open"].asBool(false);
        if (!m_controlsEditorOpen) {
            m_scriptEditingOpen = false;
            m_editorDraftJson = json::Value(nullptr);
            m_editorSelectedId.clear();
            m_editorHoverNodeKey.clear();
            m_editorHoverBtnKey.clear();
            m_editorDragKind.clear();
            m_dragGhostActive = false;
        } else {
            if (msg.contains("draft") && msg["draft"].isObject()) {
                m_editorDraftJson = msg["draft"];
            } else if (m_input) {
                m_editorDraftJson = m_input->ExportBindingsJson();
            }
            if (msg.contains("scriptEditing")) {
                m_scriptEditingOpen = msg["scriptEditing"].asBool(false);
            }
        }
        UpdateLayout();
        SyncHudOverlay();
        BroadcastFullState();
    } else if (type == "sync_editor_canvas") {
        if (msg.contains("draft") && msg["draft"].isObject()) {
            m_editorDraftJson = msg["draft"];
        }
        if (msg.contains("selectedId")) {
            m_editorSelectedId = msg["selectedId"].asString();
        }
        if (msg.contains("scriptEditing")) {
            m_scriptEditingOpen = m_controlsEditorOpen && msg["scriptEditing"].asBool(false);
        }
        SyncHudOverlay();
    } else if (type == "ce_drag_ghost") {
        bool active = m_controlsEditorOpen && msg["active"].asBool(false);
        m_dragGhostActive = active;
        if (active) {
            m_dragGhostKind = msg["kind"].asString();
            m_dragGhostNormX = std::clamp(static_cast<float>(msg["x"].asDouble(0.50)), 0.005f, 0.995f);
            m_dragGhostNormY = std::clamp(static_cast<float>(msg["y"].asDouble(0.50)), 0.005f, 0.995f);
        }
        SyncHudOverlay();
    } else if (type == "set_script_editing_open") {
        m_scriptEditingOpen = m_controlsEditorOpen && msg["open"].asBool(false);
        SyncHudOverlay();
    } else if (type == "focus_viewport") {
        SetForegroundWindow(m_hwnd);
        if (m_viewportHwnd) SetFocus(m_viewportHwnd);
    } else if (type == "create_profile" && m_input) {
        if (m_input->CreateProfile(msg["name"].asString(), msg["category"].asString("general"))) {
            SendToast("Created profile");
            BroadcastFullState();
        }
    } else if (type == "rename_profile" && m_input) {
        if (m_input->RenameProfile(msg["oldName"].asString(), msg["newName"].asString())) {
            BroadcastFullState();
        }
    } else if (type == "duplicate_profile" && m_input) {
        if (m_input->DuplicateProfile(msg["srcName"].asString(), msg["newName"].asString())) {
            BroadcastFullState();
        }
    } else if (type == "delete_profile" && m_input) {
        if (m_input->DeleteProfile(msg["name"].asString())) {
            BroadcastFullState();
        }
    } else if (type == "import_profile" && m_input) {
        if (m_input->ImportProfileJson(msg["profile"])) {
            SendToast("Control scheme imported");
            BroadcastFullState();
        }
    } else if (type == "reset_active_profile" && m_input) {
        m_input->ResetActiveProfile();
        SendToast("Control scheme reset");
        BroadcastFullState();
    } else if (type == "restore_all_defaults") {
        json::Value prev = m_settings;
        bool wasAirplane = m_airplaneMode;
        m_settings = DefaultSettingsJson();
        SaveSettings();
        {
            std::lock_guard<std::mutex> lock(m_appsMutex);
            m_pinnedGamePkgs.clear();
        }
        SaveCustomGames();
        if (m_input) {
            m_input->ResetAllProfilesToDefault();
            m_input->ClearAllMacros();
            m_input->SetGameControlsEnabled(true);
        }
        m_controlsEditorOpen = false;
        m_scriptEditingOpen = false;
        m_ecoMode = false;
        m_ecoSound = false;
        m_ecoFps = 5;
        m_onScreenControls = false;
        m_controlsOpacity = 65;
        m_muted = false;
        m_volume = 80;
        m_airplaneMode = false;
        if (m_session) m_session->SetAudioOutputVolume(m_volume, m_muted);
        if (m_renderer) m_renderer->SetEcoMode(false, 5);
        // Window / layout preferences
        if (m_fullscreen) ToggleFullscreen();
        if (m_pinToTop) SetPinToTop(false);
        if (m_fixWindowSize) SetFixWindowSize(false);
        if (IsZoomed(m_hwnd)) ShowWindow(m_hwnd, SW_RESTORE);
        m_sidebarOpen = true;
        m_viewMode = "home";
        {
            int screenW = GetSystemMetrics(SM_CXSCREEN);
            int screenH = GetSystemMetrics(SM_CYSCREEN);
            int initW = 1152;
            int initH = 682;
            int posX = std::max(20, (screenW - initW) / 2);
            int posY = std::max(20, (screenH - initH) / 2);
            SetWindowPos(m_hwnd, HWND_NOTOPMOST, posX, posY, initW, initH, SWP_NOACTIVATE);
        }
        ApplySettingsToDeviceAndStream(prev);
        // Undo every device-side tweak the app may have applied
        std::string serial = m_session ? m_session->GetActiveSerial() : "";
        if (!serial.empty() && m_adb) {
            m_bgWorkers.fetch_add(1);
            std::thread([this, serial, wasAirplane]() {
                if (m_alive.load()) {
                    m_adb->SetCustomDisplaySize(serial, 0, 0);
                    m_adb->SetCustomDensity(serial, 0);
                    m_adb->SetRotationMode(serial, "auto");
                    m_adb->SetPerformanceMode(serial, false);
                    m_adb->SetFastAnimations(serial, false);
                    m_adb->SetShowTouches(serial, false);
                    m_adb->SetPointerLocation(serial, false);
                    if (wasAirplane) m_adb->SetAirplaneMode(serial, false);
                    if (m_session && m_session->IsConnected()) m_session->RequestReconnect();
                }
                m_bgWorkers.fetch_sub(1);
            }).detach();
        }
        UpdateLayout();
        UpdateDetectedCategory();
        SyncHudOverlay();
        if (m_webview && m_webview->IsReady()) {
            json::Object rstEv;
            rstEv["type"] = "ui_restored_defaults";
            m_webview->PostJson(json::Value(std::move(rstEv)));
        }
        BroadcastApps();
        BroadcastFullState();
        SendToast("Everything restored to factory defaults");
    } else if (type == "trim_memory") {
        if (m_renderer) m_renderer->TrimGpuMemory();
        std::string serial = m_session ? m_session->GetActiveSerial() : "";
        std::thread([this, serial]() {
            int freedMB = m_adb ? m_adb->TrimMemory(serial) : 64;
            json::Object ev;
            ev["type"] = "toast";
            ev["text"] = std::to_string(freedMB) + " MB memory freed up";
            auto* heapStr = new std::string(json::stringify(json::Value(std::move(ev))));
            PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(heapStr), 0);
        }).detach();
    } else if (type == "install_apk") {
        PromptAndInstallApk();
    } else if (type == "take_screenshot") {
        TakeScreenshot();
    } else if (type == "toggle_recording") {
        ToggleScreenRecording();
    } else if (type == "open_videos") {
        OpenMediaFolder();
    } else if (type == "toggle_airplane") {
        m_airplaneMode = !m_airplaneMode;
        bool targetState = m_airplaneMode;
        std::string serial = m_session ? m_session->GetActiveSerial() : "";
        std::thread([this, serial, targetState]() {
            if (!serial.empty() && m_adb) {
                m_adb->SetAirplaneMode(serial, targetState);
            }
        }).detach();
        SendToast(m_airplaneMode ? "Airplane mode enabled" : "Airplane mode disabled");
        BroadcastFullState();
    } else if (type == "rotate") {
        std::string mode = msg["mode"].asString("rotate");
        if (mode == "rotate" && m_session && m_session->IsConnected()) {
            m_session->SendRotateDevice();
        }
        std::string serial = m_session ? m_session->GetActiveSerial() : "";
        if (!serial.empty() && m_adb) {
            std::thread([this, serial, mode]() {
                m_adb->SetRotationMode(serial, mode);
            }).detach();
        } else if (mode == "portrait" && !IsZoomed(m_hwnd) && !m_fixWindowSize) {
            SetWindowPos(m_hwnd, nullptr, 0, 0, 520, 860, SWP_NOMOVE | SWP_NOZORDER);
        } else if (mode == "landscape" && !IsZoomed(m_hwnd) && !m_fixWindowSize) {
            SetWindowPos(m_hwnd, nullptr, 0, 0, 1152, 682, SWP_NOMOVE | SWP_NOZORDER);
        }
    } else if (type == "set_eco_mode") {
        if (msg.contains("enabled")) m_ecoMode = msg["enabled"].asBool(m_ecoMode);
        if (msg.contains("sound")) m_ecoSound = msg["sound"].asBool(m_ecoSound);
        if (msg.contains("fps")) m_ecoFps = std::clamp(msg["fps"].asInt(m_ecoFps), 1, 30);
        m_settings["ecoMode"] = m_ecoMode;
        m_settings["ecoSound"] = m_ecoSound;
        m_settings["ecoFps"] = m_ecoFps;
        SaveSettings();
        if (m_renderer) m_renderer->SetEcoMode(m_ecoMode, m_ecoFps);
        if (m_ecoMode && !m_ecoSound) {
            m_muted = true;
        }
        BroadcastFullState();
    } else if (type == "macro_record_toggle") {
        if (m_input) {
            if (!m_input->IsRecordingMacro()) {
                m_input->StartMacroRecording();
                SendToast("Recording macro... Perform actions in viewport");
            } else {
                auto def = m_input->StopMacroRecording(msg["name"].asString());
                SendToast("Saved " + def.name);
            }
            BroadcastFullState();
        }
    } else if (type == "macro_play") {
        std::string id = msg["id"].asString();
        if (m_input && m_input->PlayMacroById(id)) {
            SendToast("Playing macro");
        }
    } else if (type == "macro_delete") {
        std::string id = msg["id"].asString();
        if (m_input && m_input->DeleteMacroById(id)) {
            BroadcastFullState();
        }
    } else if (type == "macro_import") {
        if (m_input && m_input->ImportMacroJson(msg["macro"])) {
            SendToast("Macro imported");
            BroadcastFullState();
        }
    } else if (type == "macro_rename") {
        if (m_input && m_input->RenameMacroById(msg["id"].asString(), msg["name"].asString())) {
            BroadcastFullState();
        }
    } else if (type == "update_stream_settings") {
        if (m_session) {
            MirrorStreamConfig cfg = m_session->GetStreamConfig();
            if (msg.contains("maxSize")) cfg.maxSize = msg["maxSize"].asInt(1920);
            if (msg.contains("bitRate")) cfg.bitRate = msg["bitRate"].asInt(12000000);
            if (msg.contains("maxFps"))  cfg.maxFps  = msg["maxFps"].asInt(120);
            m_session->UpdateStreamConfig(cfg);
            SendToast("Stream settings updated");
        }
    } else if (type == "focus_webview") {
        SetForegroundWindow(m_overlayHwnd);
        if (m_webview) m_webview->FocusWebView();
    } else if (type == "set_view_mode") {
        std::string mode = msg["mode"].asString("home");
        if (mode == "home" || mode == "mirror") {
            m_viewMode = mode;
            UpdateLayout();
            BroadcastFullState();
        }
    } else if (type == "refresh_apps") {
        std::string serial = m_session ? m_session->GetActiveSerial() : "";
        if (serial.empty() && m_adb) {
            auto devs = m_adb->ListDevices();
            if (!devs.empty()) serial = devs[0].serial;
        }
        if (!serial.empty()) {
            FetchAppsAsync(serial, true);
        }
    } else if (type == "launch_app") {
        std::string pkg = msg["packageName"].asString();
        std::string appLabel = pkg;
        {
            std::lock_guard<std::mutex> lock(m_appsMutex);
            for (const auto& a : m_installedApps) {
                if (a.packageName == pkg) {
                    appLabel = a.label;
                    break;
                }
            }
        }
        m_activeGamePkg = pkg;
        m_activeGameLabel = appLabel;
        if (m_input) {
            m_input->SetActiveForegroundPackage(pkg);
            m_input->SelectProfileForPackage(pkg);
        }
        UpdateDiscordPresence("Playing " + appLabel);
        UpdateDetectedCategory();
        SyncHudOverlay();
        std::string serial = m_session ? m_session->GetActiveSerial() : "";
        if (serial.empty() && m_adb) {
            auto devs = m_adb->ListDevices();
            if (!devs.empty()) serial = devs[0].serial;
        }
        // Launch into fullscreen only if configured in Game settings; otherwise keep Games + tight mirror layout
        bool launchFs = m_settings["fullscreenAllApps"].asBool(false);
        if (!launchFs && m_settings["fullscreenGames"].isObject()) {
            launchFs = m_settings["fullscreenGames"][pkg].asBool(false);
        }
        if (launchFs && !m_fullscreen) {
            ToggleFullscreen();
        } else {
            m_viewMode = "home";
            UpdateLayout();
            BroadcastFullState();
        }
        if (!serial.empty() && !pkg.empty() && m_adb) {
            std::thread([this, serial, pkg]() {
                m_adb->SendAndroidKeyEvent(serial, 224); // Wake screen if asleep
                m_adb->LaunchApp(serial, pkg);
            }).detach();
        }
    } else if (type == "toggle_pin_game") {
        std::string pkg = msg["packageName"].asString();
        if (!pkg.empty()) {
            {
                std::lock_guard<std::mutex> lock(m_appsMutex);
                auto it = std::find(m_pinnedGamePkgs.begin(), m_pinnedGamePkgs.end(), pkg);
                if (it != m_pinnedGamePkgs.end()) m_pinnedGamePkgs.erase(it);
                else m_pinnedGamePkgs.push_back(pkg);
            }
            SaveCustomGames();
            BroadcastApps();
        }
    } else if (type == "save_settings") {
        if (msg.contains("settings") && msg["settings"].isObject()) {
            json::Value prev = m_settings;
            auto& dst = m_settings.asObjectMut();
            for (const auto& [k, v] : msg["settings"].asObject()) {
                dst[k] = v;
            }
            SaveSettings();
            ApplySettingsToDeviceAndStream(prev);
            BroadcastFullState();
            SendToast("Settings saved");
        }
    } else if (type == "reset_display_size") {
        m_settings["customWidth"] = 0;
        m_settings["customHeight"] = 0;
        m_settings["pixelDensity"] = 0;
        SaveSettings();
        std::string serial = m_session ? m_session->GetActiveSerial() : "";
        if (!serial.empty() && m_adb) {
            std::thread([this, serial]() {
                m_adb->SetCustomDisplaySize(serial, 0, 0);
                m_adb->SetCustomDensity(serial, 0);
                if (m_session && m_session->IsConnected()) {
                    m_session->RequestReconnect();
                }
            }).detach();
        }
        BroadcastFullState();
        SendToast("Display size & density reset to device default");
    } else if (type == "clear_app_cache") {
        std::string serial = m_session ? m_session->GetActiveSerial() : "";
        std::thread([this, serial]() {
            int freedMB = m_adb ? m_adb->ClearAppCaches(serial) : 0;
            json::Object ev;
            ev["type"] = "toast";
            ev["text"] = freedMB > 0 ? ("Cleared app cache (" + std::to_string(freedMB) + " MB freed)") : "App caches trimmed";
            auto* heapStr = new std::string(json::stringify(json::Value(std::move(ev))));
            PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(heapStr), 0);
        }).detach();
    } else if (type == "free_up_space") {
        if (m_renderer) m_renderer->TrimGpuMemory();
        std::string serial = m_session ? m_session->GetActiveSerial() : "";
        std::thread([this, serial]() {
            int m1 = m_adb ? m_adb->TrimMemory(serial) : 0;
            int m2 = m_adb ? m_adb->ClearAppCaches(serial) : 0;
            json::Object ev;
            ev["type"] = "toast";
            ev["text"] = "Disk & memory cleanup complete (" + std::to_string(m1 + m2) + " MB freed)";
            auto* heapStr = new std::string(json::stringify(json::Value(std::move(ev))));
            PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(heapStr), 0);
        }).detach();
    } else if (type == "detect_encoders") {
        std::string serial = m_session ? m_session->GetActiveSerial() : "";
        if (serial.empty()) {
            SendToast("Connect an Android device to detect encoders");
        } else if (m_adb) {
            std::thread([this, serial]() {
                auto list = m_adb->ListVideoEncoders(serial);
                json::Object ev;
                ev["type"] = "encoders_detected";
                json::Array arr;
                for (const auto& e : list) arr.push_back(e);
                ev["encoders"] = std::move(arr);
                auto* heapStr = new std::string(json::stringify(json::Value(std::move(ev))));
                PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(heapStr), 0);
            }).detach();
        }
    } else if (type == "browse_media_folder") {
        BROWSEINFOW bi{};
        bi.hwndOwner = m_hwnd;
        bi.lpszTitle = L"Select Media Folder for Screenshots & Recordings";
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
        if (pidl) {
            wchar_t pathBuf[MAX_PATH]{};
            if (SHGetPathFromIDListW(pidl, pathBuf)) {
                std::string folderUtf8 = WideToUtf8(pathBuf);
                m_settings["mediaFolder"] = folderUtf8;
                SaveSettings();
                json::Object ev;
                ev["type"] = "media_folder_picked";
                ev["path"] = folderUtf8;
                if (m_webview && m_webview->IsReady()) m_webview->PostJson(json::Value(std::move(ev)));
                BroadcastFullState();
            }
            CoTaskMemFree(pidl);
        }
    } else if (type == "send_file_to_device") {
        wchar_t fileBuf[MAX_PATH]{};
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = m_hwnd;
        ofn.lpstrFilter = L"All Files (*.*)\0*.*\0";
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrTitle = L"Send File to /sdcard/Download";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (GetOpenFileNameW(&ofn)) {
            std::wstring localPath = fileBuf;
            std::string serial = m_session ? m_session->GetActiveSerial() : "";
            if (serial.empty()) {
                SendToast("Connect an Android device first");
            } else if (m_adb) {
                SendToast("Sending file to device...");
                std::thread([this, serial, localPath]() {
                    std::string remotePath;
                    bool ok = m_adb->SendFileToDevice(serial, localPath, remotePath);
                    json::Object ev;
                    ev["type"] = "toast";
                    ev["text"] = ok ? ("Sent to " + remotePath) : "Failed to send file to device";
                    auto* heapStr = new std::string(json::stringify(json::Value(std::move(ev))));
                    PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(heapStr), 0);
                }).detach();
            }
        }
    } else if (type == "create_backup") {
        wchar_t fileBuf[MAX_PATH] = L"MSIAppMirror_Backup.json";
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = m_hwnd;
        ofn.lpstrFilter = L"MSI App Mirror Backup (*.json)\0*.json\0";
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrDefExt = L"json";
        ofn.lpstrTitle = L"Create Backup";
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
        if (GetSaveFileNameW(&ofn)) {
            json::Object bundle;
            bundle["settings"] = m_settings;
            if (m_input) {
                bundle["macros"] = m_input->ExportMacrosJson();
                bundle["profiles"] = m_input->ExportProfilesJson();
                bundle["activeProfile"] = m_input->GetScheme();
            }
            json::Array gamesArr;
            {
                std::lock_guard<std::mutex> lock(m_appsMutex);
                for (const auto& g : m_pinnedGamePkgs) gamesArr.push_back(g);
            }
            bundle["customGames"] = std::move(gamesArr);
            std::ofstream ofs(fileBuf, std::ios::trunc);
            if (ofs.is_open()) {
                ofs << json::stringify(json::Value(std::move(bundle)));
                SendToast("Backup saved: " + WideToUtf8(fileBuf));
            } else {
                SendToast("Failed to write backup file");
            }
        }
    } else if (type == "restore_backup") {
        wchar_t fileBuf[MAX_PATH]{};
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = m_hwnd;
        ofn.lpstrFilter = L"MSI App Mirror Backup (*.json)\0*.json\0";
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrTitle = L"Restore Backup";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
        if (GetOpenFileNameW(&ofn)) {
            std::ifstream ifs(fileBuf);
            std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
            auto parsed = json::parse(content);
            if (parsed.isObject()) {
                json::Value prev = m_settings;
                if (parsed["settings"].isObject()) {
                    m_settings = DefaultSettingsJson();
                    for (const auto& [k, v] : parsed["settings"].asObject()) {
                        m_settings[k] = v;
                    }
                    SaveSettings();
                    m_onScreenControls = m_settings["onScreenControls"].asBool(false);
                    m_controlsOpacity = std::clamp(m_settings["controlsOpacity"].asInt(65), 5, 100);
                    ApplySettingsToDeviceAndStream(prev);
                }
                if (m_input) {
                    if (parsed["profiles"].isArray()) {
                        m_input->ReplaceProfilesFromJson(parsed["profiles"], parsed["activeProfile"].asString("Standard"));
                    }
                    if (parsed["macros"].isArray()) {
                        m_input->ClearAllMacros();
                        for (const auto& mc : parsed["macros"].asArray()) {
                            m_input->ImportMacroJson(mc);
                        }
                    }
                }
                if (parsed["customGames"].isArray()) {
                    std::lock_guard<std::mutex> lock(m_appsMutex);
                    m_pinnedGamePkgs.clear();
                    for (const auto& g : parsed["customGames"].asArray()) {
                        if (g.isString()) m_pinnedGamePkgs.push_back(g.asString());
                    }
                    SaveCustomGames();
                }
                BroadcastApps();
                BroadcastFullState();
                SendToast("Backup restored");
            } else {
                SendToast("Invalid backup file");
            }
        }
    } else if (type == "scan_devices") {
        std::thread([this]() {
            auto devs = m_adb ? m_adb->ListDevices() : std::vector<AdbDeviceInfo>{};
            json::Object ev;
            ev["type"] = "toast";
            if (devs.empty()) ev["text"] = "No USB ADB devices found";
            else ev["text"] = "Found " + std::to_string(devs.size()) + " device(s): " + devs[0].model;
            auto* heapStr = new std::string(json::stringify(json::Value(std::move(ev))));
            PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(heapStr), 0);
        }).detach();
    } else if (type == "restart_adb") {
        SendToast("Restarting ADB server...");
        std::thread([this]() {
            bool ok = m_adb ? m_adb->RestartAdbServer() : false;
            json::Object ev;
            ev["type"] = "toast";
            ev["text"] = ok ? "ADB server restarted" : "Failed to restart ADB server";
            auto* heapStr = new std::string(json::stringify(json::Value(std::move(ev))));
            PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(heapStr), 0);
        }).detach();
    } else if (type == "refresh_audio_devices") {
        RefreshAudioDevices();
        BroadcastFullState();
    } else if (type == "check_updates") {
        SendToast("Checking scrcpy & Android ADB versions...");
        m_bgWorkers.fetch_add(1);
        std::thread([this]() {
            std::string adbVer = m_adb ? m_adb->GetAdbClientVersion() : "Not found";
            std::string scrcpyLatest = "Check offline/unavailable";
            HINTERNET hSess = WinHttpOpen(L"MSIAppMirror/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
            if (hSess) {
                HINTERNET hConn = WinHttpConnect(hSess, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
                if (hConn) {
                    HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", L"/repos/Genymobile/scrcpy/releases/latest",
                                                        nullptr, nullptr, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
                    if (hReq) {
                        if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) &&
                            WinHttpReceiveResponse(hReq, nullptr)) {
                            std::string body;
                            DWORD avail = 0;
                            while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                                std::string chunk(avail, '\0');
                                DWORD read = 0;
                                if (WinHttpReadData(hReq, chunk.data(), avail, &read) && read > 0) {
                                    chunk.resize(read);
                                    body += chunk;
                                } else break;
                            }
                            auto parsed = json::parse(body);
                            std::string tag = parsed["tag_name"].asString();
                            if (!tag.empty()) scrcpyLatest = tag;
                        }
                        WinHttpCloseHandle(hReq);
                    }
                    WinHttpCloseHandle(hConn);
                }
                WinHttpCloseHandle(hSess);
            }
            if (m_alive.load()) {
                json::Object ev;
                ev["type"] = "toast";
                ev["text"] = "scrcpy latest: " + scrcpyLatest + " | " + adbVer;
                auto* heapStr = new std::string(json::stringify(json::Value(std::move(ev))));
                PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(heapStr), 0);
            }
            m_bgWorkers.fetch_sub(1);
        }).detach();
    } else if (type == "restore_default_shortcuts") {
        m_settings["shortcuts"] = DefaultSettingsJson()["shortcuts"];
        SaveSettings();
        BroadcastFullState();
        SendToast("Shortcuts restored to default");
    }
}

static UINT ParseKeyToken(const std::string& tok) {
    std::string up;
    for (unsigned char c : tok) up.push_back(static_cast<char>(std::toupper(c)));
    if (up.size() == 1 && ((up[0] >= 'A' && up[0] <= 'Z') || (up[0] >= '0' && up[0] <= '9'))) {
        return static_cast<UINT>(up[0]);
    }
    if (up.size() >= 2 && up[0] == 'F') {
        int fn = std::atoi(up.c_str() + 1);
        if (fn >= 1 && fn <= 12) return static_cast<UINT>(VK_F1 + fn - 1);
    }
    if (up == "PGUP" || up == "PAGEUP") return VK_PRIOR;
    if (up == "PGDN" || up == "PAGEDOWN") return VK_NEXT;
    if (up == "UP") return VK_UP;
    if (up == "DOWN") return VK_DOWN;
    if (up == "LEFT") return VK_LEFT;
    if (up == "RIGHT") return VK_RIGHT;
    if (up == "HOME") return VK_HOME;
    if (up == "END") return VK_END;
    if (up == "SPACE") return VK_SPACE;
    if (up == "ESC" || up == "ESCAPE") return VK_ESCAPE;
    return 0;
}

static bool MatchShortcut(const std::string& bindStr, UINT vk, bool ctrl, bool shift, bool alt) {
    if (bindStr.empty()) return false;
    bool needCtrl = false, needShift = false, needAlt = false;
    UINT targetVk = 0;
    std::string cur;
    auto flush = [&]() {
        size_t a = cur.find_first_not_of(" \t");
        if (a == std::string::npos) { cur.clear(); return; }
        size_t b = cur.find_last_not_of(" \t");
        std::string tok = cur.substr(a, b - a + 1);
        cur.clear();
        std::string up;
        for (unsigned char c : tok) up.push_back(static_cast<char>(std::toupper(c)));
        if (up == "CTRL" || up == "CONTROL") needCtrl = true;
        else if (up == "SHIFT") needShift = true;
        else if (up == "ALT") needAlt = true;
        else targetVk = ParseKeyToken(tok);
    };
    for (char c : bindStr) {
        if (c == '+') flush();
        else cur.push_back(c);
    }
    flush();
    return targetVk != 0 && vk == targetVk && ctrl == needCtrl && shift == needShift && alt == needAlt;
}

bool AppWindow::HandleConfiguredShortcut(UINT vk, bool ctrl, bool shift, bool alt) {
    const auto& sc = m_settings["shortcuts"];
    if (!sc.isObject()) return false;

    if (MatchShortcut(sc["toggleFullscreen"].asString("F11"), vk, ctrl, shift, alt)) {
        ToggleFullscreen();
        return true;
    }
    if (MatchShortcut(sc["bossKey"].asString(), vk, ctrl, shift, alt)) {
        ShowWindow(m_hwnd, IsIconic(m_hwnd) ? SW_RESTORE : SW_MINIMIZE);
        return true;
    }
    if (MatchShortcut(sc["openSettings"].asString(), vk, ctrl, shift, alt)) {
        if (m_webview && m_webview->IsReady()) {
            json::Object ev;
            ev["type"] = "open_settings";
            m_webview->PostJson(json::Value(std::move(ev)));
        }
        return true;
    }
    if (MatchShortcut(sc["volumeUp"].asString(), vk, ctrl, shift, alt)) {
        m_muted = false;
        m_volume = std::clamp(m_volume + 10, 0, 100);
        if (m_session) m_session->SetAudioOutputVolume(m_volume, m_muted);
        std::string ser = m_session ? m_session->GetActiveSerial() : "";
        if (!ser.empty() && m_adb) {
            int vol = m_volume;
            std::thread([this, ser, vol]() { m_adb->SetDeviceVolume(ser, vol, false); }).detach();
        }
        BroadcastFullState();
        return true;
    }
    if (MatchShortcut(sc["volumeDown"].asString(), vk, ctrl, shift, alt)) {
        m_volume = std::clamp(m_volume - 10, 0, 100);
        m_muted = (m_volume == 0);
        if (m_session) m_session->SetAudioOutputVolume(m_volume, m_muted);
        std::string ser = m_session ? m_session->GetActiveSerial() : "";
        if (!ser.empty() && m_adb) {
            int vol = m_volume;
            bool mu = m_muted;
            std::thread([this, ser, vol, mu]() { m_adb->SetDeviceVolume(ser, vol, mu); }).detach();
        }
        BroadcastFullState();
        return true;
    }
    if (MatchShortcut(sc["muteUnmute"].asString(), vk, ctrl, shift, alt)) {
        m_muted = !m_muted;
        if (!m_muted && m_volume == 0) m_volume = 50;
        if (m_session) m_session->SetAudioOutputVolume(m_volume, m_muted);
        std::string ser = m_session ? m_session->GetActiveSerial() : "";
        if (!ser.empty() && m_adb) {
            int vol = m_volume;
            bool mu = m_muted;
            std::thread([this, ser, vol, mu]() { m_adb->SetDeviceVolume(ser, vol, mu); }).detach();
        }
        BroadcastFullState();
        return true;
    }
    if (MatchShortcut(sc["takeScreenshot"].asString(), vk, ctrl, shift, alt)) {
        TakeScreenshot();
        return true;
    }
    if (MatchShortcut(sc["toggleRecording"].asString(), vk, ctrl, shift, alt)) {
        ToggleScreenRecording();
        return true;
    }
    if (MatchShortcut(sc["toggleAirplane"].asString(), vk, ctrl, shift, alt)) {
        m_airplaneMode = !m_airplaneMode;
        std::string ser = m_session ? m_session->GetActiveSerial() : "";
        bool target = m_airplaneMode;
        if (!ser.empty() && m_adb) {
            std::thread([this, ser, target]() { m_adb->SetAirplaneMode(ser, target); }).detach();
        }
        BroadcastFullState();
        return true;
    }
    if (MatchShortcut(sc["home"].asString(), vk, ctrl, shift, alt)) {
        if (m_fullscreen) ToggleFullscreen();
        m_viewMode = "home";
        UpdateLayout();
        BroadcastFullState();
        if (m_input) m_input->TriggerAndroidHome();
        return true;
    }
    if (MatchShortcut(sc["back"].asString(), vk, ctrl, shift, alt)) {
        if (m_input) m_input->TriggerAndroidBack();
        return true;
    }
    return false;
}

LRESULT CALLBACK AppWindow::MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<AppWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<AppWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return self ? self->HandleMainMessage(msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK AppWindow::ViewportWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<AppWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_viewportHwnd = hwnd;
    } else {
        self = reinterpret_cast<AppWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return self ? self->HandleViewportMessage(hwnd, msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK AppWindow::OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_ERASEBKGND) {
        return 1;
    }
    if (msg == WM_CLOSE) {
        return 0; // Lifecycle owned by main window
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK AppWindow::HudWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<AppWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<AppWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return self ? self->HandleHudMessage(hwnd, msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT AppWindow::HandleHudMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_CLOSE) {
        return 0;
    }
    if (msg == WM_NCHITTEST) {
        return m_controlsEditorOpen ? HTCLIENT : HTTRANSPARENT;
    }
    if (!m_controlsEditorOpen) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    auto hitTopTarget = [&](int mx, int my, bool useHoverRect = false) -> const EditorHitTarget* {
        POINT pt{mx, my};
        for (auto it = m_editorHitTargets.rbegin(); it != m_editorHitTargets.rend(); ++it) {
            const RECT& r = useHoverRect ? it->hoverRc : it->rc;
            if (PtInRect(&r, pt)) {
                return &(*it);
            }
        }
        return nullptr;
    };

    auto mapCanvasToNorm = [&](int mx, int my, float& outNx, float& outNy) {
        double sw = std::max(1.0, m_editorSubW);
        double sh = std::max(1.0, m_editorSubH);
        outNx = std::clamp(static_cast<float>((static_cast<double>(mx) - m_editorSubX) / sw), 0.005f, 0.995f);
        outNy = std::clamp(static_cast<float>((static_cast<double>(my) - m_editorSubY) / sh), 0.005f, 0.995f);
    };

    switch (msg) {
        case WM_SETCURSOR: {
            if (LOWORD(lParam) == HTCLIENT) {
                POINT pt{};
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                if (m_scriptEditingOpen) {
                    SetCursor(LoadCursorW(nullptr, IDC_CROSS));
                    return TRUE;
                }
                const EditorHitTarget* ht = hitTopTarget(pt.x, pt.y, false);
                LPCWSTR curId = IDC_ARROW;
                if (ht) {
                    if (ht->kind == "az_handle") {
                        if (ht->id == "nw" || ht->id == "se") curId = IDC_SIZENWSE;
                        else if (ht->id == "ne" || ht->id == "sw") curId = IDC_SIZENESW;
                        else if (ht->id == "e" || ht->id == "w") curId = IDC_SIZEWE;
                        else curId = IDC_SIZENS;
                    } else if (ht->kind.rfind("drag_", 0) == 0 || ht->kind == "az_move") {
                        curId = IDC_SIZEALL;
                    } else {
                        curId = IDC_HAND;
                    }
                } else if (m_settings["cursorStyle"].asString("msi") == "msi" && m_msiRedCursor) {
                    SetCursor(m_msiRedCursor);
                    return TRUE;
                }
                SetCursor(LoadCursorW(nullptr, curId));
                return TRUE;
            }
            break;
        }
        case WM_MOUSELEAVE: {
            m_hudTrackingLeave = false;
            if (!m_editorHoverNodeKey.empty() || !m_editorHoverBtnKey.empty()) {
                m_editorHoverNodeKey.clear();
                m_editorHoverBtnKey.clear();
                SyncHudOverlay();
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            int mx = GET_X_LPARAM(lParam);
            int my = GET_Y_LPARAM(lParam);
            if (!m_hudTrackingLeave) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                if (TrackMouseEvent(&tme)) m_hudTrackingLeave = true;
            }

            if (!m_editorDragKind.empty()) {
                if (!m_editorDragMoved &&
                    std::hypot(mx - m_editorDragStartPt.x, my - m_editorDragStartPt.y) > 3.0) {
                    m_editorDragMoved = true;
                }
                if (!m_editorDragMoved) return 0;

                if (!m_editorDraftJson.isObject() && m_input) {
                    m_editorDraftJson = m_input->ExportBindingsJson();
                }

                float nx = 0.5f, ny = 0.5f;
                mapCanvasToNorm(mx, my, nx, ny);

                json::Object ev;
                ev["type"] = "ce_canvas_action";
                ev["action"] = "move";
                ev["target"] = m_editorDragKind;
                ev["id"] = m_editorDragId;

                if (m_editorDragKind == "drag_dpad") {
                    m_editorDraftJson["dpadX"] = static_cast<double>(nx);
                    m_editorDraftJson["dpadY"] = static_cast<double>(ny);
                    ev["x"] = static_cast<double>(nx);
                    ev["y"] = static_cast<double>(ny);
                } else if (m_editorDragKind == "drag_aim") {
                    m_editorDraftJson["aim"]["x"] = static_cast<double>(nx);
                    m_editorDraftJson["aim"]["y"] = static_cast<double>(ny);
                    ev["x"] = static_cast<double>(nx);
                    ev["y"] = static_cast<double>(ny);
                } else if (m_editorDragKind == "drag_fire") {
                    m_editorDraftJson["aim"]["fireX"] = static_cast<double>(nx);
                    m_editorDraftJson["aim"]["fireY"] = static_cast<double>(ny);
                    ev["x"] = static_cast<double>(nx);
                    ev["y"] = static_cast<double>(ny);
                } else if (m_editorDragKind == "drag_freelook") {
                    m_editorDraftJson["aim"]["freeLookX"] = static_cast<double>(nx);
                    m_editorDraftJson["aim"]["freeLookY"] = static_cast<double>(ny);
                    ev["x"] = static_cast<double>(nx);
                    ev["y"] = static_cast<double>(ny);
                } else if (m_editorDragKind == "drag_tap") {
                    if (m_editorDraftJson.contains("taps") && m_editorDraftJson["taps"].isArray()) {
                        for (auto& t : m_editorDraftJson["taps"].asArrayMut()) {
                            if (t["id"].asString() == m_editorDragId) {
                                t["x"] = static_cast<double>(nx);
                                t["y"] = static_cast<double>(ny);
                                break;
                            }
                        }
                    }
                    ev["x"] = static_cast<double>(nx);
                    ev["y"] = static_cast<double>(ny);
                } else if (m_editorDragKind == "az_move" || m_editorDragKind == "az_handle") {
                    float dx = static_cast<float>((mx - m_editorDragStartPt.x) / std::max(1.0, m_editorSubW));
                    float dy = static_cast<float>((my - m_editorDragStartPt.y) / std::max(1.0, m_editorSubH));
                    float azX = m_editorDragOrigX, azY = m_editorDragOrigY;
                    float azW = m_editorDragOrigW, azH = m_editorDragOrigH;
                    if (m_editorDragKind == "az_move") {
                        azX = std::clamp(m_editorDragOrigX + dx, 0.0f, 1.0f - azW);
                        azY = std::clamp(m_editorDragOrigY + dy, 0.0f, 1.0f - azH);
                    } else {
                        if (m_editorDragId.find('w') != std::string::npos) {
                            float rx = std::clamp(m_editorDragOrigX + dx, 0.0f, m_editorDragOrigX + m_editorDragOrigW - 0.08f);
                            azW = m_editorDragOrigW + (m_editorDragOrigX - rx);
                            azX = rx;
                        }
                        if (m_editorDragId.find('e') != std::string::npos) {
                            azW = std::clamp(m_editorDragOrigW + dx, 0.08f, 1.0f - azX);
                        }
                        if (m_editorDragId.find('n') != std::string::npos) {
                            float ry = std::clamp(m_editorDragOrigY + dy, 0.0f, m_editorDragOrigY + m_editorDragOrigH - 0.08f);
                            azH = m_editorDragOrigH + (m_editorDragOrigY - ry);
                            azY = ry;
                        }
                        if (m_editorDragId.find('s') != std::string::npos) {
                            azH = std::clamp(m_editorDragOrigH + dy, 0.08f, 1.0f - azY);
                        }
                    }
                    m_editorDraftJson["aimZoneX"] = static_cast<double>(azX);
                    m_editorDraftJson["aimZoneY"] = static_cast<double>(azY);
                    m_editorDraftJson["aimZoneW"] = static_cast<double>(azW);
                    m_editorDraftJson["aimZoneH"] = static_cast<double>(azH);
                    ev["azX"] = static_cast<double>(azX);
                    ev["azY"] = static_cast<double>(azY);
                    ev["azW"] = static_cast<double>(azW);
                    ev["azH"] = static_cast<double>(azH);
                }

                SyncHudOverlay();
                if (m_webview && m_webview->IsReady()) {
                    m_webview->PostJson(json::Value(std::move(ev)));
                }
                return 0;
            }

            const EditorHitTarget* exact = hitTopTarget(mx, my, false);
            const EditorHitTarget* hovTarget = exact ? exact : hitTopTarget(mx, my, true);
            std::string nextNodeKey = hovTarget ? hovTarget->ownerNodeKey : "";
            std::string nextBtnKey;
            if (exact && exact->kind.rfind("drag_", 0) != 0 && exact->kind.rfind("az_", 0) != 0) {
                nextBtnKey = exact->kind + (exact->id.empty() ? ":" : (":" + exact->id));
                if (exact->kind.rfind("aim_step_", 0) == 0) nextBtnKey = exact->kind;
            }
            if (nextNodeKey != m_editorHoverNodeKey || nextBtnKey != m_editorHoverBtnKey) {
                m_editorHoverNodeKey = std::move(nextNodeKey);
                m_editorHoverBtnKey = std::move(nextBtnKey);
                SyncHudOverlay();
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            int mx = GET_X_LPARAM(lParam);
            int my = GET_Y_LPARAM(lParam);
            if (m_scriptEditingOpen) {
                return 0;
            }
            const EditorHitTarget* ht = hitTopTarget(mx, my, false);
            if (!ht) {
                if (!m_editorSelectedId.empty()) {
                    m_editorSelectedId.clear();
                    SyncHudOverlay();
                }
                return 0;
            }

            if (ht->kind.rfind("delete_", 0) == 0) {
                json::Object ev;
                ev["type"] = "ce_canvas_action";
                ev["action"] = "delete";
                ev["target"] = ht->kind;
                ev["id"] = ht->id;
                if (m_webview && m_webview->IsReady()) m_webview->PostJson(json::Value(std::move(ev)));
                return 0;
            }
            if (ht->kind == "aim_gear") {
                json::Object ev;
                ev["type"] = "ce_canvas_action";
                ev["action"] = "open_aim_drawer";
                if (m_webview && m_webview->IsReady()) {
                    m_webview->PostJson(json::Value(std::move(ev)));
                    SetForegroundWindow(m_overlayHwnd);
                    m_webview->FocusWebView();
                }
                return 0;
            }
            if (ht->kind == "script_gear") {
                json::Object ev;
                ev["type"] = "ce_canvas_action";
                ev["action"] = "open_script_drawer";
                ev["id"] = ht->id;
                if (m_webview && m_webview->IsReady()) {
                    m_webview->PostJson(json::Value(std::move(ev)));
                    SetForegroundWindow(m_overlayHwnd);
                    m_webview->FocusWebView();
                }
                return 0;
            }
            if (ht->kind.rfind("aim_step_", 0) == 0) {
                json::Object ev;
                ev["type"] = "ce_canvas_action";
                ev["action"] = "aim_step";
                ev["axis"] = (ht->kind.find("_x_") != std::string::npos) ? "x" : "y";
                ev["dir"] = (ht->kind.find("_up") != std::string::npos) ? 1 : -1;
                if (m_webview && m_webview->IsReady()) m_webview->PostJson(json::Value(std::move(ev)));
                return 0;
            }

            if (ht->kind.rfind("drag_", 0) == 0 || ht->kind.rfind("az_", 0) == 0) {
                m_editorDragKind = ht->kind;
                m_editorDragId = ht->id;
                m_editorDragStartPt = {mx, my};
                m_editorDragMoved = false;
                if (ht->kind == "drag_tap") {
                    m_editorSelectedId = ht->id;
                    SyncHudOverlay();
                } else if (ht->kind == "az_move" || ht->kind == "az_handle") {
                    const json::Value& d = m_editorDraftJson.isObject() ? m_editorDraftJson : m_input->ExportBindingsJson();
                    m_editorDragOrigX = std::clamp(static_cast<float>(d["aimZoneX"].asDouble(0.50)), 0.0f, 0.92f);
                    m_editorDragOrigY = std::clamp(static_cast<float>(d["aimZoneY"].asDouble(0.00)), 0.0f, 0.92f);
                    m_editorDragOrigW = std::clamp(static_cast<float>(d["aimZoneW"].asDouble(0.50)), 0.08f, 1.0f - m_editorDragOrigX);
                    m_editorDragOrigH = std::clamp(static_cast<float>(d["aimZoneH"].asDouble(1.00)), 0.08f, 1.0f - m_editorDragOrigY);
                }
                SetCapture(hwnd);
                return 0;
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (!m_editorDragKind.empty()) {
                ReleaseCapture();
                std::string finishedKind = m_editorDragKind;
                std::string finishedId = m_editorDragId;
                bool moved = m_editorDragMoved;
                m_editorDragKind.clear();
                m_editorDragId.clear();
                m_editorDragMoved = false;

                if (!moved && (finishedKind == "drag_tap" || finishedKind == "drag_aim" || finishedKind == "drag_freelook")) {
                    json::Object ev;
                    ev["type"] = "ce_canvas_action";
                    ev["action"] = "rebind";
                    ev["target"] = finishedKind;
                    ev["id"] = finishedId;
                    if (m_webview && m_webview->IsReady()) {
                        m_webview->PostJson(json::Value(std::move(ev)));
                        SetForegroundWindow(m_overlayHwnd);
                        m_webview->FocusWebView();
                    }
                }
            }
            return 0;
        }
        case WM_MBUTTONDOWN: {
            if (m_webview && m_webview->IsReady()) {
                json::Object ev;
                ev["type"] = "ce_capture_mouse";
                ev["vk"] = VK_MBUTTON;
                ev["label"] = "Middle click";
                m_webview->PostJson(json::Value(std::move(ev)));
            }
            return 0;
        }
        case WM_XBUTTONDOWN: {
            UINT xbtn = (GET_XBUTTON_WPARAM(wParam) == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
            if (m_webview && m_webview->IsReady()) {
                json::Object ev;
                ev["type"] = "ce_capture_mouse";
                ev["vk"] = static_cast<int>(xbtn);
                ev["label"] = (xbtn == VK_XBUTTON1) ? "X button1" : "X button2";
                m_webview->PostJson(json::Value(std::move(ev)));
            }
            return TRUE;
        }
        case WM_RBUTTONDOWN: {
            int mx = GET_X_LPARAM(lParam);
            int my = GET_Y_LPARAM(lParam);
            float nx = 0.5f, ny = 0.5f;
            mapCanvasToNorm(mx, my, nx, ny);
            if (m_scriptEditingOpen) {
                if (m_webview && m_webview->IsReady()) {
                    json::Object ev;
                    ev["type"] = "editor_viewport_rclick";
                    ev["x"] = static_cast<double>(nx);
                    ev["y"] = static_cast<double>(ny);
                    m_webview->PostJson(json::Value(std::move(ev)));
                    SetForegroundWindow(m_overlayHwnd);
                    m_webview->FocusWebView();
                }
                return 0;
            }
            if (m_webview && m_webview->IsReady()) {
                json::Object ev;
                ev["type"] = "ce_capture_mouse";
                ev["vk"] = VK_RBUTTON;
                ev["label"] = "Right click";
                m_webview->PostJson(json::Value(std::move(ev)));
            }
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT AppWindow::HandleMainMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_NCCALCSIZE: {
            return 0;
        }
        case WM_NCACTIVATE: {
            return TRUE; // Suppress Windows white focus border repaint
        }
        case WM_NCPAINT: {
            return 0;
        }
        case WM_NCHITTEST: {
            if (m_fullscreen || m_fixWindowSize || IsZoomed(m_hwnd)) {
                return HTCLIENT;
            }
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            RECT rc{};
            GetWindowRect(m_hwnd, &rc);
            int border = ScaledPx(kResizeBorderLogical);

            bool left   = pt.x >= rc.left && pt.x < rc.left + border;
            bool right  = pt.x <= rc.right && pt.x > rc.right - border;
            bool top    = pt.y >= rc.top && pt.y < rc.top + border;
            bool bottom = pt.y <= rc.bottom && pt.y > rc.bottom - border;

            if (top && left) return HTTOPLEFT;
            if (top && right) return HTTOPRIGHT;
            if (bottom && left) return HTBOTTOMLEFT;
            if (bottom && right) return HTBOTTOMRIGHT;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
            if (top) return HTTOP;
            if (bottom) return HTBOTTOM;
            return HTCLIENT;
        }
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            HMONITOR mon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{sizeof(mi)};
            if (GetMonitorInfoW(mon, &mi)) {
                mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
                mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
                mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
            }
            mmi->ptMinTrackSize.x = ScaledPx(460);
            mmi->ptMinTrackSize.y = ScaledPx(172); // Topbar + overflow (...) + Back/Home/Recents
            return 0;
        }
        case WM_DPICHANGED: {
            m_dpi = HIWORD(wParam);
            auto* suggested = reinterpret_cast<RECT*>(lParam);
            SetWindowPos(m_hwnd, nullptr,
                suggested->left, suggested->top,
                suggested->right - suggested->left,
                suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
            UpdateLayout();
            return 0;
        }
        case WM_MOVE:
        case WM_SIZE:
        case WM_WINDOWPOSCHANGED: {
            UpdateLayout();
            if (msg == WM_SIZE) {
                BroadcastFullState();
            }
            break;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(m_hwnd, &ps);
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            HBRUSH bgBrush = CreateSolidBrush(RGB(0, 0, 0));
            FillRect(hdc, &rc, bgBrush);
            DeleteObject(bgBrush);

            if (!m_fullscreen && !IsZoomed(m_hwnd)) {
                HPEN borderPen = CreatePen(PS_SOLID, 1, RGB(0x30, 0x35, 0x3C));
                HGDIOBJ oldPen = SelectObject(hdc, borderPen);
                HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
                Rectangle(hdc, 0, 0, rc.right, rc.bottom);
                SelectObject(hdc, oldBrush);
                SelectObject(hdc, oldPen);
                DeleteObject(borderPen);
            }
            EndPaint(m_hwnd, &ps);
            return 0;
        }
        case WM_TIMER: {
            if (wParam == 1) {
                uint32_t vw = m_renderer ? m_renderer->GetVideoWidth() : 0;
                uint32_t vh = m_renderer ? m_renderer->GetVideoHeight() : 0;
                if (vw > 0 && vh > 0 && m_session && m_session->IsConnected()) {
                    bool isLand = (vw > vh);
                    if (isLand != m_lastVideoLandscape) {
                        m_lastVideoLandscape = isLand;
                        if (!IsZoomed(m_hwnd) && !m_fullscreen && !m_fixWindowSize && m_viewMode == "home") {
                            HMONITOR mon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
                            MONITORINFO mi{sizeof(mi)};
                            GetMonitorInfoW(mon, &mi);
                            int workW = mi.rcWork.right - mi.rcWork.left;
                            int workH = mi.rcWork.bottom - mi.rcWork.top;
                            RECT curRc{};
                            if (FAILED(DwmGetWindowAttribute(m_hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &curRc, sizeof(curRc)))) {
                                GetWindowRect(m_hwnd, &curRc);
                            }
                            int cx = (curRc.left + curRc.right) / 2;
                            int cy = (curRc.top + curRc.bottom) / 2;

                            if (isLand) {
                                m_savedPortraitRect = curRc;
                                m_hasSavedPortraitRect = true;
                                int topH = ScaledPx(kTopBarLogicalH);
                                int sideW = m_sidebarOpen ? ScaledPx(kSidebarLogicalW) : 0;
                                int gamesColW = ScaledPx(204);
                                int availH = std::min(ScaledPx(532), workH - topH - 40);
                                int dockW = static_cast<int>(std::round(static_cast<double>(availH) * vw / std::max<uint32_t>(1, vh)));
                                int maxDockW = std::max(240, workW - 32 - gamesColW - sideW - 2);
                                if (dockW > maxDockW) {
                                    dockW = maxDockW;
                                    availH = std::max(200, static_cast<int>(std::round(static_cast<double>(dockW) * vh / std::max<uint32_t>(1, vw))));
                                }
                                int newW = gamesColW + dockW + sideW + 2;
                                int newH = topH + availH + 1;
                                int nx = std::clamp(cx - newW / 2, static_cast<int>(mi.rcWork.left), static_cast<int>(mi.rcWork.right - newW));
                                int ny = std::clamp(cy - newH / 2, static_cast<int>(mi.rcWork.top), static_cast<int>(mi.rcWork.bottom - newH));
                                SetWindowPos(m_hwnd, nullptr, nx, ny, newW, newH, SWP_NOZORDER | SWP_NOACTIVATE);
                            } else {
                                int newW = m_hasSavedPortraitRect ? (m_savedPortraitRect.right - m_savedPortraitRect.left) : 1152;
                                int newH = m_hasSavedPortraitRect ? (m_savedPortraitRect.bottom - m_savedPortraitRect.top) : 682;
                                int nx = std::clamp(cx - newW / 2, static_cast<int>(mi.rcWork.left), static_cast<int>(mi.rcWork.right - newW));
                                int ny = std::clamp(cy - newH / 2, static_cast<int>(mi.rcWork.top), static_cast<int>(mi.rcWork.bottom - newH));
                                SetWindowPos(m_hwnd, nullptr, nx, ny, newW, newH, SWP_NOZORDER | SWP_NOACTIVATE);
                            }
                        }
                        UpdateLayout();
                        BroadcastFullState();
                    }
                }
                if (m_webview && m_webview->IsReady()) {
                    json::Object fpsEv;
                    fpsEv["type"] = "fps_tick";
                    double vfps = m_renderer ? m_renderer->GetVideoFps() : 0.0;
                    double rfps = m_renderer ? m_renderer->GetCurrentFps() : 0.0;
                    fpsEv["fps"] = static_cast<int>(std::round(vfps > 0.5 ? vfps : rfps));
                    fpsEv["streamFps"] = static_cast<int>(std::round(vfps));
                    fpsEv["macroStepCount"] = m_input ? static_cast<int>(m_input->GetRecordedStepCount()) : 0;
                    m_webview->PostJson(json::Value(std::move(fpsEv)));
                }
            } else if (wParam == 2) {
                // Poll third-party package list & foreground package every 4s
                if (m_session && m_session->IsConnected() && m_adb) {
                    std::string ser = m_session->GetActiveSerial();
                    if (!ser.empty()) {
                        if (!m_appsLoading && !m_pkgPollInFlight) {
                            m_pkgPollInFlight = true;
                            std::thread([this, ser]() {
                                std::string sig = m_adb->QueryPackageSignature(ser);
                                json::Object ev;
                                ev["type"] = "pkg_sig_poll";
                                ev["serial"] = ser;
                                ev["sig"] = sig;
                                auto* heapStr = new std::string(json::stringify(json::Value(std::move(ev))));
                                PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(heapStr), 0);
                            }).detach();
                        }
                        if (!m_fgPollInFlight) {
                            m_fgPollInFlight = true;
                            std::thread([this, ser]() {
                                std::string pkg = m_adb->GetForegroundPackage(ser);
                                json::Object ev;
                                ev["type"] = "fg_pkg_poll";
                                ev["pkg"] = pkg;
                                auto* heapStr = new std::string(json::stringify(json::Value(std::move(ev))));
                                PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(heapStr), 0);
                            }).detach();
                        }
                    }
                }
            } else if (wParam == 3) {
                // Poll battery level and temperature every 10s when enabled
                if (m_settings["monitorBattery"].asBool(false) && !m_batteryPollInFlight &&
                    m_session && m_session->IsConnected() && m_adb) {
                    std::string ser = m_session->GetActiveSerial();
                    if (!ser.empty()) {
                        m_batteryPollInFlight = true;
                        std::thread([this, ser]() {
                            BatteryTelemetry bt = m_adb->GetBatteryTelemetry(ser);
                            json::Object ev;
                            ev["type"] = "battery_sync";
                            ev["valid"] = bt.valid;
                            ev["level"] = bt.level;
                            ev["tempC"] = bt.tempC;
                            auto* heapStr = new std::string(json::stringify(json::Value(std::move(ev))));
                            PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(heapStr), 0);
                        }).detach();
                    }
                }
            }
            return 0;
        }
        case WM_INPUT: {
            UINT dwSize = 0;
            GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, nullptr, &dwSize, sizeof(RAWINPUTHEADER));
            if (dwSize > 0 && dwSize <= 256) {
                BYTE rawBuf[256];
                if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, rawBuf, &dwSize, sizeof(RAWINPUTHEADER)) == dwSize) {
                    auto* raw = reinterpret_cast<RAWINPUT*>(rawBuf);
                    if (raw->header.dwType == RIM_TYPEMOUSE && m_input &&
                        (raw->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0 &&
                        (raw->data.mouse.lLastX != 0 || raw->data.mouse.lLastY != 0)) {
                        m_input->OnRawMouseDelta(m_viewportHwnd, raw->data.mouse.lLastX, raw->data.mouse.lLastY);
                    }
                }
            }
            return 0;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            bool isRepeat = (lParam & (1LL << 30)) != 0;
            bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            bool alt   = (GetKeyState(VK_MENU) & 0x8000) != 0;
            if (!isRepeat && HandleConfiguredShortcut(static_cast<UINT>(wParam), ctrl, shift, alt)) {
                return 0;
            }
            if (wParam == VK_ESCAPE && !isRepeat) {
                if (m_input && m_input->IsMouseAimLocked() && m_settings["escUnlockCursor"].asBool(true)) {
                    m_input->SetMouseAimLock(m_viewportHwnd, false);
                    return 0;
                }
                if (m_fullscreen && m_settings["escExitFullscreen"].asBool(true)) {
                    ToggleFullscreen();
                    return 0;
                }
            }
            if (m_input && m_input->OnKeyDown(m_viewportHwnd, static_cast<UINT>(wParam), isRepeat)) {
                return 0;
            }
            break;
        }
        case WM_KEYUP:
        case WM_SYSKEYUP: {
            if (m_input && m_input->OnKeyUp(m_viewportHwnd, static_cast<UINT>(wParam))) {
                return 0;
            }
            break;
        }
        case WM_SETCURSOR: {
            if (m_input && m_input->IsMouseAimLocked()) {
                SetCursor(nullptr);
                return TRUE;
            }
            break;
        }
        case WM_KILLFOCUS: {
            HWND newFocus = reinterpret_cast<HWND>(wParam);
            if (newFocus != m_hwnd && newFocus != m_viewportHwnd && newFocus != m_hudHwnd) {
                if (m_input && m_input->IsMouseAimLocked()) {
                    m_input->SetMouseAimLock(m_viewportHwnd, false);
                }
            }
            break;
        }
        case WM_DROPFILES: {
            HDROP hDrop = reinterpret_cast<HDROP>(wParam);
            wchar_t filePath[MAX_PATH]{};
            if (DragQueryFileW(hDrop, 0, filePath, MAX_PATH) > 0) {
                std::wstring ext = fs::path(filePath).extension().wstring();
                std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
                if (ext == L".apk") {
                    InstallApkFileAsync(filePath);
                } else {
                    std::wstring localPath = filePath;
                    std::string serial = m_session ? m_session->GetActiveSerial() : "";
                    if (!serial.empty() && m_adb) {
                        SendToast("Sending file to /sdcard/Download...");
                        std::thread([this, serial, localPath]() {
                            std::string remotePath;
                            bool ok = m_adb->SendFileToDevice(serial, localPath, remotePath);
                            json::Object ev;
                            ev["type"] = "toast";
                            ev["text"] = ok ? ("Sent to " + remotePath) : "Failed to send file to device";
                            auto* heapStr = new std::string(json::stringify(json::Value(std::move(ev))));
                            PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(heapStr), 0);
                        }).detach();
                    }
                }
            }
            DragFinish(hDrop);
            return 0;
        }
        case WM_APP_POST_JSON: {
            auto* jsonStr = reinterpret_cast<std::string*>(wParam);
            if (jsonStr) {
                json::Value parsed = json::parse(*jsonStr);
                std::string ptype = parsed["type"].asString();
                if (ptype == "recording_saved") {
                    bool ok = parsed["ok"].asBool();
                    SendToast(ok ? ("Recording saved: " + parsed["file"].asString()) : "Screen recording stopped");
                    BroadcastFullState();
                } else if (ptype == "trigger_apps_refresh") {
                    std::string ser = parsed["serial"].asString();
                    if (!ser.empty()) FetchAppsAsync(ser, true);
                } else if (ptype == "pkg_sig_poll") {
                    m_pkgPollInFlight = false;
                    std::string ser = parsed["serial"].asString();
                    std::string sig = parsed["sig"].asString();
                    if (!sig.empty()) {
                        if (!m_lastPkgSignature.empty() && sig != m_lastPkgSignature) {
                            FetchAppsAsync(ser, true);
                        }
                        m_lastPkgSignature = sig;
                    }
                } else if (ptype == "fg_pkg_poll") {
                    m_fgPollInFlight = false;
                    std::string pkg = parsed["pkg"].asString();
                    if (!pkg.empty() && pkg != m_activeGamePkg) {
                        m_activeGamePkg = pkg;
                        std::string appLabel = pkg;
                        {
                            std::lock_guard<std::mutex> lock(m_appsMutex);
                            for (const auto& a : m_installedApps) {
                                if (a.packageName == pkg) {
                                    appLabel = a.label;
                                    break;
                                }
                            }
                        }
                        m_activeGameLabel = appLabel;
                        if (m_input) {
                            m_input->SetActiveForegroundPackage(pkg);
                            m_input->SelectProfileForPackage(pkg);
                        }
                        UpdateDiscordPresence("Playing " + appLabel);
                        UpdateDetectedCategory();
                        SyncHudOverlay();
                        BroadcastFullState();
                    }
                } else if (ptype == "battery_sync") {
                    m_batteryPollInFlight = false;
                    if (parsed["valid"].asBool(false)) {
                        m_batteryLevel = parsed["level"].asInt(-1);
                        m_batteryTempC = parsed["tempC"].asDouble(0.0);
                        if (m_webview) m_webview->PostJson(parsed);
                    }
                } else if (ptype == "encoders_detected") {
                    m_detectedEncoders.clear();
                    if (parsed["encoders"].isArray()) {
                        for (const auto& e : parsed["encoders"].asArray()) {
                            if (e.isString()) m_detectedEncoders.push_back(e.asString());
                        }
                    }
                    if (m_webview) m_webview->PostJson(parsed);
                    SendToast(m_detectedEncoders.empty() ? "No custom encoders reported" :
                              ("Detected " + std::to_string(m_detectedEncoders.size()) + " device encoders"));
                } else if (ptype == "device_status") {
                    if (parsed["connected"].asBool(false)) {
                        UpdateLayout();
                        BroadcastFullState();
                        std::string ser = parsed["serial"].asString();
                        if (!ser.empty()) {
                            FetchAppsAsync(ser, false);
                            // Re-apply persisted device-side settings (size, density, pointer speed, etc.)
                            // once per device connection so they survive app restarts / re-plugs.
                            if (ser != m_deviceSettingsAppliedSerial) {
                                m_deviceSettingsAppliedSerial = ser;
                                ApplySettingsToDeviceAndStream(DefaultSettingsJson());
                            }
                            if (m_settings["turnOffDeviceScreen"].asBool(false) && m_session) {
                                m_session->SendSetDisplayPower(false);
                            }
                            UpdateDiscordPresence(!m_activeGameLabel.empty() ? ("Playing " + m_activeGameLabel) : "");
                            m_bgWorkers.fetch_add(1);
                            std::thread([this, ser]() {
                                if (m_alive.load() && m_adb) {
                                    std::string sig = m_adb->QueryPackageSignature(ser);
                                    if (!sig.empty() && m_alive.load()) {
                                        json::Object sev;
                                        sev["type"] = "pkg_sig_poll";
                                        sev["serial"] = ser;
                                        sev["sig"] = sig;
                                        auto* hSig = new std::string(json::stringify(json::Value(std::move(sev))));
                                        PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(hSig), 0);
                                    }
                                    int pct = m_alive.load() ? m_adb->GetDeviceVolumePercent(ser) : -1;
                                    if (pct >= 0 && m_alive.load()) {
                                        m_volume = pct;
                                        m_muted = (pct == 0);
                                        if (m_session) m_session->SetAudioOutputVolume(m_volume, m_muted);
                                        json::Object vev;
                                        vev["type"] = "volume_sync";
                                        vev["volume"] = m_volume;
                                        vev["muted"] = m_muted;
                                        auto* hStr = new std::string(json::stringify(json::Value(std::move(vev))));
                                        PostMessageW(m_hwnd, WM_APP_POST_JSON, reinterpret_cast<WPARAM>(hStr), 0);
                                    }
                                }
                                m_bgWorkers.fetch_sub(1);
                            }).detach();
                        }
                    } else {
                        m_lastPkgSignature.clear();
                        m_autoRecordStartedForSerial = false;
                        m_lastVideoLandscape = false;
                        {
                            std::lock_guard<std::mutex> lock(m_appsMutex);
                            m_installedApps.clear();
                            m_appsLoadedSerial.clear();
                            m_appsLoading = false;
                        }
                        BroadcastApps();
                        BroadcastFullState();
                    }
                    if (m_webview) m_webview->PostJson(parsed);
                } else if (m_webview) {
                    m_webview->PostJson(parsed);
                }
                delete jsonStr;
            }
            return 0;
        }
        case WM_DESTROY: {
            m_alive.store(false);
            KillTimer(m_hwnd, 1);
            KillTimer(m_hwnd, 2);
            KillTimer(m_hwnd, 3);
            if (m_input) m_input->SetMouseAimLock(m_viewportHwnd, false);
            if (m_webview) m_webview->Shutdown();
            if (m_hudHwnd) {
                DestroyWindow(m_hudHwnd);
                m_hudHwnd = nullptr;
            }
            if (m_overlayHwnd) {
                DestroyWindow(m_overlayHwnd);
                m_overlayHwnd = nullptr;
            }
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

LRESULT AppWindow::HandleViewportMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_SETCURSOR: {
            if (LOWORD(lParam) == HTCLIENT) {
                if (m_input && m_input->IsMouseAimLocked()) {
                    SetCursor(nullptr);
                    return TRUE;
                }
                if (m_settings["cursorStyle"].asString("msi") == "msi" && m_msiRedCursor) {
                    SetCursor(m_msiRedCursor);
                    return TRUE;
                }
            }
            break;
        }
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN: {
            if (m_controlsEditorOpen) {
                if (msg == WM_RBUTTONDOWN && m_renderer && m_webview && m_webview->IsReady()) {
                    float nx = 0.5f, ny = 0.5f;
                    m_renderer->MapPointToVideo(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), nx, ny);
                    json::Object ev;
                    ev["type"] = "editor_viewport_rclick";
                    ev["x"] = static_cast<double>(nx);
                    ev["y"] = static_cast<double>(ny);
                    m_webview->PostJson(json::Value(std::move(ev)));
                    SetForegroundWindow(m_overlayHwnd);
                    m_webview->FocusWebView();
                }
                return 0;
            }
            SetForegroundWindow(m_hwnd);
            SetFocus(m_hwnd);
            if (m_webview && m_webview->IsReady()) {
                json::Object ev;
                ev["type"] = "dismiss_popovers";
                m_webview->PostJson(json::Value(std::move(ev)));
            }
            if (m_input) {
                m_input->OnMouseDown(hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), msg == WM_RBUTTONDOWN);
            }
            return 0;
        }
        case WM_MBUTTONDOWN: {
            if (m_controlsEditorOpen) return 0;
            SetForegroundWindow(m_hwnd);
            SetFocus(m_hwnd);
            if (m_input) m_input->OnMouseButtonDown(hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), VK_MBUTTON);
            return 0;
        }
        case WM_MBUTTONUP: {
            if (m_controlsEditorOpen) return 0;
            if (m_input) m_input->OnMouseButtonUp(hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), VK_MBUTTON);
            return 0;
        }
        case WM_XBUTTONDOWN: {
            if (m_controlsEditorOpen) return TRUE;
            SetForegroundWindow(m_hwnd);
            SetFocus(m_hwnd);
            UINT xbtn = (GET_XBUTTON_WPARAM(wParam) == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
            if (m_input) m_input->OnMouseButtonDown(hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), xbtn);
            return TRUE;
        }
        case WM_XBUTTONUP: {
            if (m_controlsEditorOpen) return TRUE;
            UINT xbtn = (GET_XBUTTON_WPARAM(wParam) == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
            if (m_input) m_input->OnMouseButtonUp(hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), xbtn);
            return TRUE;
        }
        case WM_MOUSEMOVE: {
            if (m_controlsEditorOpen) return 0;
            if (m_input) {
                m_input->OnMouseMove(hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            }
            return 0;
        }
        case WM_LBUTTONUP:
        case WM_RBUTTONUP: {
            if (m_controlsEditorOpen) return 0;
            if (m_input) {
                m_input->OnMouseUp(hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), msg == WM_RBUTTONUP);
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            if (m_controlsEditorOpen) return 0;
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd, &pt);
            if (m_input) {
                m_input->OnMouseWheel(pt.x, pt.y, GET_WHEEL_DELTA_WPARAM(wParam));
            }
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
