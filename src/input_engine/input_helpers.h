#pragma once
#include "input_engine.h"
#include "scrcpy_session.h"
#include "d3d11_renderer.h"
#include "adb_client.h"
#include <cmath>
#include <fstream>
#include <sstream>
#include <ctime>
#include <algorithm>
#include <cctype>

namespace input_detail {

constexpr uint64_t kPointerMousePrimary = 1;
constexpr uint64_t kPointerWasdStick    = 10;
constexpr uint64_t kPointerMouseAim     = 11;
constexpr uint64_t kPointerFireTap      = 12;
constexpr uint64_t kPointerFreeLook     = 13;

constexpr uint8_t kActionDown = 0;
constexpr uint8_t kActionUp   = 1;
constexpr uint8_t kActionMove = 2;

std::string CurrentTimestampStr();
json::Value ProfileToJson(const ControlProfile& p);
ControlProfile JsonToProfile(const json::Value& obj, const std::string& fallbackName = "Custom");
void ComputeAimZoneBounds(float zoneX, float zoneY, float zoneW, float zoneH,
                          const AimPanShootConfig& cfg,
                          float& anchorX, float& anchorY,
                          float& minX, float& maxX,
                          float& minY, float& maxY);

} // namespace input_detail
