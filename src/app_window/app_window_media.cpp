#include "app_window/app_window_helpers.h"
#include "d3d11_renderer.h"
#include "adb_client.h"
#include "scrcpy_session.h"

namespace fs = std::filesystem;
using namespace appwin_detail;

void AppWindow::PromptAndInstallApk() {
    wchar_t fileBuf[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFilter = L"Android APK (*.apk)\0*.apk\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        InstallApkFileAsync(fileBuf);
    }
}

void AppWindow::InstallApkFileAsync(const std::wstring& apkPath) {
    if (!m_adb || !m_session) return;
    std::string serial = m_session->GetActiveSerial();
    if (serial.empty()) {
        SendToast("Connect a device first to install APK");
        return;
    }
    SendToast("Installing APK...");
    ++m_bgWorkers;
    std::thread([this, serial, apkPath]() {
        std::string msg;
        bool ok = m_adb->InstallApk(serial, apkPath, msg);
        if (m_alive.load()) {
            SendToast(ok ? "APK installed successfully" : ("APK install failed: " + msg));
            if (ok) FetchAppsAsync(serial, true);
        }
        --m_bgWorkers;
    }).detach();
}

void AppWindow::TakeScreenshot() {
    if (!m_renderer) return;
    fs::path dir = fs::path(GetCapturesDir());
    std::wstring path = (dir / TimestampFilename(L"MSI_Screenshot", L".png")).wstring();
    bool ok = m_renderer->CaptureScreenshotPng(path);
    m_shotTestOk = ok;
    if (ok) {
        PlayShutterSound();
        SendToast("Screenshot saved");
    } else {
        SendToast("Screenshot failed");
    }
}

void AppWindow::ToggleScreenRecording() {
    if (!m_session) return;
    if (m_session->IsRecording()) {
        std::wstring saved = m_session->StopRecording();
        SendToast(saved.empty() ? "Recording stopped" : "Recording saved");
    } else {
        fs::path dir = fs::path(GetCapturesDir());
        std::wstring path = (dir / TimestampFilename(L"MSI_Recording", L".mp4")).wstring();
        if (m_session->StartRecording(path)) {
            SendToast("Screen recording started");
        } else {
            SendToast("Failed to start recording");
        }
    }
    BroadcastFullState();
}

void AppWindow::OpenMediaFolder() {
    std::wstring dir = GetCapturesDir();
    ShellExecuteW(m_hwnd, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
