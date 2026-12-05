#include "app_window/app_window_helpers.h"

namespace appwin_detail {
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
    s["customHeight"] = 1920;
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
} // namespace appwin_detail
