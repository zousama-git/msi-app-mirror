#pragma once
#include "scrcpy_session.h"
#include "adb_client.h"
#include "d3d11_renderer.h"
#include "h264_decoder.h"
#include "mp4_recorder.h"
#include <mmsystem.h>
#include <shlwapi.h>
#include <algorithm>
#include <filesystem>
#include <vector>

namespace scrcpy_detail {

bool RecvExact(SOCKET s, uint8_t* dst, size_t len);
uint32_t ReadBE32(const uint8_t* p);
uint64_t ReadBE64(const uint8_t* p);
void WriteBE16(uint8_t* p, uint16_t v);
void WriteBE32(uint8_t* p, uint32_t v);
void WriteBE64(uint8_t* p, uint64_t v);
SOCKET ConnectLoopback(uint16_t port);
std::wstring LocateServerPayload();

} // namespace scrcpy_detail
