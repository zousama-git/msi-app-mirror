#pragma once
#include "adb_client.h"
#include <psapi.h>
#include <shlwapi.h>
#include <sstream>
#include <algorithm>
#include <filesystem>
#include <cctype>

namespace adb_detail {

std::wstring Utf8ToWide(const std::string& s);
bool RunCommandBinaryStdout(const std::wstring& adbPath, const std::wstring& args, std::vector<uint8_t>& outBytes, DWORD timeoutMs);
uint16_t ReadU16BE(const uint8_t* p);
uint32_t ReadU32BE(const uint8_t* p);

} // namespace adb_detail
