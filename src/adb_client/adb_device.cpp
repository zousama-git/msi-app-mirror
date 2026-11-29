#include "adb_client/adb_helpers.h"

namespace fs = std::filesystem;
using namespace adb_detail;

int64_t AdbClient::QueryDeviceMemAvailableMB(const std::string& serial) {
    if (serial.empty()) return -1;
    std::string out;
    if (!RunCommand(BuildSerialPrefix(serial) + L"shell cat /proc/meminfo", out, 3000)) return -1;
    auto pos = out.find("MemAvailable:");
    if (pos == std::string::npos) return -1;
    pos += 13;
    while (pos < out.size() && (out[pos] == ' ' || out[pos] == '\t')) ++pos;
    int64_t kb = std::strtoll(out.c_str() + pos, nullptr, 10);
    return kb > 0 ? (kb / 1024) : -1;
}

int AdbClient::TrimMemory(const std::string& serial) {
    PROCESS_MEMORY_COUNTERS pmcBefore{}, pmcAfter{};
    GetProcessMemoryInfo(GetCurrentProcess(), &pmcBefore, sizeof(pmcBefore));
    EmptyWorkingSet(GetCurrentProcess());
    GetProcessMemoryInfo(GetCurrentProcess(), &pmcAfter, sizeof(pmcAfter));

    int64_t hostFreedMB = 0;
    if (pmcBefore.WorkingSetSize > pmcAfter.WorkingSetSize) {
        hostFreedMB = static_cast<int64_t>((pmcBefore.WorkingSetSize - pmcAfter.WorkingSetSize) / (1024 * 1024));
    }

    int64_t deviceFreedMB = 0;
    if (!serial.empty()) {
        int64_t beforeMB = QueryDeviceMemAvailableMB(serial);
        std::string out;
        RunCommand(BuildSerialPrefix(serial) + L"shell am kill-all", out, 4000);
        int64_t afterMB = QueryDeviceMemAvailableMB(serial);
        if (beforeMB > 0 && afterMB > beforeMB) {
            deviceFreedMB = afterMB - beforeMB;
        }
    }

    return static_cast<int>(hostFreedMB + deviceFreedMB);
}

bool AdbClient::SetAirplaneMode(const std::string& serial, bool enabled) {
    if (serial.empty()) return false;
    std::string out;
    std::wstring cmd1 = BuildSerialPrefix(serial) + L"shell cmd connectivity airplane-mode " +
                        (enabled ? L"enable" : L"disable");
    if (RunCommand(cmd1, out, 5000)) return true;

    std::wstring cmd2 = BuildSerialPrefix(serial) + L"shell settings put global airplane_mode_on " +
                        (enabled ? L"1" : L"0");
    return RunCommand(cmd2, out, 5000);
}

bool AdbClient::SetRotationMode(const std::string& serial, const std::string& mode) {
    if (serial.empty()) return false;
    std::string out;
    RunCommand(BuildSerialPrefix(serial) + L"shell settings put system accelerometer_rotation 0", out, 3000);
    if (mode == "portrait") {
        return RunCommand(BuildSerialPrefix(serial) + L"shell settings put system user_rotation 0", out, 3000);
    } else if (mode == "landscape") {
        return RunCommand(BuildSerialPrefix(serial) + L"shell settings put system user_rotation 1", out, 3000);
    } else {
        std::string curOut;
        int cur = 0;
        if (RunCommand(BuildSerialPrefix(serial) + L"shell settings get system user_rotation", curOut, 3000)) {
            cur = std::atoi(curOut.c_str());
        }
        int next = (cur + 1) & 3;
        return RunCommand(BuildSerialPrefix(serial) + L"shell settings put system user_rotation " + std::to_wstring(next), out, 3000);
    }
}

bool AdbClient::SetDeviceVolume(const std::string& serial, int volumePercent, bool muted) {
    if (serial.empty()) return false;
    std::string out;
    int targetLevel = muted ? 0 : std::clamp((volumePercent * 15 + 50) / 100, 0, 15);

    // Query current stream 3 index; step via Android hardware keyevents so OEM AudioService (e.g. EMUI) always applies it
    int curPct = GetDeviceVolumePercent(serial);
    int curLevel = (curPct >= 0) ? std::clamp((curPct * 15 + 50) / 100, 0, 15) : -1;

    if (muted) {
        if (curLevel > 0) {
            std::wstring seq = L"shell \"";
            for (int i = 0; i < curLevel; ++i) {
                if (i > 0) seq += L" ; ";
                seq += L"input keyevent 25";
            }
            seq += L"\"";
            RunCommand(BuildSerialPrefix(serial) + seq, out, 5000);
        } else {
            RunCommand(BuildSerialPrefix(serial) + L"shell input keyevent 164", out, 3000);
        }
        return true;
    }

    if (curLevel < 0) {
        return RunCommand(BuildSerialPrefix(serial) + L"shell cmd media_session volume --stream 3 --set " + std::to_wstring(targetLevel) + L" --show", out, 3000);
    }

    int diff = targetLevel - curLevel;
    if (diff == 0) return true;
    int key = (diff > 0) ? 24 : 25;
    int steps = std::min(15, std::abs(diff));
    std::wstring seq = L"shell \"";
    for (int i = 0; i < steps; ++i) {
        if (i > 0) seq += L" ; ";
        seq += L"input keyevent " + std::to_wstring(key);
    }
    seq += L"\"";
    return RunCommand(BuildSerialPrefix(serial) + seq, out, 5000);
}

