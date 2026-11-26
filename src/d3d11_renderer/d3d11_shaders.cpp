#include "d3d11_renderer/d3d11_helpers.h"

namespace d3d_detail {
void LogRendererErr(const char* step, HRESULT hr) {
    std::ofstream ofs("startup_diag.log", std::ios::app);
    ofs << "[D3D11] " << step << " hr=0x" << std::hex << static_cast<unsigned long>(hr) << "\n";
}

const char* const kShaderSource = R"HLSL(
cbuffer BackdropParams : register(b0) {
    float2 uResolution;
    float  uTime;
    float  uConnected;
};

struct VSOut {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};

VSOut VSMain(uint id : SV_VertexID) {
    VSOut o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.uv = uv;
    return o;
}

Texture2D<float>  TexY  : register(t0);
Texture2D<float2> TexUV : register(t1);
SamplerState      Samp  : register(s0);

float4 PSNv12(VSOut i) : SV_TARGET {
    float y  = TexY.Sample(Samp, i.uv);
    float2 uv = TexUV.Sample(Samp, i.uv) - float2(0.5, 0.5);

    // BT.709 limited/full hybrid gaming conversion for crisp contrast
    float yAdj = saturate((y - 0.062745) * 1.164383);
    float r = yAdj + 1.792741 * uv.y;
    float g = yAdj - 0.213249 * uv.x - 0.532909 * uv.y;
    float b = yAdj + 2.112402 * uv.x;
    return float4(saturate(float3(r, g, b)), 1.0);
}

float4 PSBackdrop(VSOut i) : SV_TARGET {
    float2 p = (i.uv - 0.5) * float2(uResolution.x / max(uResolution.y, 1.0), 1.0);
    float dist = length(p);

    // MSI dark carbon slate base (#14161D -> #0B0C10 vignette)
    float3 baseCol = lerp(float3(0.090, 0.098, 0.125), float3(0.043, 0.047, 0.062), saturate(dist * 1.15));

    // Subtle precision dot matrix grid
    float2 gridPx = i.uv * uResolution;
    float2 cell = abs(frac(gridPx / 32.0 - 0.5) - 0.5) * 32.0;
    float dotMask = 1.0 - smoothstep(0.8, 1.8, length(cell - 16.0));
    baseCol += float3(0.025, 0.028, 0.038) * dotMask * (1.0 - saturate(dist * 1.1));

    // Subtle breathing MSI crimson-indigo ambient aura in center when awaiting stream
    float pulse = 0.5 + 0.5 * sin(uTime * 1.8);
    float ring = exp(-dist * 5.2) * (0.045 + 0.025 * pulse);
    float3 accent = lerp(float3(0.92, 0.17, 0.26), float3(0.36, 0.31, 0.96), saturate(i.uv.x));
    baseCol += accent * ring;

    // Crisp subtle phone-frame standby silhouette in center
    float2 aspectBox = float2(0.11, 0.20);
    float2 d = abs(p) - aspectBox;
    float sdf = length(max(d, 0.0)) + min(max(d.x, d.y), 0.0);
    float border = smoothstep(0.0035, 0.0012, abs(sdf + 0.008));
    baseCol = lerp(baseCol, lerp(float3(0.27, 0.29, 0.34), accent, 0.35 * pulse), border * 0.55);

    // Center signal pulse dot
    float centerDot = 1.0 - smoothstep(0.006, 0.009, dist);
    baseCol = lerp(baseCol, float3(0.92, 0.17, 0.26), centerDot * (0.55 + 0.45 * pulse));

    return float4(baseCol, 1.0);
}
)HLSL";
} // namespace d3d_detail
