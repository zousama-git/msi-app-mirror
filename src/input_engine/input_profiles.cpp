#include "input_engine/input_helpers.h"

using namespace input_detail;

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
    p.dpadX = 0.1807f;
    p.dpadY = 0.8219f;
    p.aimZoneX = 0.50f;
    p.aimZoneY = 0.00f;
    p.aimZoneW = 0.50f;
    p.aimZoneH = 1.00f;
    p.boundPackages = {"com.dts.freefireth", "com.dts.freefiremax"};
    p.aim.enabled = true;
    p.aim.startStopVk = VK_XBUTTON2;
    p.aim.startStopLabel = "X button2";
    p.aim.suspendVk = 'X';
    p.aim.suspendLabel = "X";
    p.aim.x = 0.8331f;
    p.aim.y = 0.5185f;
    p.aim.sensX = 1.30f;
    p.aim.sensY = 1.70f;
    p.aim.fireEnabled = true;
    p.aim.fireX = 0.8242f;
    p.aim.fireY = 0.7898f;
    p.taps = {
        {"ff_1",  "tap",    '2',          "2",            0.8943f, 0.1465f, 5, "", true, 20, false},
        {"ff_2",  "tap",    '3',          "3",            0.9364f, 0.1478f, 5, "", true, 21, false},
        {"ff_3",  "tap",    '4',          "4",            0.9771f, 0.1527f, 5, "", true, 22, false},
        {"ff_4",  "tap",    'Q',          "Q",            0.0249f, 0.5923f, 5, "", true, 23, false},
        {"ff_5",  "tap",    'R',          "R",            0.9467f, 0.0700f, 5, "", true, 24, false},
        {"ff_6",  "tap",    VK_SHIFT,     "Shift",        0.9853f, 0.6102f, 5, "", true, 25, false},
        {"ff_7",  "tap",    VK_SPACE,     "Space",        0.9832f, 0.8301f, 5, "", true, 26, false},
        {"ff_8",  "tap",    'C',          "C",            0.9857f, 0.9497f, 5, "", true, 27, false},
        {"ff_9",  "tap",    'Z',          "Z",            0.9860f, 0.7215f, 5, "", true, 28, false},
        {"ff_10", "tap",    '5',          "5",            0.0279f, 0.7989f, 5, "", true, 29, false},
        {"ff_11", "tap",    VK_TAB,       "Tab",          0.0250f, 0.6916f, 5, "", true, 30, false},
        {"ff_12", "tap",    'M',          "M",            0.0704f, 0.1406f, 5, "", true, 31, false},
        {"ff_13", "tap",    VK_MBUTTON,   "Middle click", 0.0296f, 0.9072f, 5, "", true, 32, false},
        {"ff_14", "tap",    'F',          "F",            0.9845f, 0.2194f, 5, "", true, 33, false},
        {"ff_15", "tap",    'F',          "F",            0.7541f, 0.1405f, 5, "", true, 34, false},
        {"ff_16", "tap",    VK_CONTROL,   "Ctrl",         0.9870f, 0.3995f, 5, "", true, 35, false},
        {"ff_17", "tap",    VK_XBUTTON1,  "X button1",    0.9852f, 0.4984f, 5, "", true, 36, false},
        {"ff_18", "script", 'E',          "E",            0.6507f, 0.5034f, 5, "tap 4.01961 59.3137\nWAIT 50\ntap 9.70588 48.2843", true, 37, false},
        {"ff_19", "tap",    VK_MENU,      "Alt",          0.6814f, 0.8270f, 5, "", true, 38, false},
        {"ff_20", "tap",    VK_RBUTTON,   "Right click",  0.0305f, 0.4697f, 5, "", true, 39, false},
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
    for (const auto& p : m_profiles) {
        if (p.name == schemeName) {
            ApplyProfileLocked(p);
            return;
        }
    }
    if (!m_profiles.empty()) {
        ApplyProfileLocked(m_profiles[0]);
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

    // Upgrade legacy profiles cleanly to v3 (Standard only, right-half Aim Zone, per-app binding)
    if (parsed["schemaVersion"].asInt(1) < 3) {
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
    root["schemaVersion"] = 3;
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

