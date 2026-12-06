#include "app_window/app_window_helpers.h"

namespace fs = std::filesystem;
using namespace appwin_detail;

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
                if (cw != prev["customWidth"].asInt(0) || ch != prev["customHeight"].asInt(0)) {
                    if (cw >= 240 && ch >= 240) {
                        m_adb->SetCustomDisplaySize(serial, cw, ch);
                        if (m_session && m_session->IsConnected()) {
                            m_session->RequestReconnect();
                        }
                    }
                }
                int dpiVal = cur["pixelDensity"].asInt(0);
                if (dpiVal != prev["pixelDensity"].asInt(0) && dpiVal > 0) {
                    m_adb->SetCustomDensity(serial, dpiVal);
                }
                std::string orient = cur["screenOrientation"].asString("auto");
                if (orient != prev["screenOrientation"].asString("auto")) {
                    if (orient == "0") m_adb->SetRotationMode(serial, "portrait");
                    else if (orient == "90") m_adb->SetRotationMode(serial, "landscape");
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


