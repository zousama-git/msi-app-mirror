#include "adb_client/adb_helpers.h"

namespace fs = std::filesystem;
using namespace adb_detail;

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
        candidates.push_back(fs::path(localAppData) / L"Android" / L"Sdk" / L"platform-tools" / L"adb.exe");
    }
    wchar_t androidHome[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"ANDROID_HOME", androidHome, MAX_PATH) > 0) {
        candidates.push_back(fs::path(androidHome) / L"platform-tools" / L"adb.exe");
    }
    candidates.push_back(L"C:\\Users\\vezinduna\\AppData\\Local\\Android\\Sdk\\platform-tools\\adb.exe");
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
    std::vector<AdbDeviceInfo> result;
    std::string out;
    if (!RunCommand(L"devices -l", out, 15000)) return result;

    std::istringstream iss(out);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.find("List of devices") != std::string::npos || line[0] == '*') continue;

        std::istringstream ls(line);
        AdbDeviceInfo info;
        if (!(ls >> info.serial >> info.state)) continue;

        // Target wired USB connections only (ignore wireless TCP/mDNS ADB serials)
        if (info.serial.find(':') != std::string::npos ||
            info.serial.find("_adb-tls-") != std::string::npos) {
            continue;
        }

        std::string token;
        while (ls >> token) {
            if (token.rfind("model:", 0) == 0) {
                info.model = token.substr(6);
                std::replace(info.model.begin(), info.model.end(), '_', ' ');
            }
        }
        if (info.model.empty()) info.model = info.serial;
        result.push_back(std::move(info));
    }
    return result;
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


bool AdbClient::RestartAdbServer() {
    std::string out;
    RunCommand(L"kill-server", out, 5000);
    Sleep(200);
    return RunCommand(L"start-server", out, 8000);
}

