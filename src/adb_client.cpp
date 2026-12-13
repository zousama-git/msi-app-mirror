#include "adb_client.h"
#include "app_paths.h"
#include <psapi.h>
#include <shlwapi.h>
#include <sstream>
#include <algorithm>
#include <filesystem>
#include <cctype>

namespace fs = std::filesystem;

namespace {

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

} // namespace

AdbClient::AdbClient() {
    FindAdbExecutable();
}

AdbClient::~AdbClient() {
    std::lock_guard<std::mutex> lock(m_recordMutex);
    if (m_recordProc) {
        TerminateProcess(m_recordProc, 0);
        CloseHandle(m_recordProc);
        m_recordProc = nullptr;
    }
}

void AdbClient::SetCustomAdbPath(const std::wstring& path) {
    if (!path.empty() && fs::exists(path)) {
        m_adbPath = path;
    }
}

bool AdbClient::FindAdbExecutable() {
    wchar_t exeDir[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exeDir, MAX_PATH);
    PathRemoveFileSpecW(exeDir);

    std::vector<fs::path> candidates;
    candidates.push_back(fs::path(exeDir) / L"adb.exe");
    candidates.push_back(fs::path(exeDir) / L"platform-tools" / L"adb.exe");

    wchar_t localAppData[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH) > 0) {
        candidates.push_back(fs::path(localAppData) / L"MSIAppMirror" / L"platform-tools" / L"adb.exe");
        candidates.push_back(fs::path(localAppData) / L"Android" / L"Sdk" / L"platform-tools" / L"adb.exe");
    }
    wchar_t androidHome[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"ANDROID_HOME", androidHome, MAX_PATH) > 0) {
        candidates.push_back(fs::path(androidHome) / L"platform-tools" / L"adb.exe");
    }
    wchar_t androidSdkRoot[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"ANDROID_SDK_ROOT", androidSdkRoot, MAX_PATH) > 0) {
        candidates.push_back(fs::path(androidSdkRoot) / L"platform-tools" / L"adb.exe");
    }
    candidates.push_back(L"C:\\Program Files\\BlueStacks_msi5\\HD-Adb.exe");

    for (const auto& c : candidates) {
        std::error_code ec;
        if (fs::exists(c, ec)) {
            m_adbPath = c.wstring();
            return true;
        }
    }

    wchar_t foundOnPath[MAX_PATH]{};
    if (SearchPathW(nullptr, L"adb.exe", nullptr, MAX_PATH, foundOnPath, nullptr) > 0) {
        m_adbPath = foundOnPath;
        return true;
    }
    return false;
}

std::wstring AdbClient::BuildSerialPrefix(const std::string& serial) const {
    if (serial.empty()) return L"";
    return L"-s \"" + Utf8ToWide(serial) + L"\" ";
}

bool AdbClient::RunCommand(const std::wstring& args, std::string& stdOut, DWORD timeoutMs) {
    stdOut.clear();
    if (m_adbPath.empty() && !FindAdbExecutable()) return false;

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE readPipe = nullptr;
    HANDLE writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) return false;
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = writePipe;
    si.hStdError = writePipe;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    std::wstring cmdLine = L"\"" + m_adbPath + L"\" " + args;
    std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back(L'\0');

    PROCESS_INFORMATION pi{};
    BOOL created = CreateProcessW(
        nullptr,
        mutableCmd.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &si,
        &pi);

    CloseHandle(writePipe);
    if (!created) {
        CloseHandle(readPipe);
        return false;
    }

    ULONGLONG startTick = GetTickCount64();
    char buf[4096];
    while (true) {
        DWORD avail = 0;
        if (PeekNamedPipe(readPipe, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD bytesRead = 0;
            if (ReadFile(readPipe, buf, std::min<DWORD>(avail, sizeof(buf)), &bytesRead, nullptr) && bytesRead > 0) {
                stdOut.append(buf, bytesRead);
            }
        }
        DWORD waitRes = WaitForSingleObject(pi.hProcess, 15);
        if (waitRes == WAIT_OBJECT_0) {
            DWORD bytesRead = 0;
            while (PeekNamedPipe(readPipe, nullptr, 0, nullptr, &avail, nullptr) && avail > 0 &&
                   ReadFile(readPipe, buf, std::min<DWORD>(avail, sizeof(buf)), &bytesRead, nullptr) && bytesRead > 0) {
                stdOut.append(buf, bytesRead);
            }
            break;
        }
        if (GetTickCount64() - startTick > timeoutMs) {
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(readPipe);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return false;
        }
    }

    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(readPipe);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (exitCode == 0);
}

