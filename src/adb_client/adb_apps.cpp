#include "adb_client/adb_helpers.h"

namespace fs = std::filesystem;
using namespace adb_detail;

std::vector<AndroidAppInfo> AdbClient::FetchInstalledAppsWithIcons(
    const std::string& serial,
    const std::wstring& serverJarPath,
    const std::wstring& iconOutputDir) {
    std::vector<AndroidAppInfo> apps;
    if (serial.empty()) return apps;
    if (m_adbPath.empty() && !FindAdbExecutable()) return apps;

    const std::string remoteJar = "/data/local/tmp/scrcpy-server.jar";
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
                iconRel = "app_icons/" + pkg + ".png";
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


bool AdbClient::SendFileToDevice(const std::string& serial, const std::wstring& localPath, std::string& outRemotePath) {
    if (serial.empty() || localPath.empty()) return false;
    fs::path p(localPath);
    auto u8 = p.filename().u8string();
    std::string filename(u8.begin(), u8.end());
    if (filename.empty()) filename = "transferred_file";
    outRemotePath = "/sdcard/Download/" + filename;
    return PushFile(serial, localPath, outRemotePath);
}


