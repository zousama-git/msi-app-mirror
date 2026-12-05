#include "app_window/app_window_helpers.h"
#include "d3d11_renderer.h"
#include "adb_client.h"
#include "scrcpy_session.h"
#include "input_engine.h"
#include "webview_host.h"

namespace fs = std::filesystem;
using namespace appwin_detail;

bool AppWindow::HandleConfiguredShortcut(UINT vk, bool ctrl, bool shift, bool alt) {
    if (!m_settings.isObject() || !m_settings.contains("shortcuts")) return false;
    const auto& sc = m_settings["shortcuts"];
    if (!sc.isObject()) return false;

    auto matches = [&](const std::string& combo) -> bool {
        if (combo.empty()) return false;
        bool reqCtrl = combo.find("Ctrl") != std::string::npos;
        bool reqShift = combo.find("Shift") != std::string::npos;
        bool reqAlt = combo.find("Alt") != std::string::npos;
        if (reqCtrl != ctrl || reqShift != shift || reqAlt != alt) return false;
        size_t pos = combo.find_last_of('+');
        std::string key = (pos == std::string::npos) ? combo : combo.substr(pos + 1);
        while (!key.empty() && key.front() == ' ') key.erase(key.begin());
        while (!key.empty() && key.back() == ' ') key.pop_back();
        if (key == "F11") return vk == VK_F11;
        if (key == "PgUp") return vk == VK_PRIOR;
        if (key == "Up") return vk == VK_UP;
        if (key == "Down") return vk == VK_DOWN;
        if (key.size() == 1) {
            char ch = static_cast<char>(std::toupper(static_cast<unsigned char>(key[0])));
            return vk == static_cast<UINT>(ch);
        }
        return false;
    };

    if (matches(sc["toggleFullscreen"].asString())) { ToggleFullscreen(); return true; }
    if (matches(sc["takeScreenshot"].asString())) { TakeScreenshot(); return true; }
    if (matches(sc["toggleRecording"].asString())) { ToggleScreenRecording(); return true; }
    if (matches(sc["bossKey"].asString())) {
        ShowWindow(m_hwnd, IsWindowVisible(m_hwnd) ? SW_HIDE : SW_SHOW);
        return true;
    }
    if (matches(sc["volumeUp"].asString())) {
        m_volume = std::min(100, m_volume + 5);
        if (m_session) m_session->SetAudioOutputVolume(m_volume, m_muted);
        BroadcastFullState();
        return true;
    }
    if (matches(sc["volumeDown"].asString())) {
        m_volume = std::max(0, m_volume - 5);
        if (m_session) m_session->SetAudioOutputVolume(m_volume, m_muted);
        BroadcastFullState();
        return true;
    }
    if (matches(sc["muteUnmute"].asString())) {
        m_muted = !m_muted;
        if (m_session) m_session->SetAudioOutputVolume(m_volume, m_muted);
        BroadcastFullState();
        return true;
    }
    if (matches(sc["home"].asString()) && m_input) { m_input->TriggerAndroidHome(); return true; }
    if (matches(sc["back"].asString()) && m_input) { m_input->TriggerAndroidBack(); return true; }
    return false;
}

LRESULT CALLBACK AppWindow::MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<AppWindow*>(cs->lpCreateParams);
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
        self = reinterpret_cast<AppWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<AppWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return self ? self->HandleViewportMessage(hwnd, msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK AppWindow::OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK AppWindow::HudWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT AppWindow::HandleMainMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCCALCSIZE:
        if (wParam == TRUE) return 0;
        break;
    case WM_NCHITTEST: {
        if (m_fullscreen || m_fixWindowSize) return HTCLIENT;
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(m_hwnd, &pt);
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        int b = ScaledPx(kResizeBorderLogical);
        bool left = pt.x < b, right = pt.x >= rc.right - b;
        bool top = pt.y < b, bottom = pt.y >= rc.bottom - b;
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
    case WM_SIZE:
    case WM_MOVE:
        if (msg == WM_SIZE) UpdateLayout();
        else {
            SyncOverlayBoundsAndRegion();
            SyncHudOverlay();
            if (m_webview) m_webview->NotifyParentMoved();
        }
        return 0;
    case WM_DPICHANGED: {
        m_dpi = HIWORD(wParam);
        auto* suggested = reinterpret_cast<RECT*>(lParam);
        SetWindowPos(m_hwnd, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        UpdateLayout();
        return 0;
    }
    case WM_APP_POST_JSON: {
        auto* payload = reinterpret_cast<json::Value*>(lParam);
        if (payload) {
            if (m_webview) m_webview->PostJson(*payload);
            delete payload;
        }
        return 0;
    }
    case WM_APP + 20:
        BroadcastFullState();
        return 0;
    case WM_TIMER:
        if (wParam == 2 && m_renderer) {
            m_renderer->RenderFrame();
            if (m_input) m_input->PollGamepad();
        } else if (wParam == 1) {
            BroadcastFullState();
        }
        return 0;
    case WM_DESTROY:
        KillTimer(m_hwnd, 1);
        KillTimer(m_hwnd, 2);
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

LRESULT AppWindow::HandleViewportMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!m_input) return DefWindowProcW(hwnd, msg, wParam, lParam);
    switch (msg) {
    case WM_LBUTTONDOWN:
        SetFocus(hwnd);
        m_input->OnMouseDown(hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), false);
        return 0;
    case WM_LBUTTONUP:
        m_input->OnMouseUp(hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), false);
        return 0;
    case WM_RBUTTONDOWN:
        SetFocus(hwnd);
        m_input->OnMouseDown(hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), true);
        return 0;
    case WM_RBUTTONUP:
        m_input->OnMouseUp(hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), true);
        return 0;
    case WM_MOUSEMOVE:
        m_input->OnMouseMove(hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
    case WM_MOUSEWHEEL:
        m_input->OnMouseWheel(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    case WM_SETCURSOR:
        if (m_msiRedCursor && m_settings.isObject() && m_settings["cursorStyle"].asString("msi") == "msi") {
            SetCursor(m_msiRedCursor);
            return TRUE;
        }
        break;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
        if (HandleConfiguredShortcut(static_cast<UINT>(wParam), ctrl, shift, alt)) return 0;
        if (wParam == VK_ESCAPE && m_fullscreen) { ToggleFullscreen(); return 0; }
        if (m_input->OnKeyDown(hwnd, static_cast<UINT>(wParam), (lParam & (1 << 30)) != 0)) return 0;
        break;
    }
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (m_input->OnKeyUp(hwnd, static_cast<UINT>(wParam))) return 0;
        break;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
