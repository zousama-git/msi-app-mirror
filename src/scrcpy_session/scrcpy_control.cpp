#include "scrcpy_session/scrcpy_helpers.h"

namespace fs = std::filesystem;
using namespace scrcpy_detail;

bool ScrcpySession::StartRecording(const std::wstring& outputPath) {
    if (!m_recorder) return false;
    uint32_t w = m_screenWidth.load();
    uint32_t h = m_screenHeight.load();
    {
        std::lock_guard<std::mutex> lock(m_spsMutex);
        if (!m_latestSpsPps.empty()) {
            m_recorder->OnVideoPacket(m_latestSpsPps.data(), m_latestSpsPps.size(), 0, true, false);
        }
    }
    bool started = m_recorder->Start(outputPath, w, h, 60);
    if (started) {
        uint8_t msg[1] = {12}; // MSG_REQUEST_KEYFRAME
        SendControlRaw(msg, sizeof(msg));
    }
    return started;
}

std::wstring ScrcpySession::StopRecording() {
    if (!m_recorder) return {};
    std::wstring path = m_recorder->GetOutputPath();
    m_recorder->Stop();
    return path;
}

bool ScrcpySession::IsRecording() const {
    return m_recorder && m_recorder->IsRecording();
}

std::string ScrcpySession::GetRecordingDiag() const {
    return m_recorder ? m_recorder->GetDiag() : "";
}


bool ScrcpySession::SendControlRaw(const uint8_t* bytes, size_t len) {
    std::lock_guard<std::mutex> lock(m_ctrlMutex);
    if (m_ctrlSock == INVALID_SOCKET) return false;
    size_t sent = 0;
    while (sent < len) {
        int r = send(m_ctrlSock, reinterpret_cast<const char*>(bytes + sent), static_cast<int>(len - sent), 0);
        if (r <= 0) return false;
        sent += static_cast<size_t>(r);
    }
    return true;
}

bool ScrcpySession::SendTouchEvent(uint8_t action, uint64_t pointerId, int32_t x, int32_t y, uint16_t pressure) {
    uint8_t msg[32]{};
    msg[0] = 2; // SC_CONTROL_MSG_TYPE_INJECT_TOUCH_EVENT
    msg[1] = action;
    WriteBE64(msg + 2, pointerId);
    WriteBE32(msg + 10, static_cast<uint32_t>(x));
    WriteBE32(msg + 14, static_cast<uint32_t>(y));
    WriteBE16(msg + 18, m_screenWidth.load());
    WriteBE16(msg + 20, m_screenHeight.load());
    WriteBE16(msg + 22, pressure);
    WriteBE32(msg + 24, 1); // AMOTION_EVENT_BUTTON_PRIMARY
    WriteBE32(msg + 28, action == 1 ? 0 : 1);
    return SendControlRaw(msg, sizeof(msg));
}

bool ScrcpySession::SendKeycodeEvent(uint8_t action, int32_t androidKeycode, int32_t repeat, int32_t metaState) {
    uint8_t msg[14]{};
    msg[0] = 0; // SC_CONTROL_MSG_TYPE_INJECT_KEYCODE
    msg[1] = action;
    WriteBE32(msg + 2, static_cast<uint32_t>(androidKeycode));
    WriteBE32(msg + 6, static_cast<uint32_t>(repeat));
    WriteBE32(msg + 10, static_cast<uint32_t>(metaState));
    return SendControlRaw(msg, sizeof(msg));
}

bool ScrcpySession::SendScrollEvent(int32_t x, int32_t y, int16_t hScroll, int16_t vScroll) {
    uint8_t msg[21]{};
    msg[0] = 3; // SC_CONTROL_MSG_TYPE_INJECT_SCROLL_EVENT
    WriteBE32(msg + 1, static_cast<uint32_t>(x));
    WriteBE32(msg + 5, static_cast<uint32_t>(y));
    WriteBE16(msg + 9, m_screenWidth.load());
    WriteBE16(msg + 11, m_screenHeight.load());
    WriteBE16(msg + 13, static_cast<uint16_t>(hScroll));
    WriteBE16(msg + 15, static_cast<uint16_t>(vScroll));
    WriteBE32(msg + 17, 0);
    return SendControlRaw(msg, sizeof(msg));
}

bool ScrcpySession::SendBackOrScreenOn() {
    uint8_t down[2] = {4, 0};
    uint8_t up[2] = {4, 1};
    bool ok = SendControlRaw(down, 2);
    SendControlRaw(up, 2);
    return ok;
}

bool ScrcpySession::SendRotateDevice() {
    uint8_t msg[1] = {11};
    return SendControlRaw(msg, 1);
}

bool ScrcpySession::SendSetDisplayPower(bool on) {
    uint8_t msg[2] = {10, static_cast<uint8_t>(on ? 1 : 0)};
    return SendControlRaw(msg, 2);
}

