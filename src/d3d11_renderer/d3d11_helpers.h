#pragma once
#include "d3d11_renderer.h"
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <dxgi1_3.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <vector>
#include <fstream>

namespace d3d_detail {

void LogRendererErr(const char* step, HRESULT hr);
extern const char* const kShaderSource;

struct alignas(16) BackdropConstants {
    float resX;
    float resY;
    float timeSec;
    float connected;
};

} // namespace d3d_detail