std::vector<AdbDeviceInfo> AdbClient::ListDevices() {
    std::vector<AdbDeviceInfo> wired;
    std::vector<AdbDeviceInfo> wireless;
    std::string out;
    if (!RunCommand(L"devices -l", out, 15000)) return wired;

    std::istringstream iss(out);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.find("List of devices") != std::string::npos || line[0] == '*') continue;

        std::istringstream ls(line);
        AdbDeviceInfo info;
        if (!(ls >> info.serial >> info.state)) continue;

        bool isWireless = (info.serial.find(':') != std::string::npos ||
                           info.serial.find("_adb-tls-") != std::string::npos);

        std::string token;
        while (ls >> token) {
            if (token.rfind("model:", 0) == 0) {
                info.model = token.substr(6);
                std::replace(info.model.begin(), info.model.end(), '_', ' ');
            }
        }
        if (info.model.empty()) info.model = info.serial;
        if (isWireless) {
            wireless.push_back(std::move(info));
        } else {
            wired.push_back(std::move(info));
        }
    }
    // Prefer wired USB connections first, while still supporting wireless ADB when used
    for (auto& w : wireless) {
        wired.push_back(std::move(w));
    }
    return wired;
}

bool AdbClient::ConnectWireless(const std::string& hostPort, std::string& outMessage) {
    bool ok = RunCommand(L"connect " + Utf8ToWide(hostPort), outMessage, 8000);
    return ok && (outMessage.find("connected to") != std::string::npos);
}

bool AdbClient::PushFile(const std::string& serial, const std::wstring& localPath, const std::string& remotePath) {
    std::string out;
    std::wstring args = BuildSerialPrefix(serial) + L"push \"" + localPath + L"\" \"" + Utf8ToWide(remotePath) + L"\"";
    return RunCommand(args, out, 15000);
}

bool AdbClient::ForwardTcp(const std::string& serial, uint16_t localPort, const std::string& remoteAbstract) {
    std::string out;
    std::wstring args = BuildSerialPrefix(serial) + L"forward tcp:" + std::to_wstring(localPort) +
                        L" localabstract:" + Utf8ToWide(remoteAbstract);
    return RunCommand(args, out, 5000);
}

void AdbClient::RemoveForwardTcp(const std::string& serial, uint16_t localPort) {
    std::string out;
    RunCommand(BuildSerialPrefix(serial) + L"forward --remove tcp:" + std::to_wstring(localPort), out, 3000);
}

HANDLE AdbClient::SpawnServerProcess(const std::string& serial, const std::string& remoteJarPath,
                                     int maxSize, int bitRate, int maxFps, const std::string& socketName, bool enableAudio) {
    if (m_adbPath.empty() && !FindAdbExecutable()) return nullptr;

    KillRemoteServers(serial);

    std::wstring cmd = L"\"" + m_adbPath + L"\" " + BuildSerialPrefix(serial) +
                       L"shell CLASSPATH=" + Utf8ToWide(remoteJarPath) +
                       L" app_process / com.genymobile.scrcpy.Server" +
                       L" max_size=" + std::to_wstring(maxSize) +
                       L" bit_rate=" + std::to_wstring(bitRate) +
                       L" max_fps=" + std::to_wstring(maxFps) +
                       L" audio=" + (enableAudio ? L"1" : L"0") +
                       L" socket_name=" + Utf8ToWide(socketName);

    std::vector<wchar_t> mutableCmd(cmd.begin(), cmd.end());
    mutableCmd.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return nullptr;
    }
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

void AdbClient::KillRemoteServers(const std::string& serial) {
    if (serial.empty()) return;
    std::string out;
    RunCommand(BuildSerialPrefix(serial) + L"shell pkill -f com.genymobile.scrcpy.Server", out, 2500);
}

