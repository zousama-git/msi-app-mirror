#pragma once

#include <windows.h>
#include <shlwapi.h>
#include <filesystem>
#include <string>

namespace app_paths {

inline std::filesystem::path GetExeDir() {
    wchar_t exeDir[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exeDir, MAX_PATH);
    PathRemoveFileSpecW(exeDir);
    return std::filesystem::path(exeDir);
}

inline bool IsDirectoryWritable(const std::filesystem::path& dir) {
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
        return false;
    }
    const std::filesystem::path probe =
        dir / (L".write_probe_" + std::to_wstring(GetCurrentProcessId()) + L".tmp");
    HANDLE h = CreateFileW(
        probe.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    CloseHandle(h);
    return true;
}

// Returns exeDir when writable (dev/portable/per-user install) or
// %LOCALAPPDATA%\MSIAppMirror when installed to a read-only folder such as Program Files.
inline std::filesystem::path GetWritableDataRoot() {
    static const std::filesystem::path cached = []() -> std::filesystem::path {
        const std::filesystem::path exeDir = GetExeDir();
        if (IsDirectoryWritable(exeDir)) {
            return exeDir;
        }
        wchar_t localAppData[MAX_PATH]{};
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH) > 0) {
            std::filesystem::path root = std::filesystem::path(localAppData) / L"MSIAppMirror";
            std::error_code ec;
            std::filesystem::create_directories(root, ec);
            return root;
        }
        return exeDir;
    }();
    return cached;
}

} // namespace app_paths
