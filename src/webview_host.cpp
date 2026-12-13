#include "webview_host.h"
#include "app_paths.h"
#include <shlwapi.h>
#include <shlobj.h>
#include <filesystem>
#include <vector>

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

namespace {

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
    return out;
}

} // namespace

WebViewHost::~WebViewHost() {
    Shutdown();
}

HMODULE WebViewHost::LoadWebView2Loader() {
    wchar_t exeDir[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exeDir, MAX_PATH);
    PathRemoveFileSpecW(exeDir);

    std::vector<fs::path> candidates = {
        fs::path(exeDir) / L"WebView2Loader.dll",
        L"C:\\Program Files\\Microsoft Visual Studio\\18\\Insiders\\Common7\\IDE\\PrivateAssemblies\\WebView2Loader.dll",
        L"C:\\Program Files (x86)\\Windows Kits\\10\\Windows Performance Toolkit\\WebView2Loader.dll"
    };

    for (const auto& p : candidates) {
        std::error_code ec;
        if (fs::exists(p, ec)) {
            HMODULE mod = LoadLibraryW(p.c_str());
            if (mod) return mod;
        }
    }
    return LoadLibraryW(L"WebView2Loader.dll");
}

bool WebViewHost::Initialize(HWND hostHwnd, const std::wstring& uiFolder, MessageCallback onMessage, std::function<void()> onReady, const std::wstring& appIconsFolder) {
    m_hwnd = hostHwnd;
    m_uiFolder = uiFolder;
    m_iconsFolder = appIconsFolder;
    m_onMessage = std::move(onMessage);
    m_onReady = std::move(onReady);

    m_loaderMod = LoadWebView2Loader();
    if (!m_loaderMod) return false;

    auto createEnvFn = reinterpret_cast<PFN_CreateCoreWebView2EnvironmentWithOptions>(
        GetProcAddress(m_loaderMod, "CreateCoreWebView2EnvironmentWithOptions"));
    if (!createEnvFn) return false;

    // Store WebView2 profile in local writable data dir (exeDir if writable, else %LOCALAPPDATA%\MSIAppMirror)
    fs::path userDataDir = app_paths::GetWritableDataRoot() / L"webview2_data";
    std::error_code ec;
    fs::create_directories(userDataDir, ec);

    auto* envHandler = new EnvCompletedHandler([this](HRESULT err, ICoreWebView2Environment* env) -> HRESULT {
        if (FAILED(err) || !env) return err;
        m_env = env;

        auto* ctrlHandler = new ControllerCompletedHandler([this](HRESULT cErr, ICoreWebView2Controller* ctrl) -> HRESULT {
            if (FAILED(cErr) || !ctrl) return cErr;
            m_controller = ctrl;

            // Set transparent background so rounded popovers/shadows blend cleanly
            ComPtr<ICoreWebView2Controller2> ctrl2;
            if (SUCCEEDED(m_controller.As(&ctrl2)) && ctrl2) {
                COREWEBVIEW2_COLOR transparent{0, 0, 0, 0};
                ctrl2->put_DefaultBackgroundColor(transparent);
            }

            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            m_controller->put_Bounds(rc);
            m_controller->put_IsVisible(TRUE);

            if (FAILED(m_controller->get_CoreWebView2(&m_webview)) || !m_webview) {
                return E_FAIL;
            }

            ComPtr<ICoreWebView2Settings> settings;
            if (SUCCEEDED(m_webview->get_Settings(&settings)) && settings) {
                settings->put_IsScriptEnabled(TRUE);
                settings->put_IsWebMessageEnabled(TRUE);
                settings->put_AreDefaultContextMenusEnabled(FALSE);
                settings->put_IsStatusBarEnabled(FALSE);
                settings->put_IsZoomControlEnabled(FALSE);
                settings->put_AreDefaultScriptDialogsEnabled(FALSE);

                ComPtr<ICoreWebView2Settings3> settings3;
                if (SUCCEEDED(settings.As(&settings3)) && settings3) {
                    settings3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
                }
            }

            auto* msgHandler = new WebMessageHandler([this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                if (!args) return S_OK;
                LPWSTR rawJson = nullptr;
                if (SUCCEEDED(args->get_WebMessageAsJson(&rawJson)) && rawJson) {
                    std::string utf8 = WideToUtf8(rawJson);
                    CoTaskMemFree(rawJson);
                    json::Value parsed = json::parse(utf8);
                    // Unwrap string-encoded messages if postMessage passed a string
                    if (parsed.isString()) {
                        parsed = json::parse(parsed.asString());
                    }
                    if (m_onMessage) {
                        m_onMessage(parsed);
                    }
                }
                return S_OK;
            });
            m_webview->add_WebMessageReceived(msgHandler, &m_msgToken);
            msgHandler->Release();

            auto* navHandler = new NavCompletedHandler([this](ICoreWebView2*, IUnknown*) -> HRESULT {
                m_ready = true;
                if (m_onReady) m_onReady();
                return S_OK;
            });
            m_webview->add_NavigationCompleted(navHandler, &m_navToken);
            navHandler->Release();

            // Map virtual host https://app.msimirror.local -> uiFolder for secure local asset loading
            ComPtr<ICoreWebView2_3> webview3;
            if (SUCCEEDED(m_webview.As(&webview3)) && webview3) {
                if (!m_iconsFolder.empty()) {
                    std::error_code iconEc;
                    fs::create_directories(m_iconsFolder, iconEc);
                    webview3->SetVirtualHostNameToFolderMapping(
                        L"icons.msimirror.local",
                        m_iconsFolder.c_str(),
                        COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
                }
                webview3->SetVirtualHostNameToFolderMapping(
                    L"app.msimirror.local",
                    m_uiFolder.c_str(),
                    COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
                m_webview->Navigate(L"https://app.msimirror.local/index.html");
            } else {
                std::wstring fileUrl = L"file:///" + m_uiFolder + L"/index.html";
                for (auto& ch : fileUrl) {
                    if (ch == L'\\') ch = L'/';
                }
                m_webview->Navigate(fileUrl.c_str());
            }
            return S_OK;
        });

        HRESULT hr2 = m_env->CreateCoreWebView2Controller(m_hwnd, ctrlHandler);
        ctrlHandler->Release();
        return hr2;
    });

    HRESULT hr = createEnvFn(nullptr, userDataDir.c_str(), nullptr, envHandler);
    envHandler->Release();
    return SUCCEEDED(hr);
}

void WebViewHost::Shutdown() {
    m_ready = false;
    if (m_webview) {
        if (m_msgToken.value != 0) m_webview->remove_WebMessageReceived(m_msgToken);
        if (m_navToken.value != 0) m_webview->remove_NavigationCompleted(m_navToken);
    }
    if (m_controller) {
        m_controller->Close();
    }
    m_webview.Reset();
    m_controller.Reset();
    m_env.Reset();
    if (m_loaderMod) {
        FreeLibrary(m_loaderMod);
        m_loaderMod = nullptr;
    }
}

void WebViewHost::Resize(int width, int height) {
    if (!m_controller) return;
    RECT rc{0, 0, std::max(width, 1), std::max(height, 1)};
    m_controller->put_Bounds(rc);
}

void WebViewHost::NotifyParentMoved() {
    if (m_controller) {
        m_controller->NotifyParentWindowPositionChanged();
    }
}

void WebViewHost::PostJson(const json::Value& payload) {
    if (!m_webview || !m_ready) return;
    std::wstring wjson = Utf8ToWide(json::stringify(payload));
    m_webview->PostWebMessageAsJson(wjson.c_str());
}

void WebViewHost::FocusWebView() {
    if (m_controller) {
        m_controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
    }
}
