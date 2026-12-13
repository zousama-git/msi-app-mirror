#include "input_engine.h"
#include "scrcpy_session.h"
#include "d3d11_renderer.h"
#include "adb_client.h"
#include <cmath>
#include <fstream>
#include <sstream>
#include <ctime>
#include <algorithm>
#include <cctype>

namespace {
constexpr uint64_t kPointerMousePrimary = 1;
constexpr uint64_t kPointerWasdStick    = 10;
constexpr uint64_t kPointerMouseAim     = 11;
constexpr uint64_t kPointerFireTap      = 12;
constexpr uint64_t kPointerFreeLook     = 13;

constexpr uint8_t kActionDown = 0;
constexpr uint8_t kActionUp   = 1;
constexpr uint8_t kActionMove = 2;

std::string CurrentTimestampStr() {
    std::time_t t = std::time(nullptr);
    std::tm tmBuf{};
    localtime_s(&tmBuf, &t);
    char buf[32]{};
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tmBuf);
    return buf;
}

json::Value ProfileToJson(const ControlProfile& p) {
    json::Object root;
    root["name"] = p.name;
    root["category"] = p.category;
    root["builtIn"] = p.builtIn;
    root["dpadEnabled"] = p.dpadEnabled;
    root["dpadX"] = static_cast<double>(p.dpadX);
    root["dpadY"] = static_cast<double>(p.dpadY);
    root["dpadRadius"] = static_cast<double>(p.dpadRadius);
    root["aimZoneX"] = static_cast<double>(p.aimZoneX);
    root["aimZoneY"] = static_cast<double>(p.aimZoneY);
    root["aimZoneW"] = static_cast<double>(p.aimZoneW);
    root["aimZoneH"] = static_cast<double>(p.aimZoneH);
    json::Array pkgArr;
    for (const auto& pkg : p.boundPackages) pkgArr.push_back(pkg);
    root["boundPackages"] = std::move(pkgArr);

    json::Object aim;
    aim["enabled"] = p.aim.enabled;
    aim["startStopVk"] = p.aim.startStopVk;
    aim["startStopLabel"] = p.aim.startStopLabel;
    aim["suspendVk"] = p.aim.suspendVk;
    aim["suspendLabel"] = p.aim.suspendLabel;
    aim["x"] = static_cast<double>(p.aim.x);
    aim["y"] = static_cast<double>(p.aim.y);
    aim["sensX"] = static_cast<double>(p.aim.sensX);
    aim["sensY"] = static_cast<double>(p.aim.sensY);
    aim["tweaks"] = p.aim.tweaks;
    aim["accel"] = p.aim.accel;
    aim["crosshair"] = p.aim.crosshair;
    aim["crosshairStyle"] = p.aim.crosshairStyle;
    aim["crosshairSize"] = p.aim.crosshairSize;
    aim["crosshairOpacity"] = p.aim.crosshairOpacity;
    aim["crosshairColor"] = p.aim.crosshairColor;
    aim["fireEnabled"] = p.aim.fireEnabled;
    aim["fireX"] = static_cast<double>(p.aim.fireX);
    aim["fireY"] = static_cast<double>(p.aim.fireY);
    aim["lookAroundEnabled"] = p.aim.lookAroundEnabled;
    aim["freeLookX"] = static_cast<double>(p.aim.freeLookX);
    aim["freeLookY"] = static_cast<double>(p.aim.freeLookY);
    aim["freeLookVk"] = p.aim.freeLookVk;
    aim["freeLookLabel"] = p.aim.freeLookLabel;
    aim["showKeys"] = p.aim.showKeys;
    root["aim"] = std::move(aim);

    json::Array arr;
    for (const auto& b : p.taps) {
        json::Object item;
        item["id"] = b.id;
        item["kind"] = b.kind;
        item["vk"] = b.vkCode;
        item["label"] = b.label;
        item["x"] = static_cast<double>(b.normX);
        item["y"] = static_cast<double>(b.normY);
        item["repeatCount"] = b.repeatCount;
        item["scriptText"] = b.scriptText;
        item["showKeys"] = b.showKeys;
        arr.push_back(std::move(item));
    }
    root["taps"] = std::move(arr);
    return json::Value(std::move(root));
}

ControlProfile JsonToProfile(const json::Value& obj, const std::string& fallbackName = "Custom") {
    ControlProfile p;
    p.name = obj["name"].asString(fallbackName);
    p.category = obj["category"].asString("general");
    p.builtIn = obj["builtIn"].asBool(false);
    p.dpadEnabled = obj["dpadEnabled"].asBool(false);
    p.dpadX = static_cast<float>(obj["dpadX"].asDouble(0.18));
    p.dpadY = static_cast<float>(obj["dpadY"].asDouble(0.74));
    p.dpadRadius = static_cast<float>(obj["dpadRadius"].asDouble(0.085));
    p.aimZoneX = std::clamp(static_cast<float>(obj["aimZoneX"].asDouble(0.50)), 0.0f, 0.90f);
    p.aimZoneY = std::clamp(static_cast<float>(obj["aimZoneY"].asDouble(0.00)), 0.0f, 0.90f);
    p.aimZoneW = std::clamp(static_cast<float>(obj["aimZoneW"].asDouble(0.50)), 0.08f, 1.0f - p.aimZoneX);
    p.aimZoneH = std::clamp(static_cast<float>(obj["aimZoneH"].asDouble(1.00)), 0.08f, 1.0f - p.aimZoneY);
    if (obj.contains("boundPackages") && obj["boundPackages"].isArray()) {
        for (const auto& el : obj["boundPackages"].asArray()) {
            if (el.isString() && !el.asString().empty()) {
                p.boundPackages.push_back(el.asString());
            }
        }
    }

    if (obj.contains("aim") && obj["aim"].isObject()) {
        const auto& a = obj["aim"];
        p.aim.enabled = a["enabled"].asBool(p.category == "fps");
        p.aim.startStopVk = a["startStopVk"].asInt(VK_XBUTTON2);
        p.aim.startStopLabel = a["startStopLabel"].asString("X button2");
        p.aim.suspendVk = a["suspendVk"].asInt('X');
        p.aim.suspendLabel = a["suspendLabel"].asString("X");
        p.aim.x = std::clamp(static_cast<float>(a["x"].asDouble(0.8331)), 0.005f, 0.995f);
        p.aim.y = std::clamp(static_cast<float>(a["y"].asDouble(0.5185)), 0.005f, 0.995f);
        p.aim.sensX = std::clamp(static_cast<float>(a["sensX"].asDouble(1.30)), 0.05f, 20.0f);
        p.aim.sensY = std::clamp(static_cast<float>(a["sensY"].asDouble(1.70)), 0.05f, 20.0f);
        p.aim.tweaks = a["tweaks"].asInt(808016450);
        p.aim.accel = a["accel"].asBool(false);
        p.aim.crosshair = a["crosshair"].asBool(false);
        p.aim.crosshairStyle = a["crosshairStyle"].asString("Cross");
        p.aim.crosshairSize = std::clamp(a["crosshairSize"].asInt(1), 1, 20);
        p.aim.crosshairOpacity = std::clamp(a["crosshairOpacity"].asInt(100), 5, 100);
        p.aim.crosshairColor = a["crosshairColor"].asString("#FFFFFF");
        p.aim.fireEnabled = a["fireEnabled"].asBool(true);
        p.aim.fireX = std::clamp(static_cast<float>(a["fireX"].asDouble(0.8242)), 0.005f, 0.995f);
        p.aim.fireY = std::clamp(static_cast<float>(a["fireY"].asDouble(0.7898)), 0.005f, 0.995f);
        p.aim.lookAroundEnabled = a["lookAroundEnabled"].asBool(false);
        p.aim.freeLookX = static_cast<float>(a["freeLookX"].asDouble(-1.0));
        p.aim.freeLookY = static_cast<float>(a["freeLookY"].asDouble(-1.0));
        p.aim.freeLookVk = a["freeLookVk"].asInt(0);
        p.aim.freeLookLabel = a["freeLookLabel"].asString("");
        p.aim.showKeys = a["showKeys"].asBool(true);
    }

    if (obj.contains("taps") && obj["taps"].isArray()) {
        uint64_t pid = 20;
        int idx = 0;
        for (const auto& el : obj["taps"].asArray()) {
            KeyTapBinding b;
            b.id = el["id"].asString("node_" + std::to_string(++idx));
            b.kind = el["kind"].asString("tap");
            b.vkCode = el["vk"].asInt(VK_SPACE);
            b.label = el["label"].asString("Key");
            b.normX = std::clamp(static_cast<float>(el["x"].asDouble(0.5)), 0.005f, 0.995f);
            b.normY = std::clamp(static_cast<float>(el["y"].asDouble(0.5)), 0.005f, 0.995f);
            b.repeatCount = std::clamp(el["repeatCount"].asInt(5), 1, 50);
            b.scriptText = el["scriptText"].asString("tap 50 50\nWAIT 50");
            b.showKeys = el["showKeys"].asBool(true);
            b.pointerId = pid++;
            p.taps.push_back(std::move(b));
        }
    }
    return p;
}

} // namespace

