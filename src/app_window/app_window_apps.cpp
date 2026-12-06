#include "app_window/app_window_helpers.h"
#include "adb_client.h"
#include "scrcpy_session.h"
#include "webview_host.h"

namespace fs = std::filesystem;
using namespace appwin_detail;

void AppWindow::LoadCachedApps(const std::string& serial) {
    if (serial.empty()) return;
    fs::path cacheFile = fs::path(GetConfigDir()) / (L"apps_" + Utf8ToWide(serial) + L".json");
    std::ifstream ifs(cacheFile);
    if (!ifs) return;
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    json::Value parsed = json::parse(content);
    if (!parsed.isArray()) return;

    std::vector<AndroidAppInfo> apps;
    for (const auto& item : parsed.asArray()) {
        AndroidAppInfo a;
        a.packageName = item["packageName"].asString();
        a.label = item["label"].asString();
        a.isGame = item["isGame"].asBool(false);
        a.iconRelPath = item["iconRelPath"].asString();
        if (!a.packageName.empty()) apps.push_back(std::move(a));
    }
    {
        std::lock_guard<std::mutex> lock(m_appsMutex);
        m_installedApps = std::move(apps);
        m_appsLoadedSerial = serial;
    }
    BroadcastApps();
}

void AppWindow::SaveCachedApps(const std::string& serial, const std::vector<AndroidAppInfo>& apps) {
    if (serial.empty()) return;
    json::Array arr;
    for (const auto& a : apps) {
        json::Object o;
        o["packageName"] = a.packageName;
        o["label"] = a.label;
        o["isGame"] = a.isGame;
        o["iconRelPath"] = a.iconRelPath;
        arr.push_back(std::move(o));
    }
    fs::path cacheFile = fs::path(GetConfigDir()) / (L"apps_" + Utf8ToWide(serial) + L".json");
    std::ofstream ofs(cacheFile, std::ios::trunc);
    if (ofs) ofs << json::stringify(json::Value(std::move(arr)));
}

json::Value AppWindow::BuildAppsPayload() const {
    std::lock_guard<std::mutex> lock(m_appsMutex);
    json::Object root;
    root["type"] = "apps_sync";
    root["loading"] = m_appsLoading;
    root["serial"] = m_appsLoadedSerial;

    json::Array arr;
    for (const auto& a : m_installedApps) {
        json::Object o;
        o["packageName"] = a.packageName;
        o["label"] = a.label;
        o["isGame"] = a.isGame;
        o["iconUrl"] = a.iconRelPath;
        o["pinned"] = IsPinnedGame(a.packageName);
        arr.push_back(std::move(o));
    }
    root["apps"] = std::move(arr);
    return json::Value(std::move(root));
}

void AppWindow::BroadcastApps() {
    if (!m_webview || !m_uiInitialized) return;
    auto* copy = new json::Value(BuildAppsPayload());
    PostMessageW(m_hwnd, WM_APP_POST_JSON, 0, reinterpret_cast<LPARAM>(copy));
}

void AppWindow::FetchAppsAsync(const std::string& serial, bool forceRefresh) {
    if (serial.empty() || !m_adb) return;
    {
        std::lock_guard<std::mutex> lock(m_appsMutex);
        if (m_appsLoading) return;
        if (!forceRefresh && m_appsLoadedSerial == serial && !m_installedApps.empty()) return;
        m_appsLoading = true;
    }
    BroadcastApps();

    wchar_t exeDir[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exeDir, MAX_PATH);
    PathRemoveFileSpecW(exeDir);
    fs::path serverJar = fs::path(exeDir) / L"scrcpy-server";
    fs::path iconDir = fs::path(GetConfigDir()) / L"app_icons" / Utf8ToWide(serial);
    std::error_code ec;
    fs::create_directories(iconDir, ec);

    ++m_bgWorkers;
    std::thread([this, serial, serverJar, iconDir]() {
        auto apps = m_adb->FetchInstalledAppsWithIcons(serial, serverJar.wstring(), iconDir.wstring());
        {
            std::lock_guard<std::mutex> lock(m_appsMutex);
            m_installedApps = apps;
            m_appsLoadedSerial = serial;
            m_appsLoading = false;
        }
        SaveCachedApps(serial, apps);
        if (m_alive.load()) BroadcastApps();
        --m_bgWorkers;
    }).detach();
}