int AdbClient::GetDeviceVolumePercent(const std::string& serial) {
    if (serial.empty()) return -1;
    std::string out;
    if (!RunCommand(BuildSerialPrefix(serial) + L"shell cmd media_session volume --stream 3 --get", out, 3000)) {
        return -1;
    }
    auto pos = out.find("volume is ");
    if (pos == std::string::npos) return -1;
    int cur = std::atoi(out.c_str() + pos + 10);
    int maxVol = 15;
    auto rangePos = out.find("[0..", pos);
    if (rangePos != std::string::npos) {
        int parsedMax = std::atoi(out.c_str() + rangePos + 4);
        if (parsedMax > 0) maxVol = parsedMax;
    }
    return std::clamp((cur * 100 + maxVol / 2) / maxVol, 0, 100);
}


bool AdbClient::SendAndroidKeyEvent(const std::string& serial, int keycode) {
    if (serial.empty()) return false;
    std::string out;
    return RunCommand(BuildSerialPrefix(serial) + L"shell input keyevent " + std::to_wstring(keycode), out, 3000);
}

bool AdbClient::StartScreenRecording(const std::string& serial) {
    std::lock_guard<std::mutex> lock(m_recordMutex);
    if (m_recordingActive || serial.empty()) return false;
    if (m_adbPath.empty() && !FindAdbExecutable()) return false;

    std::wstring cmd = L"\"" + m_adbPath + L"\" " + BuildSerialPrefix(serial) +
                       L"shell screenrecord --bit-rate 12000000 /sdcard/msimirror_capture.mp4";
    std::vector<wchar_t> mutableCmd(cmd.begin(), cmd.end());
    mutableCmd.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    m_recordProc = pi.hProcess;
    m_recordSerial = serial;
    m_recordingActive = true;
    return true;
}

bool AdbClient::StopScreenRecording(const std::string& serial, const std::wstring& localMp4Out) {
    std::string targetSerial;
    {
        std::lock_guard<std::mutex> lock(m_recordMutex);
        if (!m_recordingActive) return false;
        targetSerial = serial.empty() ? m_recordSerial : serial;
        std::string out;
        RunCommand(BuildSerialPrefix(targetSerial) + L"shell pkill -l 2 screenrecord", out, 3000);
        if (m_recordProc) {
            WaitForSingleObject(m_recordProc, 1200);
            TerminateProcess(m_recordProc, 0);
            CloseHandle(m_recordProc);
            m_recordProc = nullptr;
        }
        m_recordingActive = false;
    }

    Sleep(500);
    std::string out;
    bool pulled = RunCommand(BuildSerialPrefix(targetSerial) + L"pull /sdcard/msimirror_capture.mp4 \"" + localMp4Out + L"\"", out, 20000);
    RunCommand(BuildSerialPrefix(targetSerial) + L"shell rm -f /sdcard/msimirror_capture.mp4", out, 3000);
    return pulled;
}


BatteryTelemetry AdbClient::GetBatteryTelemetry(const std::string& serial) {
    BatteryTelemetry bt;
    if (serial.empty()) return bt;
    std::string out;
    if (!RunCommand(BuildSerialPrefix(serial) + L"shell dumpsys battery", out, 3000)) return bt;

    std::istringstream iss(out);
    std::string line;
    while (std::getline(iss, line)) {
        auto lvPos = line.find("level:");
        if (lvPos != std::string::npos) {
            bt.level = std::atoi(line.c_str() + lvPos + 6);
        }
        auto tpPos = line.find("temperature:");
        if (tpPos != std::string::npos) {
            int tenths = std::atoi(line.c_str() + tpPos + 12);
            bt.tempC = static_cast<double>(tenths) / 10.0;
        }
    }
    bt.valid = (bt.level >= 0);
    return bt;
}

bool AdbClient::SetPerformanceMode(const std::string& serial, bool enabled) {
    if (serial.empty()) return false;
    std::string out;
    std::wstring arg = enabled ? L"true" : L"false";
    return RunCommand(BuildSerialPrefix(serial) + L"shell cmd power set-fixed-performance-mode-enabled " + arg, out, 3000);
}