InputEngine::InputEngine(ScrcpySession* session, D3D11Renderer* renderer, AdbClient* adb)
    : m_session(session), m_renderer(renderer), m_adb(adb) {
    InitBuiltInProfiles();
    SetScheme("Standard");
}

InputEngine::~InputEngine() {
    m_repeatStop.store(true);
    StopMacroPlayback();
}

ControlProfile InputEngine::MakeDefaultStandardProfile() {
    ControlProfile p;
    p.name = "Standard";
    p.category = "fps";
    p.builtIn = true;
    p.dpadEnabled = true;
    p.dpadX = 0.1677f;
    p.dpadY = 0.7551f;
    p.dpadRadius = 0.0811f;
    p.aimZoneX = 0.50f;
    p.aimZoneY = 0.00f;
    p.aimZoneW = 0.50f;
    p.aimZoneH = 1.00f;
    p.boundPackages = {"com.dts.freefireth", "com.dts.freefiremax"};
    p.aim.enabled = true;
    p.aim.startStopVk = VK_F1;
    p.aim.startStopLabel = "F1";
    p.aim.suspendVk = 'X';
    p.aim.suspendLabel = "X";
    p.aim.x = 0.7765f;
    p.aim.y = 0.5000f;
    p.aim.sensX = 0.30f;
    p.aim.sensY = 0.40f;
    p.aim.fireEnabled = true;
    p.aim.fireX = 0.8179f;
    p.aim.fireY = 0.7486f;
    p.taps = {
        {"ff_1",  "tap", 'H',        "H",           0.8015f, 0.3620f, 5, "", true, 20, false},
        {"ff_2",  "tap", 'G',        "G",           0.8760f, 0.3656f, 5, "", true, 21, false},
        {"ff_3",  "tap", 'F',        "F",           0.9506f, 0.3566f, 5, "", true, 22, false},
        {"ff_4",  "tap", 'F',        "F",           0.7157f, 0.5108f, 5, "", true, 23, false},
        {"ff_5",  "tap", VK_RBUTTON, "Right click", 0.9621f, 0.5405f, 5, "", true, 24, false},
        {"ff_6",  "tap", '2',        "2",           0.8337f, 0.2312f, 5, "", true, 25, false},
        {"ff_7",  "tap", '3',        "3",           0.9002f, 0.2258f, 5, "", true, 26, false},
        {"ff_8",  "tap", '4',        "4",           0.9627f, 0.2348f, 5, "", true, 27, false},
        {"ff_9",  "tap", '6',        "6",           0.0302f, 0.7581f, 5, "", true, 28, false},
        {"ff_10", "tap", 'R',        "R",           0.9123f, 0.1254f, 5, "", true, 29, false},
        {"ff_11", "tap", VK_SHIFT,   "Shift",       0.1673f, 0.4355f, 5, "", true, 30, false},
        {"ff_12", "tap", VK_SPACE,   "Space",       0.9617f, 0.6900f, 5, "", true, 31, false},
        {"ff_13", "tap", 'C',        "C",           0.9375f, 0.8925f, 5, "", true, 32, false},
        {"ff_14", "tap", 'Z',        "Z",           0.8246f, 0.9247f, 5, "", true, 33, false},
        {"ff_15", "tap", 'G',        "G",           0.7137f, 0.6254f, 5, "", true, 34, false},
        {"ff_16", "tap", '5',        "5",           0.0312f, 0.6290f, 5, "", true, 35, false},
        {"ff_17", "tap", VK_TAB,     "Tab",         0.0302f, 0.5036f, 5, "", true, 36, false},
        {"ff_18", "tap", 'M',        "M",           0.0896f, 0.1491f, 5, "", true, 37, false},
        {"ff_19", "tap", 'G',        "G",           0.6274f, 0.5035f, 5, "", true, 38, false},
        {"ff_20", "tap", 'B',        "B",           0.7149f, 0.6626f, 5, "", true, 39, false},
        {"ff_21", "tap", 'T',        "T",           0.1843f, 0.0349f, 5, "", true, 40, false},
        {"ff_22", "tap", 'Y',        "Y",           0.1839f, 0.1088f, 5, "", true, 41, false},
        {"ff_23", "tap", 'G',        "G",           0.7798f, 0.4890f, 5, "", true, 42, false},
    };
    return p;
}

ControlProfile InputEngine::MakeEmptyProfile(const std::string& name) {
    ControlProfile p;
    p.name = name;
    p.category = "general";
    p.builtIn = false;
    p.dpadEnabled = false;
    p.dpadX = 0.18f;
    p.dpadY = 0.74f;
    p.dpadRadius = 0.085f;
    p.aimZoneX = 0.50f;
    p.aimZoneY = 0.00f;
    p.aimZoneW = 0.50f;
    p.aimZoneH = 1.00f;
    p.aim.enabled = false;
    p.taps.clear();
    return p;
}

void InputEngine::InitBuiltInProfiles() {
    m_profiles.clear();
    m_profiles.push_back(MakeDefaultStandardProfile());
}

void InputEngine::ApplyProfileLocked(const ControlProfile& p) {
    m_activeScheme = p.name;
    m_dpadEnabled = p.dpadEnabled;
    m_dpadCenterX = p.dpadX;
    m_dpadCenterY = p.dpadY;
    m_dpadRadius = p.dpadRadius;
    m_aimZoneX = p.aimZoneX;
    m_aimZoneY = p.aimZoneY;
    m_aimZoneW = p.aimZoneW;
    m_aimZoneH = p.aimZoneH;
    m_boundPackages = p.boundPackages;
    m_aimConfig = p.aim;
    m_bindings = p.taps;
}

void InputEngine::SetGameControlsEnabled(bool enabled) {
    m_gameControlsEnabled.store(enabled);
    if (!enabled && m_wasdActive) {
        SendNormalizedTouch(kActionUp, kPointerWasdStick, m_dpadCenterX, m_dpadCenterY);
        m_wasdActive = false;
        std::fill(std::begin(m_wasdState), std::end(m_wasdState), false);
    }
}

void InputEngine::SetScheme(const std::string& schemeName) {
    std::lock_guard<std::mutex> lock(m_bindMutex);
    bool matched = false;
    for (const auto& p : m_profiles) {
        if (p.name == schemeName) {
            ApplyProfileLocked(p);
            matched = true;
            break;
        }
    }
    if (!matched && !m_profiles.empty()) {
        ApplyProfileLocked(m_profiles[0]);
    }
    // Remember the active control scheme across restarts
    SaveProfilesToDisk();
}

void InputEngine::SelectProfileForPackage(const std::string& pkg) {
    std::lock_guard<std::mutex> lock(m_bindMutex);
    if (pkg.empty()) return;
    auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };
    const std::string pkgLow = lower(pkg);
    auto bound = [&](const ControlProfile& p) {
        for (const auto& bp : p.boundPackages) {
            if (lower(bp) == pkgLow) return true;
        }
        return false;
    };
    // Keep the user's chosen scheme if it already applies to this app (or applies to every app)
    for (const auto& p : m_profiles) {
        if (p.name == m_activeScheme && (p.boundPackages.empty() || bound(p))) return;
    }
    for (const auto& p : m_profiles) {
        if (bound(p)) {
            ApplyProfileLocked(p);
            SaveProfilesToDisk();
            return;
        }
    }
}