namespace {

bool RunCommandBinaryStdout(const std::wstring& adbPath, const std::wstring& args, std::vector<uint8_t>& outBytes, DWORD timeoutMs) {
    outBytes.clear();
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE readPipe = nullptr;
    HANDLE writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) return false;
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

    HANDLE errNull = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = writePipe;
    si.hStdError = errNull ? errNull : writePipe;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    std::wstring cmdLine = L"\"" + adbPath + L"\" " + args;
    std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back(L'\0');

    PROCESS_INFORMATION pi{};
    BOOL created = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE,
                                  CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(writePipe);
    if (errNull) CloseHandle(errNull);
    if (!created) {
        CloseHandle(readPipe);
        return false;
    }

    ULONGLONG startTick = GetTickCount64();
    uint8_t buf[16384];
    while (true) {
        DWORD avail = 0;
        if (PeekNamedPipe(readPipe, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD bytesRead = 0;
            if (ReadFile(readPipe, buf, std::min<DWORD>(avail, sizeof(buf)), &bytesRead, nullptr) && bytesRead > 0) {
                outBytes.insert(outBytes.end(), buf, buf + bytesRead);
            }
        }
        if (WaitForSingleObject(pi.hProcess, 15) == WAIT_OBJECT_0) {
            DWORD bytesRead = 0;
            while (PeekNamedPipe(readPipe, nullptr, 0, nullptr, &avail, nullptr) && avail > 0 &&
                   ReadFile(readPipe, buf, std::min<DWORD>(avail, sizeof(buf)), &bytesRead, nullptr) && bytesRead > 0) {
                outBytes.insert(outBytes.end(), buf, buf + bytesRead);
            }
            break;
        }
        if (GetTickCount64() - startTick > timeoutMs) {
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(readPipe);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return false;
        }
    }

    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(readPipe);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return exitCode == 0;
}

uint16_t ReadU16BE(const uint8_t* p) {
    return static_cast<uint16_t>((p[0] << 8) | p[1]);
}
uint32_t ReadU32BE(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8)  |
           static_cast<uint32_t>(p[3]);
}

} // namespace

std::vector<AndroidAppInfo> AdbClient::FetchInstalledAppsWithIcons(
    const std::string& serial,
    const std::wstring& serverJarPath,
    const std::wstring& iconOutputDir) {
    std::vector<AndroidAppInfo> apps;
    if (serial.empty()) return apps;
    if (m_adbPath.empty() && !FindAdbExecutable()) return apps;

    // Separate DEX path from scrcpy-server.jar so pushing during live mirroring never overwrites an mmap'd DEX
    const std::string remoteJar = "/data/local/tmp/scrcpy-applist.jar";
    if (!serverJarPath.empty()) {
        PushFile(serial, serverJarPath, remoteJar);
    }

    std::error_code ec;
    fs::create_directories(iconOutputDir, ec);

    // Run `adb exec-out` so binary PNG payload isn't CRLF-mangled by Windows/PTY
    std::vector<uint8_t> raw;
    std::wstring args = BuildSerialPrefix(serial) +
                        L"exec-out CLASSPATH=" + Utf8ToWide(remoteJar) +
                        L" app_process / com.genymobile.scrcpy.AppListExporter";
    if (!RunCommandBinaryStdout(m_adbPath, args, raw, 25000) || raw.size() < 8) {
        return apps;
    }

    // Locate "APKS" magic header (skip any leading warning text if present)
    size_t pos = 0;
    while (pos + 8 <= raw.size()) {
        if (raw[pos] == 'A' && raw[pos + 1] == 'P' && raw[pos + 2] == 'K' && raw[pos + 3] == 'S') {
            break;
        }
        ++pos;
    }
    if (pos + 8 > raw.size()) return apps;
    pos += 4;

    uint32_t count = ReadU32BE(raw.data() + pos);
    pos += 4;
    if (count > 2000) return apps;

    for (uint32_t i = 0; i < count; ++i) {
        if (pos + 2 > raw.size()) break;
        uint16_t pkgLen = ReadU16BE(raw.data() + pos);
        pos += 2;
        if (pos + pkgLen + 2 > raw.size()) break;
        std::string pkg(reinterpret_cast<const char*>(raw.data() + pos), pkgLen);
        pos += pkgLen;

        uint16_t lblLen = ReadU16BE(raw.data() + pos);
        pos += 2;
        if (pos + lblLen + 5 > raw.size()) break;
        std::string label(reinterpret_cast<const char*>(raw.data() + pos), lblLen);
        pos += lblLen;

        bool isGame = raw[pos] != 0;
        pos += 1;

        uint32_t pngLen = ReadU32BE(raw.data() + pos);
        pos += 4;
        if (pos + pngLen > raw.size()) break;

        std::string iconRel;
        if (pngLen > 0 && pngLen < 2 * 1024 * 1024) {
            fs::path iconPath = fs::path(iconOutputDir) / (Utf8ToWide(pkg) + L".png");
            HANDLE hFile = CreateFileW(iconPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hFile != INVALID_HANDLE_VALUE) {
                DWORD written = 0;
                WriteFile(hFile, raw.data() + pos, pngLen, &written, nullptr);
                CloseHandle(hFile);
                iconRel = "https://icons.msimirror.local/" + pkg + ".png";
            }
        }
        pos += pngLen;

        AndroidAppInfo info;
        info.packageName = std::move(pkg);
        info.label = std::move(label);
        info.isGame = isGame;
        info.iconRelPath = std::move(iconRel);
        apps.push_back(std::move(info));
    }

    return apps;
}

