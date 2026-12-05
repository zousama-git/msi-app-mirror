#include "app_window/app_window_helpers.h"
#include "d3d11_renderer.h"
#include "input_engine.h"
#include "webview_host.h"

namespace fs = std::filesystem;
using namespace appwin_detail;

void AppWindow::UpdateLayout() {
    if (!m_hwnd) return;
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    int w = std::max<int>(1, rc.right - rc.left);
    int h = std::max<int>(1, rc.bottom - rc.top);

    int topH = m_fullscreen ? 0 : ScaledPx(kTopBarLogicalH);
    int sideW = (!m_fullscreen && m_sidebarOpen) ? ScaledPx(kSidebarLogicalW) : 0;

    RECT vpRc{0, topH, std::max(1, w - sideW), std::max(topH + 1, h)};
    if (m_viewMode == "home" && !m_fullscreen && !m_controlsEditorOpen) {
        int dockW = ScaledPx(m_mirrorDockLogicalW);
        int dockTop = ScaledPx(m_mirrorDockLogicalTop);
        int dockH = ScaledPx(m_mirrorDockLogicalH);
        int availW = std::max(1, w - sideW);
        if (dockW > availW - 20) dockW = std::max(160, availW / 3);
        int vpRight = availW - ScaledPx(18);
        int vpLeft = std::max(0, vpRight - dockW);
        int vpTop = std::max(topH, dockTop);
        int vpBottom = std::min(h - ScaledPx(12), vpTop + dockH);
        if (vpBottom <= vpTop + 40) vpBottom = h;
        vpRc = RECT{vpLeft, vpTop, vpRight, vpBottom};
    }

    m_currentViewportRect = vpRc;
    if (m_viewportHwnd) {
        MoveWindow(m_viewportHwnd, vpRc.left, vpRc.top,
                   std::max<int>(1, vpRc.right - vpRc.left),
                   std::max<int>(1, vpRc.bottom - vpRc.top), TRUE);
    }
    if (m_renderer) {
        m_renderer->Resize(static_cast<uint32_t>(std::max<int>(1, vpRc.right - vpRc.left)),
                           static_cast<uint32_t>(std::max<int>(1, vpRc.bottom - vpRc.top)));
    }
    SyncOverlayBoundsAndRegion();
    SyncHudOverlay();
}

void AppWindow::SyncOverlayBoundsAndRegion() {
    if (!m_hwnd || !m_overlayHwnd) return;
    RECT clientRc{};
    GetClientRect(m_hwnd, &clientRc);
    POINT tl{clientRc.left, clientRc.top};
    POINT br{clientRc.right, clientRc.bottom};
    ClientToScreen(m_hwnd, &tl);
    ClientToScreen(m_hwnd, &br);

    int w = std::max<int>(1, br.x - tl.x);
    int h = std::max<int>(1, br.y - tl.y);
    SetWindowPos(m_overlayHwnd, HWND_TOP, tl.x, tl.y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (m_webview) {
        m_webview->Resize(w, h);
    }

    if (m_modalCoversAll || m_controlsEditorOpen || m_viewMode == "home") {
        SetWindowRgn(m_overlayHwnd, nullptr, TRUE);
        return;
    }

    HRGN total = CreateRectRgn(0, 0, 0, 0);
    int topH = m_fullscreen ? 0 : ScaledPx(kTopBarLogicalH);
    int sideW = (!m_fullscreen && m_sidebarOpen) ? ScaledPx(kSidebarLogicalW) : 0;

    if (topH > 0) {
        HRGN topRgn = CreateRectRgn(0, 0, w, topH);
        CombineRgn(total, total, topRgn, RGN_OR);
        DeleteObject(topRgn);
    }
    if (sideW > 0) {
        HRGN sideRgn = CreateRectRgn(w - sideW, topH, w, h);
        CombineRgn(total, total, sideRgn, RGN_OR);
        DeleteObject(sideRgn);
    }
    for (const auto& r : m_dynamicHitRects) {
        HRGN hr = CreateRectRgn(r.left, r.top, r.right, r.bottom);
        CombineRgn(total, total, hr, RGN_OR);
        DeleteObject(hr);
    }
    SetWindowRgn(m_overlayHwnd, total, TRUE);
}

void AppWindow::SyncHudOverlay() {
    if (!m_hudHwnd || !m_viewportHwnd) return;
    if (!m_onScreenControls || m_controlsEditorOpen || !m_input) {
        ShowWindow(m_hudHwnd, SW_HIDE);
        return;
    }

    RECT vpRc{};
    GetClientRect(m_viewportHwnd, &vpRc);
    POINT tl{vpRc.left, vpRc.top}, br{vpRc.right, vpRc.bottom};
    ClientToScreen(m_viewportHwnd, &tl);
    ClientToScreen(m_viewportHwnd, &br);
    int w = std::max<int>(1, br.x - tl.x);
    int h = std::max<int>(1, br.y - tl.y);
    SetWindowPos(m_hudHwnd, HWND_TOP, tl.x, tl.y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);

    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(memDc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ oldBmp = SelectObject(memDc, dib);

    if (bits) {
        memset(bits, 0, static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
        Gdiplus::Graphics gfx(memDc);
        gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        gfx.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);

        bool dpadEn = false;
        float dpadX = 0.18f, dpadY = 0.74f;
        AimPanShootConfig aim{};
        std::vector<KeyTapBinding> taps;
        m_input->GetOverlaySnapshot(dpadEn, dpadX, dpadY, aim, taps);

        BYTE alpha = static_cast<BYTE>(std::clamp(m_controlsOpacity * 255 / 100, 20, 255));
        Gdiplus::FontFamily ff(L"Segoe UI");
        Gdiplus::Font font(&ff, 11.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::StringFormat sf;
        sf.SetAlignment(Gdiplus::StringAlignmentCenter);
        sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);

        Gdiplus::SolidBrush bgBrush(Gdiplus::Color(alpha, 24, 26, 32));
        Gdiplus::Pen borderPen(Gdiplus::Color(alpha, 229, 37, 58), 1.5f);
        Gdiplus::SolidBrush textBrush(Gdiplus::Color(alpha, 245, 247, 250));

        if (dpadEn) {
            float cx = dpadX * w, cy = dpadY * h, r = 28.0f;
            gfx.FillEllipse(&bgBrush, cx - r, cy - r, r * 2, r * 2);
            gfx.DrawEllipse(&borderPen, cx - r, cy - r, r * 2, r * 2);
            Gdiplus::RectF tr(cx - r, cy - r, r * 2, r * 2);
            gfx.DrawString(L"WASD", -1, &font, tr, &sf, &textBrush);
        }

        for (const auto& t : taps) {
            if (!t.showKeys) continue;
            float cx = t.normX * w, cy = t.normY * h, r = 14.0f;
            gfx.FillEllipse(&bgBrush, cx - r, cy - r, r * 2, r * 2);
            gfx.DrawEllipse(&borderPen, cx - r, cy - r, r * 2, r * 2);
            std::wstring lbl = Utf8ToWide(t.label);
            Gdiplus::RectF tr(cx - r, cy - r, r * 2, r * 2);
            gfx.DrawString(lbl.c_str(), -1, &font, tr, &sf, &textBrush);
        }
    }

    POINT ptSrc{0, 0};
    POINT ptDst{tl.x, tl.y};
    SIZE sz{w, h};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(m_hudHwnd, screenDc, &ptDst, &sz, memDc, &ptSrc, 0, &bf, ULW_ALPHA);

    SelectObject(memDc, oldBmp);
    DeleteObject(dib);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
}