bool AdbClient::SetFastAnimations(const std::string& serial, bool enabled) {
    if (serial.empty()) return false;
    std::string out;
    std::wstring val = enabled ? L"0.5" : L"1.0";
    bool ok1 = RunCommand(BuildSerialPrefix(serial) + L"shell settings put global window_animation_scale " + val, out, 2500);
    bool ok2 = RunCommand(BuildSerialPrefix(serial) + L"shell settings put global transition_animation_scale " + val, out, 2500);
    bool ok3 = RunCommand(BuildSerialPrefix(serial) + L"shell settings put global animator_duration_scale " + val, out, 2500);
    return ok1 || ok2 || ok3;
}

bool AdbClient::SetCustomDisplaySize(const std::string& serial, int width, int height) {
    if (serial.empty()) return false;
    std::string out;
    if (width <= 0 || height <= 0) {
        return RunCommand(BuildSerialPrefix(serial) + L"shell wm size reset", out, 3000);
    }
    int cw = std::clamp(width, 240, 4096);
    int ch = std::clamp(height, 240, 4096);
    return RunCommand(BuildSerialPrefix(serial) + L"shell wm size " + std::to_wstring(cw) + L"x" + std::to_wstring(ch), out, 3000);
}

bool AdbClient::SetCustomDensity(const std::string& serial, int dpi) {
    if (serial.empty()) return false;
    std::string out;
    if (dpi <= 0) {
        return RunCommand(BuildSerialPrefix(serial) + L"shell wm density reset", out, 3000);
    }
    return RunCommand(BuildSerialPrefix(serial) + L"shell wm density " + std::to_wstring(dpi), out, 3000);
}

bool AdbClient::SetPointerSpeed(const std::string& serial, int speed) {
    if (serial.empty()) return false;
    std::string out;
    int clamped = std::clamp(speed, -7, 7);
    return RunCommand(BuildSerialPrefix(serial) + L"shell settings put system pointer_speed " + std::to_wstring(clamped), out, 2500);
}

bool AdbClient::SetTapSoundEnabled(const std::string& serial, bool enabled) {
    if (serial.empty()) return false;
    std::string out;
    return RunCommand(BuildSerialPrefix(serial) + L"shell settings put system sound_effects_enabled " + (enabled ? L"1" : L"0"), out, 2500);
}

bool AdbClient::SetShowTouches(const std::string& serial, bool enabled) {
    if (serial.empty()) return false;
    std::string out;
    return RunCommand(BuildSerialPrefix(serial) + L"shell settings put system show_touches " + (enabled ? L"1" : L"0"), out, 2500);
}

bool AdbClient::SetPointerLocation(const std::string& serial, bool enabled) {
    if (serial.empty()) return false;
    std::string out;
    return RunCommand(BuildSerialPrefix(serial) + L"shell settings put system pointer_location " + (enabled ? L"1" : L"0"), out, 2500);
}

std::vector<std::string> AdbClient::ListVideoEncoders(const std::string& serial) {
    std::vector<std::string> encoders;
    if (serial.empty()) return encoders;
    auto pushUnique = [&](const std::string& name) {
        if (!name.empty() && std::find(encoders.begin(), encoders.end(), name) == encoders.end()) {
            encoders.push_back(name);
        }
    };
    auto scanDump = [&](const std::string& dump) {
        std::istringstream iss(dump);
        std::string line;
        while (std::getline(iss, line)) {
            size_t pos = 0;
            while (pos < line.size()) {
                size_t pC2 = line.find("c2.", pos);
                size_t pOmx = line.find("OMX.", pos);
                size_t start = std::min(pC2, pOmx);
                if (start == std::string::npos) break;
                size_t end = start;
                while (end < line.size()) {
                    unsigned char ch = static_cast<unsigned char>(line[end]);
                    if (std::isalnum(ch) || ch == '.' || ch == '_' || ch == '-') {
                        ++end;
                    } else {
                        break;
                    }
                }
                std::string tok = line.substr(start, end - start);
                std::string lower = tok;
                std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                // Only list usable video encoders (exclude decoders, secure/test/raw variants)
                if (lower.find("encoder") != std::string::npos &&
                    lower.find("decoder") == std::string::npos &&
                    lower.find("secure") == std::string::npos &&
                    (lower.find("avc") != std::string::npos || lower.find("hevc") != std::string::npos ||
                     lower.find("h264") != std::string::npos || lower.find("h265") != std::string::npos ||
                     lower.find("av1") != std::string::npos || lower.find("vp8") != std::string::npos ||
                     lower.find("vp9") != std::string::npos)) {
                    pushUnique(tok);
                }
                pos = end + 1;
            }
        }
    };
    std::string out1, out2;
    if (RunCommand(BuildSerialPrefix(serial) + L"shell dumpsys media.player", out1, 5000)) scanDump(out1);
    if (encoders.empty() && RunCommand(BuildSerialPrefix(serial) + L"shell dumpsys media.codec", out2, 5000)) scanDump(out2);
    return encoders;
}