bool AdbClient::LaunchApp(const std::string& serial, const std::string& packageName) {
    if (serial.empty() || packageName.empty()) return false;
    std::string out;
    std::wstring args = BuildSerialPrefix(serial) +
                        L"shell monkey -p \"" + Utf8ToWide(packageName) + L"\" -c android.intent.category.LAUNCHER 1";
    return RunCommand(args, out, 6000);
}

std::string AdbClient::GetForegroundPackage(const std::string& serial) {
    if (serial.empty()) return {};
    std::string out;
    if (!RunCommand(BuildSerialPrefix(serial) + L"shell dumpsys activity activities", out, 2500)) {
        return {};
    }
    std::istringstream iss(out);
    std::string line;
    while (std::getline(iss, line)) {
        if (line.find("topResumedActivity") == std::string::npos &&
            line.find("mResumedActivity") == std::string::npos) {
            continue;
        }
        auto slashPos = line.find('/');
        if (slashPos == std::string::npos) continue;
        size_t start = slashPos;
        while (start > 0 && line[start - 1] != ' ' && line[start - 1] != '{' && line[start - 1] != ':') {
            --start;
        }
        std::string pkg = line.substr(start, slashPos - start);
        if (pkg.find('.') != std::string::npos) {
            return pkg;
        }
    }
    return {};
}

