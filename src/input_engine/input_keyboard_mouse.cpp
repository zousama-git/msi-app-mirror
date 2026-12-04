#include "input_engine/input_helpers.h"

using namespace input_detail;

void InputEngine::SetMouseAimLock(HWND viewportHwnd, bool locked) {
    if (m_mouseAimLocked.load() == locked) return;
    m_mouseAimLocked.store(locked);
    if (locked && viewportHwnd) {
        RECT rc{};
        GetClientRect(viewportHwnd, &rc);
        POINT tl{rc.left, rc.top}, br{rc.right, rc.bottom};
        ClientToScreen(viewportHwnd, &tl);
        ClientToScreen(viewportHwnd, &br);
        SetCursorPos((tl.x + br.x) / 2, (tl.y + br.y) / 2);
        RECT clip{tl.x + 8, tl.y + 8, br.x - 8, br.y - 8};
        ClipCursor(&clip);
        ShowCursor(FALSE);
        float minX, maxX, minY, maxY;
        ComputeAimZoneBounds(m_aimZoneX, m_aimZoneY, m_aimZoneW, m_aimZoneH,
                             m_aimConfig, m_aimCursorX, m_aimCursorY, minX, maxX, minY, maxY);
        SendNormalizedTouch(kActionDown, kPointerMouseAim, m_aimCursorX, m_aimCursorY);
        m_aimTouchActive = true;
    } else {
        ClipCursor(nullptr);
        ShowCursor(TRUE);
        if (m_leftMouseDown) {
            ReleaseCapture();
            SendNormalizedTouch(kActionUp, kPointerFireTap, m_aimConfig.fireX, m_aimConfig.fireY);
            m_leftMouseDown = false;
        }
        if (m_aimTouchActive) {
            SendNormalizedTouch(kActionUp, kPointerMouseAim, m_aimCursorX, m_aimCursorY);
            m_aimTouchActive = false;
        }
    }
}

void InputEngine::OnMouseDown(HWND viewportHwnd, int x, int y, bool rightButton) {
    if (rightButton) {
        OnMouseButtonDown(viewportHwnd, x, y, VK_RBUTTON);
        return;
    }

    if (m_mouseAimLocked.load() && m_aimConfig.fireEnabled) {
        SetCapture(viewportHwnd);
        m_leftMouseDown = true;
        SendNormalizedTouch(kActionDown, kPointerFireTap, m_aimConfig.fireX, m_aimConfig.fireY);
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
            ReleaseCapture();
            SendNormalizedTouch(kActionUp, kPointerFireTap, m_aimConfig.fireX, m_aimConfig.fireY);
            m_leftMouseDown = false;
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
    if (!m_mouseAimLocked.load() || !m_aimTouchActive) return;
    constexpr float kBaseSens = 0.00072f;
    float sx = m_aimConfig.sensX;
    float sy = m_aimConfig.sensY;
    float fdx = static_cast<float>(dx);
    float fdy = static_cast<float>(dy);
    if (m_aimConfig.accel) {
        float mag = std::sqrt(fdx * fdx + fdy * fdy);
        float boost = 1.0f + std::min(1.5f, mag * 0.025f);
        fdx *= boost;
        fdy *= boost;
    }
    m_aimCursorX += fdx * kBaseSens * sx;
    m_aimCursorY += fdy * kBaseSens * sy;

    float anchorX, anchorY, minX, maxX, minY, maxY;
    ComputeAimZoneBounds(m_aimZoneX, m_aimZoneY, m_aimZoneW, m_aimZoneH,
                         m_aimConfig, anchorX, anchorY, minX, maxX, minY, maxY);

    if (m_aimCursorX <= minX || m_aimCursorX >= maxX || m_aimCursorY <= minY || m_aimCursorY >= maxY) {
        float edgeX = std::clamp(m_aimCursorX, minX, maxX);
        float edgeY = std::clamp(m_aimCursorY, minY, maxY);
        SendNormalizedTouch(kActionUp, kPointerMouseAim, edgeX, edgeY);
        m_aimCursorX = anchorX;
        m_aimCursorY = anchorY;
        SendNormalizedTouch(kActionDown, kPointerMouseAim, m_aimCursorX, m_aimCursorY);
    } else {
        SendNormalizedTouch(kActionMove, kPointerMouseAim, m_aimCursorX, m_aimCursorY);
    }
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

