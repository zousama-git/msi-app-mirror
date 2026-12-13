#pragma once
#include "webview2_minimal.h"
#include "json.h"
#include <wrl/client.h>
#include <string>
#include <functional>

class WebViewHost {
public:
    using MessageCallback = std::function<void(const json::Value& msg)>;

    WebViewHost() = default;
    ~WebViewHost();

    bool Initialize(HWND hostHwnd, const std::wstring& uiFolder, MessageCallback onMessage, std::function<void()> onReady = {}, const std::wstring& appIconsFolder = L"");
    void Shutdown();

    void Resize(int width, int height);
    void NotifyParentMoved();
    void PostJson(const json::Value& payload);
    void FocusWebView();

    bool IsReady() const { return m_ready; }
    ICoreWebView2* GetWebView() const { return m_webview.Get(); }

private:
    HMODULE LoadWebView2Loader();

    HWND m_hwnd{nullptr};
    HMODULE m_loaderMod{nullptr};
    Microsoft::WRL::ComPtr<ICoreWebView2Environment> m_env;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> m_controller;
    Microsoft::WRL::ComPtr<ICoreWebView2> m_webview;
    EventRegistrationToken m_msgToken{};
    EventRegistrationToken m_navToken{};
    MessageCallback m_onMessage;
    std::function<void()> m_onReady;
    std::wstring m_uiFolder;
    std::wstring m_iconsFolder;
    bool m_ready{false};
};