bool AdbClient::InstallApk(const std::string& serial, const std::wstring& apkPath, std::string& outMessage) {
    if (serial.empty() || apkPath.empty()) return false;
    std::string tmp;
    // Suppress on-device USB APK verification dialogs so installation is seamless and silent.
    RunCommand(BuildSerialPrefix(serial) + L"shell settings put global verifier_verify_adb_installs 0", tmp, 2500);
    RunCommand(BuildSerialPrefix(serial) + L"shell settings put global package_verifier_enable 0", tmp, 2500);

    std::wstring prefix = BuildSerialPrefix(serial);
    std::wstring attempts[3] = {
        prefix + L"install -r -d -g -i com.android.vending \"" + apkPath + L"\"",
        prefix + L"install -r -d -g \"" + apkPath + L"\"",
        prefix + L"install -r \"" + apkPath + L"\""
    };
    for (const auto& cmd : attempts) {
        outMessage.clear();
        bool ok = RunCommand(cmd, outMessage, 120000);
        if (ok && outMessage.find("Success") != std::string::npos) {
            return true;
        }
    }
    return false;
}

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
    if (mode == "auto") {
        return RunCommand(BuildSerialPrefix(serial) + L"shell settings put system accelerometer_rotation 1", out, 3000);
    }
    RunCommand(BuildSerialPrefix(serial) + L"shell settings put system accelerometer_rotation 0", out, 3000);
    if (mode == "portrait" || mode == "0") {
        return RunCommand(BuildSerialPrefix(serial) + L"shell settings put system user_rotation 0", out, 3000);
    } else if (mode == "landscape" || mode == "90") {
        return RunCommand(BuildSerialPrefix(serial) + L"shell settings put system user_rotation 1", out, 3000);
    } else if (mode == "180") {
        return RunCommand(BuildSerialPrefix(serial) + L"shell settings put system user_rotation 2", out, 3000);
    } else if (mode == "270") {
        return RunCommand(BuildSerialPrefix(serial) + L"shell settings put system user_rotation 3", out, 3000);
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

std::vector<std::string> AdbClient::GetRecentPackages(const std::string& serial) {
    std::vector<std::string> pkgs;
    if (serial.empty()) return pkgs;
    std::string out;
    if (!RunCommand(BuildSerialPrefix(serial) + L"shell dumpsys activity recents", out, 4000)) {
        return pkgs;
    }

    std::istringstream iss(out);
    std::string line;
    while (std::getline(iss, line)) {
        // Parse lines like:
        //   * Recent #1: Task{... A=10297:com.spotify.music ...}
        //   or realActivity={com.spotify.music/...}
        if (line.find("* Recent #") != std::string::npos) {
            if (line.find("type=home") != std::string::npos) continue;
            auto aPos = line.find("A=");
            if (aPos != std::string::npos) {
                auto colon = line.find(':', aPos);
                if (colon != std::string::npos) {
                    size_t start = colon + 1;
                    size_t end = line.find_first_of(" }", start);
                    if (end != std::string::npos && end > start) {
                        std::string pkg = line.substr(start, end - start);
                        if (!pkg.empty() &&
                            pkg.find("launcher") == std::string::npos &&
                            pkg != "com.android.systemui" &&
                            std::find(pkgs.begin(), pkgs.end(), pkg) == pkgs.end()) {
                            pkgs.push_back(std::move(pkg));
                        }
                    }
                }
            }
        }
    }
    return pkgs;
}

bool AdbClient::ForceStopApp(const std::string& serial, const std::string& packageName) {
    if (serial.empty() || packageName.empty()) return false;
    std::string out;
    return RunCommand(BuildSerialPrefix(serial) + L"shell am force-stop \"" + Utf8ToWide(packageName) + L"\"", out, 3000);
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

std::string AdbClient::QueryPackageSignature(const std::string& serial) {
    if (serial.empty()) return {};
    std::string out;
    if (!RunCommand(BuildSerialPrefix(serial) + L"shell pm list packages -3", out, 3000)) {
        return {};
    }
    std::vector<std::string> lines;
    std::istringstream iss(out);
    std::string line;
    while (std::getline(iss, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty()) lines.push_back(std::move(line));
    }
    std::sort(lines.begin(), lines.end());
    std::string sig;
    for (const auto& l : lines) {
        sig += l;
        sig.push_back('\n');
    }
    return sig;
}

int AdbClient::ClearAppCaches(const std::string& serial) {
    int freedMB = 0;
    if (!serial.empty()) {
        int64_t beforeMB = QueryDeviceMemAvailableMB(serial);
        std::string out;
        RunCommand(BuildSerialPrefix(serial) + L"shell pm trim-caches 1000G", out, 5000);
        int64_t afterMB = QueryDeviceMemAvailableMB(serial);
        if (beforeMB > 0 && afterMB > beforeMB) {
            freedMB = static_cast<int>(afterMB - beforeMB);
        }
    }
    return freedMB;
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

std::string AdbClient::GetAdbClientVersion() {
    std::string out;
    if (!RunCommand(L"version", out, 3000)) return {};
    std::istringstream iss(out);
    std::string line;
    if (std::getline(iss, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.pop_back();
        return line;
    }
    return {};
}

bool AdbClient::SendFileToDevice(const std::string& serial, const std::wstring& localPath, std::string& outRemotePath) {
    if (serial.empty() || localPath.empty()) return false;
    fs::path p(localPath);
    auto u8 = p.filename().u8string();
    std::string filename(u8.begin(), u8.end());
    if (filename.empty()) filename = "transferred_file";
    outRemotePath = "/sdcard/Download/" + filename;
    return PushFile(serial, localPath, outRemotePath);
}

bool AdbClient::RestartAdbServer() {
    std::string out;
    RunCommand(L"kill-server", out, 5000);
    Sleep(200);
    return RunCommand(L"start-server", out, 8000);
}