bool InputEngine::IsProfileActiveForForegroundLocked() const {
    if (m_boundPackages.empty()) return true;
    if (m_activeForegroundPkg.empty()) return false;
    std::string fgLow = m_activeForegroundPkg;
    std::transform(fgLow.begin(), fgLow.end(), fgLow.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const auto& bp : m_boundPackages) {
        std::string bpLow = bp;
        std::transform(bpLow.begin(), bpLow.end(), bpLow.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (fgLow == bpLow) return true;
    }
    return false;
}

bool InputEngine::IsProfileActiveForForeground() const {
    std::lock_guard<std::mutex> lock(m_bindMutex);
    return IsProfileActiveForForegroundLocked();
}

void InputEngine::SetActiveForegroundPackage(const std::string& pkg) {
    bool shouldRelease = false;
    {
        std::lock_guard<std::mutex> lock(m_bindMutex);
        if (m_activeForegroundPkg == pkg) return;
        m_activeForegroundPkg = pkg;
        if (!IsProfileActiveForForegroundLocked()) {
            shouldRelease = true;
            for (auto& b : m_bindings) b.held = false;
        }
    }
    if (shouldRelease) {
        if (m_wasdActive) {
            SendNormalizedTouch(kActionUp, kPointerWasdStick, m_dpadCenterX, m_dpadCenterY);
            m_wasdActive = false;
            std::fill(std::begin(m_wasdState), std::end(m_wasdState), false);
        }
        if (m_mouseAimLocked.load()) {
            SetMouseAimLock(nullptr, false);
        }
    }
}

std::string InputEngine::GetScheme() const {
    std::lock_guard<std::mutex> lock(m_bindMutex);
    return m_activeScheme;
}

std::string InputEngine::GetCategory() const {
    std::lock_guard<std::mutex> lock(m_bindMutex);
    for (const auto& p : m_profiles) {
        if (p.name == m_activeScheme) return p.category;
    }
    return "general";
}

void InputEngine::SetCategory(const std::string& category) {
    std::lock_guard<std::mutex> lock(m_bindMutex);
    std::string cat = (category == "fps") ? "fps" : "general";
    for (auto& p : m_profiles) {
        if (p.name == m_activeScheme) {
            p.category = cat;
            if (cat == "fps") {
                p.aim.enabled = true;
                m_aimConfig.enabled = true;
            }
            break;
        }
    }
    SaveProfilesToDisk();
}

void InputEngine::SetSensitivity(float sx, float sy) {
    std::lock_guard<std::mutex> lock(m_bindMutex);
    m_aimConfig.sensX = std::clamp(sx, 0.05f, 20.0f);
    m_aimConfig.sensY = std::clamp(sy, 0.05f, 20.0f);
    for (auto& p : m_profiles) {
        if (p.name == m_activeScheme) {
            p.aim.sensX = m_aimConfig.sensX;
            p.aim.sensY = m_aimConfig.sensY;
            break;
        }
    }
    SaveProfilesToDisk();
}

bool InputEngine::IsAimEnabled() const {
    std::lock_guard<std::mutex> lock(m_bindMutex);
    return m_aimConfig.enabled;
}

void InputEngine::GetOverlaySnapshot(bool& dpadEnabled, float& dpadX, float& dpadY,
                                     AimPanShootConfig& outAim, std::vector<KeyTapBinding>& outTaps) const {
    std::lock_guard<std::mutex> lock(m_bindMutex);
    dpadEnabled = m_dpadEnabled;
    dpadX = m_dpadCenterX;
    dpadY = m_dpadCenterY;
    outAim = m_aimConfig;
    outTaps = m_bindings;
}

void InputEngine::LoadProfilesFromDisk(const std::wstring& path) {
    m_profilesFilePath = path;
    std::ifstream ifs(path);
    if (!ifs.is_open()) return;
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    auto parsed = json::parse(content);
    if (!parsed.isObject()) return;

    // Upgrade legacy profiles cleanly to v4 (new Default keymap)
    if (parsed["schemaVersion"].asInt(1) < 4) {
        SaveProfilesToDisk();
        return;
    }

    std::lock_guard<std::mutex> lock(m_bindMutex);
    if (parsed.contains("profiles") && parsed["profiles"].isArray() && !parsed["profiles"].asArray().empty()) {
        m_profiles.clear();
        for (const auto& el : parsed["profiles"].asArray()) {
            m_profiles.push_back(JsonToProfile(el));
        }
    }
    std::string target = parsed["active"].asString("Standard");
    bool matched = false;
    for (const auto& p : m_profiles) {
        if (p.name == target) {
            ApplyProfileLocked(p);
            matched = true;
            break;
        }
    }
    if (!matched && !m_profiles.empty()) {
        ApplyProfileLocked(m_profiles[0]);
    }
}

void InputEngine::SaveProfilesToDisk() const {
    if (m_profilesFilePath.empty()) return;
    json::Object root;
    root["schemaVersion"] = 4;
    root["active"] = m_activeScheme;
    json::Array arr;
    for (const auto& p : m_profiles) {
        arr.push_back(ProfileToJson(p));
    }
    root["profiles"] = std::move(arr);
    std::ofstream ofs(m_profilesFilePath, std::ios::trunc);
    if (ofs.is_open()) {
        ofs << json::stringify(json::Value(std::move(root)));
    }
}

json::Value InputEngine::ExportBindingsJson() const {
    std::lock_guard<std::mutex> lock(m_bindMutex);
    for (const auto& p : m_profiles) {
        if (p.name == m_activeScheme) {
            return ProfileToJson(p);
        }
    }
    ControlProfile fallback;
    fallback.name = m_activeScheme;
    fallback.dpadEnabled = m_dpadEnabled;
    fallback.dpadX = m_dpadCenterX;
    fallback.dpadY = m_dpadCenterY;
    fallback.dpadRadius = m_dpadRadius;
    fallback.aimZoneX = m_aimZoneX;
    fallback.aimZoneY = m_aimZoneY;
    fallback.aimZoneW = m_aimZoneW;
    fallback.aimZoneH = m_aimZoneH;
    fallback.boundPackages = m_boundPackages;
    fallback.aim = m_aimConfig;
    fallback.taps = m_bindings;
    return ProfileToJson(fallback);
}

json::Value InputEngine::ExportProfilesJson() const {
    std::lock_guard<std::mutex> lock(m_bindMutex);
    json::Array arr;
    for (const auto& p : m_profiles) {
        arr.push_back(ProfileToJson(p));
    }
    return json::Value(std::move(arr));
}

void InputEngine::ImportBindingsJson(const json::Value& obj) {
    {
        std::lock_guard<std::mutex> lock(m_bindMutex);
        ControlProfile parsed = JsonToProfile(obj, m_activeScheme);
        ApplyProfileLocked(parsed);
        for (auto& p : m_profiles) {
            if (p.name == m_activeScheme) {
                bool wasBuiltIn = p.builtIn;
                std::string keepName = p.name;
                p = parsed;
                p.name = keepName;
                p.builtIn = wasBuiltIn;
                break;
            }
        }
        SaveProfilesToDisk();
    }
}

bool InputEngine::ImportProfileJson(const json::Value& profileObj) {
    if (!profileObj.isObject()) return false;
    std::lock_guard<std::mutex> lock(m_bindMutex);
    ControlProfile p = JsonToProfile(profileObj, "Imported");
    p.builtIn = false;
    bool replaced = false;
    for (auto& existing : m_profiles) {
        if (existing.name == p.name) {
            existing = p;
            replaced = true;
            break;
        }
    }
    if (!replaced) m_profiles.push_back(p);
    ApplyProfileLocked(p);
    SaveProfilesToDisk();
    return true;
}

bool InputEngine::CreateProfile(const std::string& name, const std::string& category) {
    if (name.empty()) return false;
    std::lock_guard<std::mutex> lock(m_bindMutex);
    for (const auto& p : m_profiles) {
        if (p.name == name) return false;
    }
    ControlProfile p = MakeEmptyProfile(name);
    p.category = (category == "fps") ? "fps" : "general";
    if (!m_activeForegroundPkg.empty()) {
        p.boundPackages.push_back(m_activeForegroundPkg);
    }
    m_profiles.push_back(p);
    ApplyProfileLocked(p);
    SaveProfilesToDisk();
    return true;
}

bool InputEngine::RenameProfile(const std::string& oldName, const std::string& newName) {
    if (oldName.empty() || newName.empty() || oldName == newName) return false;
    std::lock_guard<std::mutex> lock(m_bindMutex);
    for (const auto& p : m_profiles) {
        if (p.name == newName) return false;
    }
    for (auto& p : m_profiles) {
        if (p.name == oldName && !p.builtIn) {
            p.name = newName;
            if (m_activeScheme == oldName) m_activeScheme = newName;
            SaveProfilesToDisk();
            return true;
        }
    }
    return false;
}

bool InputEngine::DuplicateProfile(const std::string& srcName, const std::string& newName) {
    if (srcName.empty() || newName.empty()) return false;
    std::lock_guard<std::mutex> lock(m_bindMutex);
    for (const auto& p : m_profiles) {
        if (p.name == newName) return false;
    }
    for (const auto& p : m_profiles) {
        if (p.name == srcName) {
            ControlProfile copy = p;
            copy.name = newName;
            copy.builtIn = false;
            m_profiles.push_back(copy);
            m_activeScheme = copy.name;
            m_dpadEnabled = copy.dpadEnabled;
            m_dpadCenterX = copy.dpadX;
            m_dpadCenterY = copy.dpadY;
            m_dpadRadius = copy.dpadRadius;
            m_aimConfig = copy.aim;
            m_bindings = copy.taps;
            SaveProfilesToDisk();
            return true;
        }
    }
    return false;
}

bool InputEngine::DeleteProfile(const std::string& name) {
    std::lock_guard<std::mutex> lock(m_bindMutex);
    for (auto it = m_profiles.begin(); it != m_profiles.end(); ++it) {
        if (it->name == name && !it->builtIn) {
            m_profiles.erase(it);
            if (m_activeScheme == name && !m_profiles.empty()) {
                const auto& p = m_profiles[0];
                m_activeScheme = p.name;
                m_dpadEnabled = p.dpadEnabled;
                m_dpadCenterX = p.dpadX;
                m_dpadCenterY = p.dpadY;
                m_dpadRadius = p.dpadRadius;
                m_aimConfig = p.aim;
                m_bindings = p.taps;
            }
            SaveProfilesToDisk();
            return true;
        }
    }
    return false;
}

void InputEngine::ResetActiveProfile() {
    std::lock_guard<std::mutex> lock(m_bindMutex);
    ControlProfile fresh = (m_activeScheme == "Standard")
        ? MakeDefaultStandardProfile()
        : MakeEmptyProfile(m_activeScheme);

    for (auto& p : m_profiles) {
        if (p.name == m_activeScheme) {
            bool b = p.builtIn;
            p = fresh;
            p.builtIn = b;
            break;
        }
    }
    ApplyProfileLocked(fresh);
    SaveProfilesToDisk();
}

void InputEngine::ResetAllProfilesToDefault() {
    {
        std::lock_guard<std::mutex> lock(m_bindMutex);
        InitBuiltInProfiles();
    }
    SetScheme("Standard");
    SaveProfilesToDisk();
}

void InputEngine::SendNormalizedTouch(uint8_t action, uint64_t pointerId, float normX, float normY) {
    if (!m_session || !m_session->IsConnected()) return;
    int32_t sw = m_session->GetScreenWidth();
    int32_t sh = m_session->GetScreenHeight();
    int32_t px = static_cast<int32_t>(std::clamp(normX, 0.0f, 1.0f) * sw);
    int32_t py = static_cast<int32_t>(std::clamp(normY, 0.0f, 1.0f) * sh);
    uint16_t pressure = (action == kActionUp) ? 0 : 0xFFFF;
    m_session->SendTouchEvent(action, pointerId, px, py, pressure);
    RecordStep("touch", action, normX, normY, 0);
}

void InputEngine::ExecuteScriptText(const std::string& scriptText) {
    if (scriptText.empty()) return;
    std::thread([this, scriptText]() {
        std::vector<std::string> lines;
        {
            std::istringstream iss(scriptText);
            std::string l;
            while (std::getline(iss, l)) lines.push_back(l);
        }
        int loops = 1;
        size_t startIdx = 0;
        for (size_t i = 0; i < lines.size(); ++i) {
            std::istringstream ls(lines[i]);
            std::string cmd;
            if (ls >> cmd) {
                for (char& c : cmd) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (cmd == "loop") {
                    int n = 1;
                    if (ls >> n) loops = std::clamp(n, 1, 50);
                    startIdx = i + 1;
                    break;
                }
            }
        }
        uint64_t ptrId = 48;
        for (int iter = 0; iter < loops && !m_repeatStop.load(); ++iter) {
            for (size_t i = startIdx; i < lines.size() && !m_repeatStop.load(); ++i) {
                const std::string& line = lines[i];
                if (line.empty()) continue;
                std::istringstream ls(line);
                std::string cmd;
                if (!(ls >> cmd)) continue;
                for (char& c : cmd) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (cmd == "end") break;
                if (cmd == "tap") {
                    float px = 50.0f, py = 50.0f;
                    if (ls >> px >> py) {
                        float nx = std::clamp(px > 1.0f ? (px / 100.0f) : px, 0.0f, 1.0f);
                        float ny = std::clamp(py > 1.0f ? (py / 100.0f) : py, 0.0f, 1.0f);
                        SendNormalizedTouch(kActionDown, ptrId, nx, ny);
                        Sleep(25);
                        SendNormalizedTouch(kActionUp, ptrId, nx, ny);
                    }
                } else if (cmd == "swipe") {
                    float x1 = 50.0f, y1 = 50.0f, x2 = 50.0f, y2 = 30.0f;
                    int durMs = 180;
                    if (ls >> x1 >> y1 >> x2 >> y2) {
                        ls >> durMs;
                        durMs = std::clamp(durMs, 20, 3000);
                        auto norm = [](float v) { return std::clamp(v > 1.0f ? (v / 100.0f) : v, 0.0f, 1.0f); };
                        float nx1 = norm(x1), ny1 = norm(y1), nx2 = norm(x2), ny2 = norm(y2);
                        int steps = std::max(4, durMs / 15);
                        SendNormalizedTouch(kActionDown, ptrId, nx1, ny1);
                        for (int s = 1; s <= steps && !m_repeatStop.load(); ++s) {
                            float t = static_cast<float>(s) / static_cast<float>(steps);
                            SendNormalizedTouch(kActionMove, ptrId, nx1 + (nx2 - nx1) * t, ny1 + (ny2 - ny1) * t);
                            Sleep(static_cast<DWORD>(durMs / steps));
                        }
                        SendNormalizedTouch(kActionUp, ptrId, nx2, ny2);
                    }
                } else if (cmd == "wait") {
                    int ms = 50;
                    if (ls >> ms) {
                        Sleep(static_cast<DWORD>(std::clamp(ms, 1, 10000)));
                    }
                }
            }
        }
    }).detach();
}

static int64_t NowQpcMs() {
    static LARGE_INTEGER s_freq = []() {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return (now.QuadPart * 1000LL) / std::max<LONGLONG>(1, s_freq.QuadPart);
}

static void GetSafeAimAnchorPx(const AimPanShootConfig& cfg, int32_t sw, int32_t sh, float& outX, float& outY) {
    float nx = (cfg.x >= 0.55f && cfg.x <= 0.80f) ? cfg.x : 0.65f;
    float ny = (cfg.y >= 0.30f && cfg.y <= 0.70f) ? cfg.y : 0.50f;
    outX = nx * static_cast<float>(std::max<int32_t>(1, sw));
    outY = ny * static_cast<float>(std::max<int32_t>(1, sh));
}

void InputEngine::SetMouseAimLock(HWND viewportHwnd, bool locked) {
    if (m_mouseAimLocked.load() == locked) return;
    m_mouseAimLocked.store(locked);
    if (locked && viewportHwnd) {
        HWND rootHwnd = GetAncestor(viewportHwnd, GA_ROOT);
        if (rootHwnd) {
            SetForegroundWindow(rootHwnd);
            SetFocus(rootHwnd);
        }
        RECT rc{};
        GetClientRect(viewportHwnd, &rc);
        POINT tl{rc.left, rc.top}, br{rc.right, rc.bottom};
        ClientToScreen(viewportHwnd, &tl);
        ClientToScreen(viewportHwnd, &br);
        SetCursorPos((tl.x + br.x) / 2, (tl.y + br.y) / 2);
        RECT clip{tl.x + 8, tl.y + 8, br.x - 8, br.y - 8};
        ClipCursor(&clip);
        while (ShowCursor(FALSE) >= 0) {}

        int32_t sw = (m_session && m_session->GetScreenWidth() > 0) ? m_session->GetScreenWidth() : 1920;
        int32_t sh = (m_session && m_session->GetScreenHeight() > 0) ? m_session->GetScreenHeight() : 856;
        GetSafeAimAnchorPx(m_aimConfig, sw, sh, m_aimPxX, m_aimPxY);
        m_aimLastSendQpc = NowQpcMs();
        m_aimPendingDx = 0.0f;
        m_aimPendingDy = 0.0f;
        if (m_session && m_session->IsConnected()) {
            m_session->SendTouchEvent(kActionDown, kPointerMouseAim,
                static_cast<int32_t>(std::lround(m_aimPxX)),
                static_cast<int32_t>(std::lround(m_aimPxY)), 0xFFFF);
        }
        m_aimTouchActive = true;
    } else {
        ClipCursor(nullptr);
        while (ShowCursor(TRUE) < 0) {}
        if (m_leftMouseDown) {
            ReleaseCapture();
            if (m_session && m_session->IsConnected()) {
                if (m_aimConfig.fireX >= 0.50f) {
                    m_session->SendTouchEvent(kActionUp, kPointerFireTap,
                        static_cast<int32_t>(std::lround(m_aimPxX)),
                        static_cast<int32_t>(std::lround(m_aimPxY)), 0);
                } else {
                    SendNormalizedTouch(kActionUp, kPointerFireTap, m_aimConfig.fireX, m_aimConfig.fireY);
                }
            }
            m_leftMouseDown = false;
        }
        if (m_aimTouchActive) {
            if (m_session && m_session->IsConnected()) {
                m_session->SendTouchEvent(kActionUp, kPointerMouseAim,
                    static_cast<int32_t>(std::lround(m_aimPxX)),
                    static_cast<int32_t>(std::lround(m_aimPxY)), 0);
            }
            m_aimTouchActive = false;
            m_aimPendingDx = 0.0f;
            m_aimPendingDy = 0.0f;
        }
    }
}

void InputEngine::OnMouseDown(HWND viewportHwnd, int x, int y, bool rightButton) {
    if (rightButton) {
        OnMouseButtonDown(viewportHwnd, x, y, VK_RBUTTON);
        return;
    }

    if (m_mouseAimLocked.load() && m_aimConfig.fireEnabled) {
        m_leftMouseDown = true;
        if (m_aimConfig.fireX >= 0.50f) {
            // Right Fire button steals camera focus in Free Fire: cleanly hand off to kPointerFireTap
            if (m_aimTouchActive && m_session && m_session->IsConnected()) {
                m_session->SendTouchEvent(kActionUp, kPointerMouseAim,
                    static_cast<int32_t>(std::lround(m_aimPxX)),
                    static_cast<int32_t>(std::lround(m_aimPxY)), 0);
                m_aimTouchActive = false;
            }
            int32_t sw = (m_session && m_session->GetScreenWidth() > 0) ? m_session->GetScreenWidth() : 1920;
            int32_t sh = (m_session && m_session->GetScreenHeight() > 0) ? m_session->GetScreenHeight() : 856;
            m_aimPxX = m_aimConfig.fireX * static_cast<float>(sw);
            m_aimPxY = m_aimConfig.fireY * static_cast<float>(sh);
            m_aimPendingDx = 0.0f;
            m_aimPendingDy = 0.0f;
            m_aimLastSendQpc = NowQpcMs();
            if (m_session && m_session->IsConnected()) {
                m_session->SendTouchEvent(kActionDown, kPointerFireTap,
                    static_cast<int32_t>(std::lround(m_aimPxX)),
                    static_cast<int32_t>(std::lround(m_aimPxY)), 0xFFFF);
            }
        } else {
            // Left Fire button: keep kPointerFireTap strictly stationary while kPointerMouseAim drags
            SendNormalizedTouch(kActionDown, kPointerFireTap, m_aimConfig.fireX, m_aimConfig.fireY);
        }
        return;
    }

    float nx = 0.5f, ny = 0.5f;
    if (m_renderer && m_renderer->MapPointToVideo(x, y, nx, ny)) {
        SetCapture(viewportHwnd);
        m_leftMouseDown = true;
        SendNormalizedTouch(kActionDown, kPointerMousePrimary, nx, ny);
    }
}

void InputEngine::OnMouseButtonDown(HWND viewportHwnd, int /*x*/, int /*y*/, UINT vkButton) {
    if (m_gameControlsEnabled.load() && IsProfileActiveForForeground()) {
        bool toggleAim = false;
        bool hasBinding = false;
        {
            std::lock_guard<std::mutex> lock(m_bindMutex);
            if (m_aimConfig.enabled && static_cast<UINT>(m_aimConfig.startStopVk) == vkButton) {
                toggleAim = true;
            }
            for (auto& b : m_bindings) {
                if (static_cast<UINT>(b.vkCode) == vkButton) {
                    hasBinding = true;
                    if (!b.held) {
                        b.held = true;
                        if (b.kind == "script") {
                            ExecuteScriptText(b.scriptText);
                        } else {
                            SendNormalizedTouch(kActionDown, b.pointerId, b.normX, b.normY);
                        }
                    }
                    break;
                }
            }
        }
        if (toggleAim) {
            SetMouseAimLock(viewportHwnd, !m_mouseAimLocked.load());
            return;
        }
        if (hasBinding) return;
    }
    if (vkButton == VK_RBUTTON) {
        TriggerAndroidBack();
    }
}

void InputEngine::OnMouseButtonUp(HWND /*viewportHwnd*/, int /*x*/, int /*y*/, UINT vkButton) {
    std::lock_guard<std::mutex> lock(m_bindMutex);
    for (auto& b : m_bindings) {
        if (static_cast<UINT>(b.vkCode) == vkButton) {
            if (b.held) {
                b.held = false;
                if (b.kind != "script") {
                    SendNormalizedTouch(kActionUp, b.pointerId, b.normX, b.normY);
                }
            }
        }
    }
}

void InputEngine::OnMouseMove(HWND /*viewportHwnd*/, int x, int y) {
    if (m_mouseAimLocked.load() || !m_leftMouseDown || !m_renderer) return;
    float nx = 0.5f, ny = 0.5f;
    m_renderer->MapPointToVideo(x, y, nx, ny);
    SendNormalizedTouch(kActionMove, kPointerMousePrimary, nx, ny);
}

void InputEngine::OnMouseUp(HWND viewportHwnd, int x, int y, bool rightButton) {
    if (rightButton) {
        OnMouseButtonUp(viewportHwnd, x, y, VK_RBUTTON);
        return;
    }
    if (m_mouseAimLocked.load()) {
        if (m_leftMouseDown) {
            m_leftMouseDown = false;
            if (m_aimConfig.fireX >= 0.50f) {
                if (m_session && m_session->IsConnected()) {
                    m_session->SendTouchEvent(kActionUp, kPointerFireTap,
                        static_cast<int32_t>(std::lround(m_aimPxX)),
                        static_cast<int32_t>(std::lround(m_aimPxY)), 0);
                }
                int32_t sw = (m_session && m_session->GetScreenWidth() > 0) ? m_session->GetScreenWidth() : 1920;
                int32_t sh = (m_session && m_session->GetScreenHeight() > 0) ? m_session->GetScreenHeight() : 856;
                GetSafeAimAnchorPx(m_aimConfig, sw, sh, m_aimPxX, m_aimPxY);
                m_aimPendingDx = 0.0f;
                m_aimPendingDy = 0.0f;
                m_aimLastSendQpc = NowQpcMs();
                if (m_session && m_session->IsConnected()) {
                    m_session->SendTouchEvent(kActionDown, kPointerMouseAim,
                        static_cast<int32_t>(std::lround(m_aimPxX)),
                        static_cast<int32_t>(std::lround(m_aimPxY)), 0xFFFF);
                }
                m_aimTouchActive = true;
            } else {
                SendNormalizedTouch(kActionUp, kPointerFireTap, m_aimConfig.fireX, m_aimConfig.fireY);
            }
        }
        return;
    }
    if (!m_leftMouseDown) return;
    ReleaseCapture();
    m_leftMouseDown = false;
    float nx = 0.5f, ny = 0.5f;
    if (m_renderer) m_renderer->MapPointToVideo(x, y, nx, ny);
    SendNormalizedTouch(kActionUp, kPointerMousePrimary, nx, ny);
}

void InputEngine::OnMouseWheel(int x, int y, int wheelDelta) {
    if (!m_session || !m_session->IsConnected() || !m_renderer) return;
    float nx = 0.5f, ny = 0.5f;
    m_renderer->MapPointToVideo(x, y, nx, ny);
    int32_t px = static_cast<int32_t>(nx * m_session->GetScreenWidth());
    int32_t py = static_cast<int32_t>(ny * m_session->GetScreenHeight());
    int16_t vScroll = static_cast<int16_t>((wheelDelta / WHEEL_DELTA) * 2048);
    m_session->SendScrollEvent(px, py, 0, vScroll);
}

void InputEngine::OnRawMouseDelta(HWND /*viewportHwnd*/, LONG dx, LONG dy) {
    if (!m_mouseAimLocked.load()) return;
    if (dx == 0 && dy == 0) return;

    bool useFirePointer = (m_leftMouseDown && m_aimConfig.fireEnabled && m_aimConfig.fireX >= 0.50f);
    if (!useFirePointer && !m_aimTouchActive) return;
    if (!m_session || !m_session->IsConnected()) return;

    int32_t sw = m_session->GetScreenWidth() > 0 ? m_session->GetScreenWidth() : 1920;
    int32_t sh = m_session->GetScreenHeight() > 0 ? m_session->GetScreenHeight() : 856;

    constexpr float kBaseSens = 0.00072f;
    float fdx = static_cast<float>(dx);
    float fdy = static_cast<float>(dy);
    if (m_aimConfig.accel) {
        float mag = std::sqrt(fdx * fdx + fdy * fdy);
        float boost = 1.0f + std::min(1.5f, mag * 0.025f);
        fdx *= boost;
        fdy *= boost;
    }
    float stepPxX = fdx * kBaseSens * m_aimConfig.sensX * static_cast<float>(sw);
    float stepPxY = fdy * kBaseSens * m_aimConfig.sensY * static_cast<float>(sh);

    int64_t nowMs = NowQpcMs();
    m_aimPendingDx += stepPxX;
    m_aimPendingDy += stepPxY;

    // Coalesce sub-millisecond USB bursts while preserving up to 1000 Hz (1 ms) linear aim polling
    if ((nowMs - m_aimLastSendQpc) < 1 &&
        std::abs(m_aimPendingDx) < 8.0f &&
        std::abs(m_aimPendingDy) < 8.0f) {
        return;
    }

    m_aimPxX += m_aimPendingDx;
    m_aimPxY += m_aimPendingDy;
    m_aimPendingDx = 0.0f;
    m_aimPendingDy = 0.0f;
    m_aimLastSendQpc = nowMs;

    uint64_t activePid = useFirePointer ? kPointerFireTap : kPointerMouseAim;

    // Massive safety recenter only if pointer ever drifts past +/- 15000 px
    if (std::abs(m_aimPxX) > 15000.0f || std::abs(m_aimPxY) > 15000.0f) {
        m_session->SendTouchEvent(kActionUp, activePid,
            static_cast<int32_t>(std::lround(m_aimPxX)),
            static_cast<int32_t>(std::lround(m_aimPxY)), 0);
        if (useFirePointer) {
            m_aimPxX = m_aimConfig.fireX * static_cast<float>(sw);
            m_aimPxY = m_aimConfig.fireY * static_cast<float>(sh);
        } else {
            GetSafeAimAnchorPx(m_aimConfig, sw, sh, m_aimPxX, m_aimPxY);
        }
        m_session->SendTouchEvent(kActionDown, activePid,
            static_cast<int32_t>(std::lround(m_aimPxX)),
            static_cast<int32_t>(std::lround(m_aimPxY)), 0xFFFF);
        return;
    }

    m_session->SendTouchEvent(kActionMove, activePid,
        static_cast<int32_t>(std::lround(m_aimPxX)),
        static_cast<int32_t>(std::lround(m_aimPxY)), 0xFFFF);
}

void InputEngine::UpdateWasdJoystick() {
    float vx = 0.0f;
    float vy = 0.0f;
    if (m_wasdState[0]) vy -= 1.0f; // W
    if (m_wasdState[2]) vy += 1.0f; // S
    if (m_wasdState[1]) vx -= 1.0f; // A
    if (m_wasdState[3]) vx += 1.0f; // D

    bool anyPressed = (vx != 0.0f || vy != 0.0f);
    if (!anyPressed) {
        if (m_wasdActive) {
            SendNormalizedTouch(kActionUp, kPointerWasdStick, m_dpadCenterX, m_dpadCenterY);
            m_wasdActive = false;
        }
        return;
    }

    float len = std::sqrt(vx * vx + vy * vy);
    vx /= len;
    vy /= len;
    float tx = std::clamp(m_dpadCenterX + vx * m_dpadRadius, 0.01f, 0.99f);
    float ty = std::clamp(m_dpadCenterY + vy * m_dpadRadius, 0.01f, 0.99f);

    if (!m_wasdActive) {
        SendNormalizedTouch(kActionDown, kPointerWasdStick, m_dpadCenterX, m_dpadCenterY);
        m_wasdActive = true;
    }
    SendNormalizedTouch(kActionMove, kPointerWasdStick, tx, ty);
}

bool InputEngine::OnKeyDown(HWND viewportHwnd, UINT vk, bool isRepeat) {
    if (m_gameControlsEnabled.load() && IsProfileActiveForForeground()) {
        if (!isRepeat && m_aimConfig.enabled &&
            (vk == VK_F1 || (m_aimConfig.startStopVk > 0 && static_cast<UINT>(m_aimConfig.startStopVk) == vk))) {
            SetMouseAimLock(viewportHwnd, !m_mouseAimLocked.load());
            return true;
        }
        if (!isRepeat && m_aimConfig.enabled && m_aimConfig.suspendVk > 0 &&
            static_cast<UINT>(m_aimConfig.suspendVk) == vk && m_mouseAimLocked.load()) {
            m_aimSuspendedByKey = true;
            SetMouseAimLock(viewportHwnd, false);
            return true;
        }

        if (m_dpadEnabled) {
            int wasdIdx = -1;
            if (vk == 'W') wasdIdx = 0;
            else if (vk == 'A') wasdIdx = 1;
            else if (vk == 'S') wasdIdx = 2;
            else if (vk == 'D') wasdIdx = 3;

            if (wasdIdx >= 0) {
                if (!m_wasdState[wasdIdx]) {
                    m_wasdState[wasdIdx] = true;
                    UpdateWasdJoystick();
                }
                return true;
            }
        }

        bool matched = false;
        std::lock_guard<std::mutex> lock(m_bindMutex);
        for (auto& b : m_bindings) {
            if (static_cast<UINT>(b.vkCode) == vk) {
                matched = true;
                if (!b.held) {
                    b.held = true;
                    if (b.kind == "script") {
                        ExecuteScriptText(b.scriptText);
                    } else if (b.kind == "repeat") {
                        float nx = b.normX, ny = b.normY;
                        int reps = std::clamp(b.repeatCount, 1, 20);
                        uint64_t pid = b.pointerId;
                        std::thread([this, nx, ny, reps, pid]() {
                            for (int i = 0; i < reps && !m_repeatStop.load(); ++i) {
                                SendNormalizedTouch(kActionDown, pid, nx, ny);
                                Sleep(18);
                                SendNormalizedTouch(kActionUp, pid, nx, ny);
                                Sleep(28);
                            }
                        }).detach();
                    } else {
                        SendNormalizedTouch(kActionDown, b.pointerId, b.normX, b.normY);
                    }
                }
            }
        }
        if (matched) return true;
    }

    int akc = MapWinVkToAndroidKeycode(vk);
    if (akc > 0 && m_session && m_session->IsConnected()) {
        m_session->SendKeycodeEvent(kActionDown, akc, isRepeat ? 1 : 0, 0);
        if (!isRepeat) RecordStep("key", kActionDown, 0.0f, 0.0f, akc);
        return true;
    }
    return false;
}

bool InputEngine::OnKeyUp(HWND viewportHwnd, UINT vk) {
    if (m_gameControlsEnabled.load()) {
        if (m_aimSuspendedByKey && m_aimConfig.suspendVk > 0 &&
            static_cast<UINT>(m_aimConfig.suspendVk) == vk) {
            m_aimSuspendedByKey = false;
            SetMouseAimLock(viewportHwnd, true);
            return true;
        }

        if (m_dpadEnabled) {
            int wasdIdx = -1;
            if (vk == 'W') wasdIdx = 0;
            else if (vk == 'A') wasdIdx = 1;
            else if (vk == 'S') wasdIdx = 2;
            else if (vk == 'D') wasdIdx = 3;

            if (wasdIdx >= 0) {
                if (m_wasdState[wasdIdx]) {
                    m_wasdState[wasdIdx] = false;
                    UpdateWasdJoystick();
                }
                return true;
            }
        }

        bool matched = false;
        std::lock_guard<std::mutex> lock(m_bindMutex);
        for (auto& b : m_bindings) {
            if (static_cast<UINT>(b.vkCode) == vk) {
                matched = true;
                if (b.held) {
                    b.held = false;
                    if (b.kind != "script" && b.kind != "repeat") {
                        SendNormalizedTouch(kActionUp, b.pointerId, b.normX, b.normY);
                    }
                }
            }
        }
        if (matched) return true;
    }

    int akc = MapWinVkToAndroidKeycode(vk);
    if (akc > 0 && m_session && m_session->IsConnected()) {
        m_session->SendKeycodeEvent(kActionUp, akc, 0, 0);
        RecordStep("key", kActionUp, 0.0f, 0.0f, akc);
        return true;
    }
    return false;
}

void InputEngine::PollGamepad() {
    // Keyboard & Mouse gaming focus exclusively
}

void InputEngine::TriggerAndroidBack() {
    if (m_session && m_session->IsConnected()) {
        m_session->SendBackOrScreenOn();
        RecordStep("key", kActionDown, 0.0f, 0.0f, 4);
        RecordStep("key", kActionUp, 0.0f, 0.0f, 4);
    } else if (m_adb) {
        auto devs = m_adb->ListDevices();
        if (!devs.empty()) m_adb->SendAndroidKeyEvent(devs[0].serial, 4);
    }
}

void InputEngine::TriggerAndroidHome() {
    if (m_session && m_session->IsConnected()) {
        m_session->SendKeycodeEvent(kActionDown, 3);
        m_session->SendKeycodeEvent(kActionUp, 3);
        RecordStep("key", kActionDown, 0.0f, 0.0f, 3);
        RecordStep("key", kActionUp, 0.0f, 0.0f, 3);
    } else if (m_adb) {
        auto devs = m_adb->ListDevices();
        if (!devs.empty()) m_adb->SendAndroidKeyEvent(devs[0].serial, 3);
    }
}

void InputEngine::TriggerAndroidRecents() {
    if (m_session && m_session->IsConnected()) {
        m_session->SendKeycodeEvent(kActionDown, 187);
        m_session->SendKeycodeEvent(kActionUp, 187);
        RecordStep("key", kActionDown, 0.0f, 0.0f, 187);
        RecordStep("key", kActionUp, 0.0f, 0.0f, 187);
    } else if (m_adb) {
        auto devs = m_adb->ListDevices();
        if (!devs.empty()) m_adb->SendAndroidKeyEvent(devs[0].serial, 187);
    }
}

void InputEngine::AppendMacroLog(const std::string& entry) {
    m_macroLogs.insert(m_macroLogs.begin(), CurrentTimestampStr() + " - " + entry);
    if (m_macroLogs.size() > 40) m_macroLogs.resize(40);
}

void InputEngine::RecordStep(const std::string& kind, int action, float normX, float normY, int keycode) {
    if (!m_recordingMacro.load()) return;
    std::lock_guard<std::mutex> lock(m_macroMutex);
    ULONGLONG now = GetTickCount64();
    uint32_t delay = static_cast<uint32_t>(std::min<ULONGLONG>(now - m_lastMacroStepTick, 60000ULL));
    m_lastMacroStepTick = now;
    m_recordedSteps.push_back(MacroStep{delay, kind, action, normX, normY, keycode});
}

size_t InputEngine::GetRecordedStepCount() const {
    std::lock_guard<std::mutex> lock(m_macroMutex);
    return m_recordedSteps.size();
}

void InputEngine::StartMacroRecording() {
    std::lock_guard<std::mutex> lock(m_macroMutex);
    m_recordedSteps.clear();
    m_lastMacroStepTick = GetTickCount64();
    m_recordingMacro.store(true);
    AppendMacroLog("Started macro recording");
}

MacroDefinition InputEngine::StopMacroRecording(const std::string& customName) {
    m_recordingMacro.store(false);
    std::lock_guard<std::mutex> lock(m_macroMutex);
    MacroDefinition def;
    def.id = "macro_" + std::to_string(GetTickCount64());
    def.name = customName.empty() ? ("Macro " + std::to_string(m_macros.size() + 1)) : customName;
    def.createdAt = CurrentTimestampStr();
    def.steps = std::move(m_recordedSteps);
    m_recordedSteps.clear();
    m_macros.push_back(def);
    AppendMacroLog("Saved macro '" + def.name + "' (" + std::to_string(def.steps.size()) + " steps)");
    if (!m_macrosFilePath.empty()) {
        SaveMacrosToDisk(m_macrosFilePath);
    }
    return def;
}

bool InputEngine::PlayMacroById(const std::string& id) {
    StopMacroPlayback();
    MacroDefinition target;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(m_macroMutex);
        for (auto& m : m_macros) {
            if (m.id == id) {
                m.lastRunAt = CurrentTimestampStr();
                target = m;
                found = true;
                AppendMacroLog("Played macro '" + m.name + "'");
                break;
            }
        }
        if (found && !m_macrosFilePath.empty()) {
            SaveMacrosToDisk(m_macrosFilePath);
        }
    }
    if (!found) return false;

    m_playingMacro.store(true);
    m_macroThread = std::thread([this, target]() {
        for (const auto& step : target.steps) {
            uint32_t waited = 0;
            while (waited < step.delayMs && m_playingMacro.load()) {
                uint32_t chunk = std::min<uint32_t>(step.delayMs - waited, 20u);
                Sleep(chunk);
                waited += chunk;
            }
            if (!m_playingMacro.load()) break;

            if (step.kind == "touch" && m_session && m_session->IsConnected()) {
                int32_t px = static_cast<int32_t>(step.normX * m_session->GetScreenWidth());
                int32_t py = static_cast<int32_t>(step.normY * m_session->GetScreenHeight());
                m_session->SendTouchEvent(static_cast<uint8_t>(step.action), 40, px, py, step.action == 1 ? 0 : 0xFFFF);
            } else if (step.kind == "key" && m_session && m_session->IsConnected()) {
                m_session->SendKeycodeEvent(static_cast<uint8_t>(step.action), step.keycode, 0, 0);
            }
        }
        m_playingMacro.store(false);
    });
    return true;
}

void InputEngine::StopMacroPlayback() {
    m_playingMacro.store(false);
    if (m_macroThread.joinable()) {
        m_macroThread.join();
    }
}

bool InputEngine::DeleteMacroById(const std::string& id) {
    std::lock_guard<std::mutex> lock(m_macroMutex);
    auto it = std::remove_if(m_macros.begin(), m_macros.end(), [&](const MacroDefinition& m) { return m.id == id; });
    if (it == m_macros.end()) return false;
    AppendMacroLog("Deleted macro '" + it->name + "'");
    m_macros.erase(it, m_macros.end());
    if (!m_macrosFilePath.empty()) SaveMacrosToDisk(m_macrosFilePath);
    return true;
}

void InputEngine::ClearAllMacros() {
    StopMacroPlayback();
    std::lock_guard<std::mutex> lock(m_macroMutex);
    m_macros.clear();
    m_macroLogs.clear();
    if (!m_macrosFilePath.empty()) SaveMacrosToDisk(m_macrosFilePath);
}

bool InputEngine::ReplaceProfilesFromJson(const json::Value& profilesArr, const std::string& active) {
    if (!profilesArr.isArray() || profilesArr.asArray().empty()) return false;
    std::lock_guard<std::mutex> lock(m_bindMutex);
    m_profiles.clear();
    for (const auto& el : profilesArr.asArray()) {
        m_profiles.push_back(JsonToProfile(el));
    }
    bool matched = false;
    for (const auto& p : m_profiles) {
        if (p.name == active) {
            ApplyProfileLocked(p);
            matched = true;
            break;
        }
    }
    if (!matched) ApplyProfileLocked(m_profiles[0]);
    SaveProfilesToDisk();
    return true;
}

bool InputEngine::RenameMacroById(const std::string& id, const std::string& newName) {
    if (newName.empty()) return false;
    std::lock_guard<std::mutex> lock(m_macroMutex);
    for (auto& m : m_macros) {
        if (m.id == id) {
            AppendMacroLog("Renamed macro '" + m.name + "' -> '" + newName + "'");
            m.name = newName;
            if (!m_macrosFilePath.empty()) SaveMacrosToDisk(m_macrosFilePath);
            return true;
        }
    }
    return false;
}

bool InputEngine::ImportMacroJson(const json::Value& macroObj) {
    if (!macroObj.isObject()) return false;
    MacroDefinition def;
    def.id = macroObj["id"].asString("macro_" + std::to_string(GetTickCount64()));
    def.name = macroObj["name"].asString("Imported Macro");
    def.createdAt = macroObj["createdAt"].asString(CurrentTimestampStr());
    if (macroObj.contains("steps") && macroObj["steps"].isArray()) {
        for (const auto& s : macroObj["steps"].asArray()) {
            MacroStep st;
            st.delayMs = static_cast<uint32_t>(s["delayMs"].asInt(50));
            st.kind = s["kind"].asString("touch");
            st.action = s["action"].asInt(0);
            st.normX = static_cast<float>(s["x"].asDouble(0.5));
            st.normY = static_cast<float>(s["y"].asDouble(0.5));
            st.keycode = s["keycode"].asInt(0);
            def.steps.push_back(st);
        }
    }
    std::lock_guard<std::mutex> lock(m_macroMutex);
    m_macros.push_back(std::move(def));
    AppendMacroLog("Imported macro '" + m_macros.back().name + "'");
    if (!m_macrosFilePath.empty()) SaveMacrosToDisk(m_macrosFilePath);
    return true;
}

json::Value InputEngine::ExportMacrosJson() const {
    std::lock_guard<std::mutex> lock(m_macroMutex);
    json::Array arr;
    for (const auto& m : m_macros) {
        json::Object o;
        o["id"] = m.id;
        o["name"] = m.name;
        o["createdAt"] = m.createdAt;
        o["lastRunAt"] = m.lastRunAt;
        o["stepCount"] = static_cast<int>(m.steps.size());
        json::Array steps;
        for (const auto& st : m.steps) {
            json::Object so;
            so["delayMs"] = static_cast<int>(st.delayMs);
            so["kind"] = st.kind;
            so["action"] = st.action;
            so["x"] = static_cast<double>(st.normX);
            so["y"] = static_cast<double>(st.normY);
            so["keycode"] = st.keycode;
            steps.push_back(std::move(so));
        }
        o["steps"] = std::move(steps);
        arr.push_back(std::move(o));
    }
    return json::Value(std::move(arr));
}

json::Value InputEngine::ExportMacroLogsJson() const {
    std::lock_guard<std::mutex> lock(m_macroMutex);
    json::Array arr;
    for (const auto& l : m_macroLogs) arr.push_back(l);
    return json::Value(std::move(arr));
}

void InputEngine::LoadMacrosFromDisk(const std::wstring& path) {
    m_macrosFilePath = path;
    std::ifstream ifs(path);
    if (!ifs.is_open()) return;
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    auto parsed = json::parse(content);
    if (!parsed.isArray()) return;
    std::lock_guard<std::mutex> lock(m_macroMutex);
    m_macros.clear();
    for (const auto& item : parsed.asArray()) {
        MacroDefinition def;
        def.id = item["id"].asString("macro");
        def.name = item["name"].asString("Macro");
        def.createdAt = item["createdAt"].asString();
        def.lastRunAt = item["lastRunAt"].asString();
        for (const auto& s : item["steps"].asArray()) {
            MacroStep st;
            st.delayMs = static_cast<uint32_t>(s["delayMs"].asInt(0));
            st.kind = s["kind"].asString("touch");
            st.action = s["action"].asInt(0);
            st.normX = static_cast<float>(s["x"].asDouble(0.0));
            st.normY = static_cast<float>(s["y"].asDouble(0.0));
            st.keycode = s["keycode"].asInt(0);
            def.steps.push_back(st);
        }
        m_macros.push_back(std::move(def));
    }
}

void InputEngine::SaveMacrosToDisk(const std::wstring& path) const {
    json::Array arr;
    for (const auto& m : m_macros) {
        json::Object o;
        o["id"] = m.id;
        o["name"] = m.name;
        o["createdAt"] = m.createdAt;
        o["lastRunAt"] = m.lastRunAt;
        json::Array steps;
        for (const auto& st : m.steps) {
            json::Object so;
            so["delayMs"] = static_cast<int>(st.delayMs);
            so["kind"] = st.kind;
            so["action"] = st.action;
            so["x"] = static_cast<double>(st.normX);
            so["y"] = static_cast<double>(st.normY);
            so["keycode"] = st.keycode;
            steps.push_back(std::move(so));
        }
        o["steps"] = std::move(steps);
        arr.push_back(std::move(o));
    }
    std::ofstream ofs(path, std::ios::trunc);
    if (ofs.is_open()) {
        ofs << json::stringify(json::Value(std::move(arr)));
    }
}

int InputEngine::MapWinVkToAndroidKeycode(UINT vk) const {
    if (vk >= 'A' && vk <= 'Z') return 29 + static_cast<int>(vk - 'A');
    if (vk >= '0' && vk <= '9') return 7 + static_cast<int>(vk - '0');
    switch (vk) {
        case VK_RETURN: return 66;
        case VK_BACK:   return 67;
        case VK_TAB:    return 61;
        case VK_SPACE:  return 62;
        case VK_ESCAPE: return 4;   // KEYCODE_BACK
        case VK_UP:     return 19;
        case VK_DOWN:   return 20;
        case VK_LEFT:   return 21;
        case VK_RIGHT:  return 22;
        case VK_HOME:   return 3;
        default:        return 0;
    }
}
