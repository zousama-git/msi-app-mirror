#include "input_engine/input_helpers.h"

using namespace input_detail;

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
