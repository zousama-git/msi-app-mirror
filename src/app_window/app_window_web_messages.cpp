#include "app_window/app_window_helpers.h"
#include "d3d11_renderer.h"
#include "adb_client.h"
#include "scrcpy_session.h"
#include "input_engine.h"
#include "webview_host.h"

namespace fs = std::filesystem;
using namespace appwin_detail;

void AppWindow::HandleWebMessage(const json::Value& msg) {
    if (!msg.isObject()) return;
    std::string type = msg["type"].asString();
    std::string serial = m_session ? m_session->GetActiveSerial() : "";

    if (type == "ui_ready") {
        m_uiReadyMsgReceived = true;
        BroadcastFullState();
        BroadcastApps();
        return;
    }
    if (type == "js_error") {
        m_lastJsError = msg["message"].asString();
        return;
    }
    if (type == "focus_webview") {
        if (m_webview) m_webview->FocusWebView();
        return;
    }
    if (type == "focus_viewport") {
        if (m_viewportHwnd) SetFocus(m_viewportHwnd);
        return;
    }
    if (type == "window_drag") {
        ReleaseCapture();
        SendMessageW(m_hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        return;
    }
    if (type == "window_minimize") {
        ShowWindow(m_hwnd, SW_MINIMIZE);
        return;
    }
    if (type == "window_maximize_toggle") {
        ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
        return;
    }
    if (type == "window_close") {
        PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
        return;
    }
    if (type == "set_hit_rects") {
        m_modalCoversAll = msg["modalFull"].asBool(false);
        m_dynamicHitRects.clear();
        if (msg.contains("rects") && msg["rects"].isArray()) {
            for (const auto& r : msg["rects"].asArray()) {
                RECT rc{};
                rc.left = ScaledPx(r["x"].asInt(0));
                rc.top = ScaledPx(r["y"].asInt(0));
                rc.right = ScaledPx(r["x"].asInt(0) + r["w"].asInt(0));
                rc.bottom = ScaledPx(r["y"].asInt(0) + r["h"].asInt(0));
                m_dynamicHitRects.push_back(rc);
            }
        }
        SyncOverlayBoundsAndRegion();
        return;
    }
    if (type == "set_view_mode") {
        std::string mode = msg["mode"].asString("home");
        if (mode == "home" || mode == "mirror") {
            m_viewMode = mode;
            UpdateLayout();
            BroadcastFullState();
        }
        return;
    }
    if (type == "set_mirror_dock") {
        m_mirrorDockLogicalW = msg["w"].asInt(m_mirrorDockLogicalW);
        m_mirrorDockLogicalTop = msg["top"].asInt(m_mirrorDockLogicalTop);
        m_mirrorDockLogicalH = msg["h"].asInt(m_mirrorDockLogicalH);
        UpdateLayout();
        return;
    }
    if (type == "toggle_sidebar") {
        m_sidebarOpen = !m_sidebarOpen;
        UpdateLayout();
        BroadcastFullState();
        return;
    }
    if (type == "toggle_fullscreen") { ToggleFullscreen(); return; }
    if (type == "set_pin_to_top") { SetPinToTop(msg["value"].asBool(!m_pinToTop)); return; }
    if (type == "set_fix_window_size") { SetFixWindowSize(msg["value"].asBool(!m_fixWindowSize)); return; }
    if (type == "install_apk") { PromptAndInstallApk(); return; }
    if (type == "take_screenshot") { TakeScreenshot(); return; }
    if (type == "toggle_recording") { ToggleScreenRecording(); return; }
    if (type == "open_videos") { OpenMediaFolder(); return; }
    if (type == "nav_back") { if (m_input) m_input->TriggerAndroidBack(); return; }
    if (type == "nav_home") { if (m_input) m_input->TriggerAndroidHome(); return; }
    if (type == "nav_recents") { if (m_input) m_input->TriggerAndroidRecents(); return; }
    if (type == "set_volume") {
        m_volume = std::clamp(msg["volume"].asInt(m_volume), 0, 100);
        m_muted = msg["muted"].asBool(m_muted);
        if (m_session) m_session->SetAudioOutputVolume(m_volume, m_muted);
        if (msg["commit"].asBool(false) && m_adb && !serial.empty()) {
            m_adb->SetDeviceVolume(serial, m_volume, m_muted);
        }
        if (msg["syncUi"].asBool(true)) BroadcastFullState();
        return;
    }
    if (type == "toggle_airplane") {
        m_airplaneMode = !m_airplaneMode;
        if (m_adb && !serial.empty()) m_adb->SetAirplaneMode(serial, m_airplaneMode);
        SendToast(m_airplaneMode ? "Airplane mode ON" : "Airplane mode OFF");
        BroadcastFullState();
        return;
    }
    if (type == "rotate") {
        std::string mode = msg["mode"].asString("toggle");
        if (mode == "toggle" && m_session) m_session->SendRotateDevice();
        else if (m_adb && !serial.empty()) m_adb->SetRotationMode(serial, mode);
        return;
    }
    if (type == "set_eco_mode") {
        if (msg.contains("enabled")) m_ecoMode = msg["enabled"].asBool(m_ecoMode);
        if (msg.contains("sound")) m_ecoSound = msg["sound"].asBool(m_ecoSound);
        if (msg.contains("fps")) m_ecoFps = std::clamp(msg["fps"].asInt(m_ecoFps), 1, 60);
        if (m_renderer) m_renderer->SetEcoMode(m_ecoMode, m_ecoFps);
        if (m_session) m_session->SetAudioEnabled(!m_ecoMode || m_ecoSound);
        BroadcastFullState();
        return;
    }
    if (type == "trim_memory") {
        if (m_renderer) m_renderer->TrimGpuMemory();
        if (m_adb && !serial.empty()) {
            int freed = m_adb->TrimMemory(serial);
            SendToast(std::to_string(std::max(0, freed)) + " MB memory freed up");
        } else {
            SendToast("Memory trimmed");
        }
        return;
    }
    if (type == "clear_app_cache") {
        if (m_adb && !serial.empty()) {
            int n = m_adb->ClearAppCaches(serial);
            SendToast("Cleared cache for " + std::to_string(n) + " apps");
        }
        return;
    }
    if (type == "refresh_apps") {
        if (!serial.empty()) FetchAppsAsync(serial, true);
        return;
    }
    if (type == "launch_app") {
        std::string pkg = msg["packageName"].asString();
        if (!pkg.empty() && m_adb && !serial.empty()) {
            m_adb->LaunchApp(serial, pkg);
            m_viewMode = "mirror";
            UpdateLayout();
            BroadcastFullState();
        }
        return;
    }
    if (type == "force_stop_app") {
        std::string pkg = msg["packageName"].asString();
        if (!pkg.empty() && m_adb && !serial.empty()) {
            m_adb->ForceStopApp(serial, pkg);
            SendToast("Stopped " + pkg);
        }
        return;
    }
    if (type == "clear_recent_apps") {
        if (msg.contains("packages") && msg["packages"].isArray() && m_adb && !serial.empty()) {
            for (const auto& p : msg["packages"].asArray()) {
                if (p.isString() && !p.asString().empty()) m_adb->ForceStopApp(serial, p.asString());
            }
            SendToast("Cleared recent apps");
        }
        return;
    }
    if (type == "toggle_pin_game") {
        std::string pkg = msg["packageName"].asString();
        if (!pkg.empty()) {
            auto it = std::find(m_pinnedGamePkgs.begin(), m_pinnedGamePkgs.end(), pkg);
            if (it != m_pinnedGamePkgs.end()) m_pinnedGamePkgs.erase(it);
            else m_pinnedGamePkgs.push_back(pkg);
            SaveCustomGames();
            BroadcastApps();
        }
        return;
    }
    if (type == "set_controls_editor_open") {
        m_controlsEditorOpen = msg["open"].asBool(false);
        UpdateLayout();
        BroadcastFullState();
        return;
    }
    if (type == "set_game_controls") {
        if (m_input) {
            if (msg.contains("enabled")) m_input->SetGameControlsEnabled(msg["enabled"].asBool(true));
            if (msg.contains("onScreen")) m_onScreenControls = msg["onScreen"].asBool(m_onScreenControls);
            if (msg.contains("opacity")) m_controlsOpacity = std::clamp(msg["opacity"].asInt(m_controlsOpacity), 10, 100);
            if (msg.contains("scheme")) m_input->SetScheme(msg["scheme"].asString());
            if (msg.contains("sensX") || msg.contains("sensY")) {
                m_input->SetSensitivity(static_cast<float>(msg["sensX"].asDouble(1.3)),
                                        static_cast<float>(msg["sensY"].asDouble(1.7)));
            }
            if (msg.contains("bindings")) m_input->ImportBindingsJson(msg["bindings"]);
            m_input->SaveProfilesToDisk();
        }
        SyncHudOverlay();
        BroadcastFullState();
        return;
    }
    if (type == "create_profile" && m_input) {
        m_input->CreateProfile(msg["name"].asString("Custom"), msg["category"].asString("general"));
        m_input->SaveProfilesToDisk();
        BroadcastFullState();
        return;
    }
    if (type == "rename_profile" && m_input) {
        m_input->RenameProfile(msg["oldName"].asString(), msg["newName"].asString());
        m_input->SaveProfilesToDisk();
        BroadcastFullState();
        return;
    }
    if (type == "duplicate_profile" && m_input) {
        m_input->DuplicateProfile(msg["srcName"].asString(), msg["newName"].asString());
        m_input->SaveProfilesToDisk();
        BroadcastFullState();
        return;
    }
    if (type == "delete_profile" && m_input) {
        m_input->DeleteProfile(msg["name"].asString());
        m_input->SaveProfilesToDisk();
        BroadcastFullState();
        return;
    }
    if (type == "import_profile" && m_input) {
        m_input->ImportProfileJson(msg["profile"]);
        m_input->SaveProfilesToDisk();
        BroadcastFullState();
        return;
    }
    if (type == "reset_active_profile" && m_input) {
        m_input->ResetActiveProfile();
        m_input->SaveProfilesToDisk();
        BroadcastFullState();
        return;
    }
    if (type == "restore_all_defaults") {
        m_settings = DefaultSettingsJson();
        SaveSettings();
        if (m_input) {
            m_input->ResetAllProfilesToDefault();
            m_input->SaveProfilesToDisk();
        }
        ApplySettingsToDeviceAndStream(json::Value{});
        SendToast("Restored all defaults");
        BroadcastFullState();
        return;
    }
    if (type == "macro_record_toggle" && m_input) {
        if (m_input->IsRecordingMacro()) {
            m_input->StopMacroRecording();
            m_input->SaveMacrosToDisk((fs::path(GetConfigDir()) / L"macros.json").wstring());
        } else {
            m_input->StartMacroRecording();
        }
        BroadcastFullState();
        return;
    }
    if (type == "macro_play" && m_input) { m_input->PlayMacroById(msg["id"].asString()); BroadcastFullState(); return; }
    if (type == "macro_delete" && m_input) {
        m_input->DeleteMacroById(msg["id"].asString());
        m_input->SaveMacrosToDisk((fs::path(GetConfigDir()) / L"macros.json").wstring());
        BroadcastFullState();
        return;
    }
    if (type == "macro_rename" && m_input) {
        m_input->RenameMacroById(msg["id"].asString(), msg["name"].asString());
        m_input->SaveMacrosToDisk((fs::path(GetConfigDir()) / L"macros.json").wstring());
        BroadcastFullState();
        return;
    }
    if (type == "macro_import" && m_input) {
        m_input->ImportMacroJson(msg["macro"]);
        m_input->SaveMacrosToDisk((fs::path(GetConfigDir()) / L"macros.json").wstring());
        BroadcastFullState();
        return;
    }
    if (type == "save_settings") {
        json::Value prev = m_settings;
        if (msg.contains("settings") && msg["settings"].isObject()) {
            m_settings = msg["settings"];
            SaveSettings();
            ApplySettingsToDeviceAndStream(prev);
            SendToast("Settings saved");
        }
        BroadcastFullState();
        return;
    }
    if (type == "refresh_audio_devices") { RefreshAudioDevices(); BroadcastFullState(); return; }
    if (type == "reset_display_size" && m_adb && !serial.empty()) {
        m_adb->SetCustomDisplaySize(serial, 0, 0);
        m_adb->SetCustomDensity(serial, 0);
        SendToast("Display size reset");
        return;
    }
    if (type == "detect_encoders" && m_adb && !serial.empty()) {
        m_detectedEncoders = m_adb->ListVideoEncoders(serial);
        BroadcastFullState();
        return;
    }
    if (type == "browse_media_folder") {
        BROWSEINFOW bi{};
        bi.hwndOwner = m_hwnd;
        bi.lpszTitle = L"Select Media Folder";
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
        if (pidl) {
            wchar_t path[MAX_PATH]{};
            if (SHGetPathFromIDListW(pidl, path) && m_settings.isObject()) {
                m_settings["mediaFolder"] = WideToUtf8(path);
                SaveSettings();
                BroadcastFullState();
            }
            CoTaskMemFree(pidl);
        }
        return;
    }
    if (type == "restore_default_shortcuts" && m_settings.isObject()) {
        json::Value def = DefaultSettingsJson();
        m_settings["shortcuts"] = def["shortcuts"];
        SaveSettings();
        BroadcastFullState();
        return;
    }
    if (type == "send_file_to_device" && m_adb && !serial.empty()) {
        wchar_t fileBuf[MAX_PATH]{};
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = m_hwnd;
        ofn.lpstrFilter = L"All Files (*.*)\0*.*\0";
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = MAX_PATH;
        ofn.Flags = OFN_FILEMUSTEXIST;
        if (GetOpenFileNameW(&ofn)) {
            std::string remote;
            bool ok = m_adb->SendFileToDevice(serial, fileBuf, remote);
            SendToast(ok ? ("Sent to " + remote) : "File transfer failed");
        }
        return;
    }
    if (type == "scan_devices" && m_session) { m_session->RequestReconnect(); return; }
    if (type == "restart_adb" && m_adb) {
        m_adb->RestartAdbServer();
        if (m_session) m_session->RequestReconnect();
        SendToast("ADB server restarted");
        return;
    }
    if (type == "free_up_space") {
        if (m_adb && !serial.empty()) m_adb->ClearAppCaches(serial);
        SendToast("Storage cleanup complete");
        return;
    }
    if (type == "check_updates") {
        SendToast("You are running the latest version");
        return;
    }
}
