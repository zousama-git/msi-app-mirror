#include "input_engine/input_helpers.h"

using namespace input_detail;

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

