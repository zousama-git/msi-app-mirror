#include "app_window/app_window_helpers.h"

namespace fs = std::filesystem;
using namespace appwin_detail;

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
    json::Object vpObj;
    vpObj["x"] = static_cast<double>(m_currentViewportRect.left) / dpr;
    vpObj["y"] = static_cast<double>(m_currentViewportRect.top) / dpr;
    vpObj["w"] = static_cast<double>(m_currentViewportRect.right - m_currentViewportRect.left) / dpr;
    vpObj["h"] = static_cast<double>(m_currentViewportRect.bottom - m_currentViewportRect.top) / dpr;
    state["vpRect"] = std::move(vpObj);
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
    HWND z = pin ? HWND_TOPMOST : HWND_NOTOPMOST;
    SetWindowPos(m_hwnd, z, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(m_overlayHwnd, z, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    BroadcastFullState();
}

void AppWindow::SetFixWindowSize(bool fix) {
    m_fixWindowSize = fix;
    SyncOverlayBoundsAndRegion();
    BroadcastFullState();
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


