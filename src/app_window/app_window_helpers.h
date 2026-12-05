#pragma once
#include "app_window.h"
#include "version.h"
#include "d3d11_renderer.h"
#include "h264_decoder.h"
#include "adb_client.h"
#include "scrcpy_session.h"
#include "input_engine.h"
#include "webview_host.h"

#include <windowsx.h>
#include <dwmapi.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <mmsystem.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <winhttp.h>
#include <objidl.h>
#include <gdiplus.h>
#include <wincodec.h>
#include <filesystem>
#include <fstream>
#include <ctime>
#include <cmath>
#include <algorithm>
#include <cctype>

namespace appwin_detail {

constexpr UINT WM_APP_POST_JSON = WM_APP + 10;
constexpr int kTopBarLogicalH = 32;
constexpr int kSidebarLogicalW = 32;
constexpr int kResizeBorderLogical = 5;

std::string WideToUtf8(const std::wstring& w);
std::wstring Utf8ToWide(const std::string& s);
std::wstring TimestampFilename(const wchar_t* prefix, const wchar_t* ext);
bool SaveHbitmapToPng(HBITMAP hbm, UINT width, UINT height, const std::wstring& path);
void PlayShutterSound();
int ParseBitrateBps(const std::string& txt);
json::Value DefaultSettingsJson();
HCURSOR CreateMsiRedCursor();
bool IsFpsPackageOrLabel(const std::string& pkg, const std::string& label);

} // namespace appwin_detail
