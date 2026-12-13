#include "d3d11_renderer.h"
#include "app_paths.h"
#include <d3dcompiler.h>
#include <dxgi1_3.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <vector>
#include <fstream>

namespace {
void LogRendererErr(const char* step, HRESULT hr) {
    std::ofstream ofs(app_paths::GetWritableDataRoot() / L"startup_diag.log", std::ios::app);
    ofs << "[D3D11] " << step << " hr=0x" << std::hex << static_cast<unsigned long>(hr) << "\n";
}
}

using Microsoft::WRL::ComPtr;

namespace {

constexpr const char* kShaderSource = R"HLSL(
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

struct alignas(16) BackdropConstants {
    float resX;
    float resY;
    float timeSec;
    float connected;
};

} // namespace

D3D11Renderer::~D3D11Renderer() {
    Shutdown();
}

bool D3D11Renderer::Initialize(HWND viewportHwnd, uint32_t width, uint32_t height) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_hwnd = viewportHwnd;
    m_width = std::max(width, 1u);
    m_height = std::max(height, 1u);
    m_startTick = GetTickCount64();
    m_fpsWindowStart = m_startTick;
    m_videoFpsWindowStart = m_startTick;

    UINT createFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0
    };
    D3D_FEATURE_LEVEL achieved = D3D_FEATURE_LEVEL_11_0;

    HRESULT hr = D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        createFlags,
        levels,
        ARRAYSIZE(levels),
        D3D11_SDK_VERSION,
        &m_device,
        &achieved,
        &m_context);

    if (FAILED(hr)) {
        // Fallback without VIDEO_SUPPORT or WARP if needed
        hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_WARP,
            nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            levels,
            ARRAYSIZE(levels),
            D3D11_SDK_VERSION,
            &m_device,
            &achieved,
            &m_context);
        if (FAILED(hr)) return false;
    }

    // Enable thread-safe D3D11 access for concurrent Media Foundation decode + UI render
    ComPtr<ID3D10Multithread> mt;
    if (SUCCEEDED(m_device.As(&mt)) && mt) {
        mt->SetMultithreadProtected(TRUE);
    }

    // Query GPU adapter description & DXGI tearing capability
    ComPtr<IDXGIDevice> dxgiDevice;
    if (SUCCEEDED(m_device.As(&dxgiDevice))) {
        ComPtr<IDXGIAdapter> adapter;
        if (SUCCEEDED(dxgiDevice->GetAdapter(&adapter))) {
            DXGI_ADAPTER_DESC desc{};
            if (SUCCEEDED(adapter->GetDesc(&desc))) {
                m_adapterName = desc.Description;
            }
            ComPtr<IDXGIFactory5> factory5;
            if (SUCCEEDED(adapter->GetParent(IID_PPV_ARGS(&factory5))) && factory5) {
                BOOL allowTearing = FALSE;
                if (SUCCEEDED(factory5->CheckFeatureSupport(
                        DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allowTearing, sizeof(allowTearing)))) {
                    m_allowTearing = (allowTearing == TRUE);
                }
            }
        }
    }

    if (!CompileShaders()) { LogRendererErr("CompileShaders failed", E_FAIL); return false; }
    if (!CreateSwapChainResources(m_width, m_height)) { LogRendererErr("CreateSwapChainResources failed", E_FAIL); return false; }

    return true;
}

void D3D11Renderer::Shutdown() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_srvUV.Reset();
    m_srvY.Reset();
    m_nv12Tex.Reset();
    m_rtv.Reset();
    m_swapChain.Reset();
    m_backdropCBuffer.Reset();
    m_sampler.Reset();
    m_psBackdrop.Reset();
    m_psNv12.Reset();
    m_vs.Reset();
    m_context.Reset();
    m_device.Reset();
}

bool D3D11Renderer::CompileShaders() {
    ComPtr<ID3DBlob> vsBlob, psNv12Blob, psBackBlob, errBlob;
    UINT flags = D3DCOMPILE_OPTIMIZATION_LEVEL3;

    HRESULT hr = D3DCompile(kShaderSource, strlen(kShaderSource), "ViewportVS",
        nullptr, nullptr, "VSMain", "vs_5_0", flags, 0, &vsBlob, &errBlob);
    if (FAILED(hr)) {
        LogRendererErr(errBlob ? static_cast<const char*>(errBlob->GetBufferPointer()) : "VS compile", hr);
        return false;
    }

    hr = m_device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &m_vs);
    if (FAILED(hr)) { LogRendererErr("CreateVertexShader", hr); return false; }

    hr = D3DCompile(kShaderSource, strlen(kShaderSource), "ViewportPSNv12",
        nullptr, nullptr, "PSNv12", "ps_5_0", flags, 0, &psNv12Blob, &errBlob);
    if (FAILED(hr)) {
        LogRendererErr(errBlob ? static_cast<const char*>(errBlob->GetBufferPointer()) : "PSNv12 compile", hr);
        return false;
    }

    hr = m_device->CreatePixelShader(psNv12Blob->GetBufferPointer(), psNv12Blob->GetBufferSize(), nullptr, &m_psNv12);
    if (FAILED(hr)) { LogRendererErr("CreatePixelShader NV12", hr); return false; }

    hr = D3DCompile(kShaderSource, strlen(kShaderSource), "ViewportPSBackdrop",
        nullptr, nullptr, "PSBackdrop", "ps_5_0", flags, 0, &psBackBlob, &errBlob);
    if (FAILED(hr)) {
        LogRendererErr(errBlob ? static_cast<const char*>(errBlob->GetBufferPointer()) : "PSBackdrop compile", hr);
        return false;
    }

    hr = m_device->CreatePixelShader(psBackBlob->GetBufferPointer(), psBackBlob->GetBufferSize(), nullptr, &m_psBackdrop);
    if (FAILED(hr)) return false;

    D3D11_SAMPLER_DESC sampDesc{};
    sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.MaxLOD = D3D11_FLOAT32_MAX;
    hr = m_device->CreateSamplerState(&sampDesc, &m_sampler);
    if (FAILED(hr)) return false;

    D3D11_BUFFER_DESC cbDesc{};
    cbDesc.ByteWidth = sizeof(BackdropConstants);
    cbDesc.Usage = D3D11_USAGE_DYNAMIC;
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    hr = m_device->CreateBuffer(&cbDesc, nullptr, &m_backdropCBuffer);
    return SUCCEEDED(hr);
}

bool D3D11Renderer::CreateSwapChainResources(uint32_t width, uint32_t height) {
    m_width = std::max(width, 1u);
    m_height = std::max(height, 1u);

    if (!m_swapChain) {
        ComPtr<IDXGIDevice> dxgiDev;
        if (FAILED(m_device.As(&dxgiDev))) return false;
        ComPtr<IDXGIAdapter> adapter;
        if (FAILED(dxgiDev->GetAdapter(&adapter))) return false;
        ComPtr<IDXGIFactory2> factory2;
        if (FAILED(adapter->GetParent(IID_PPV_ARGS(&factory2)))) return false;

        DXGI_SWAP_CHAIN_DESC1 scDesc{};
        scDesc.Width = m_width;
        scDesc.Height = m_height;
        scDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        scDesc.SampleDesc.Count = 1;
        scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scDesc.BufferCount = 2;
        scDesc.Scaling = DXGI_SCALING_STRETCH;
        scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        scDesc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        scDesc.Flags = m_allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

        HRESULT hr = factory2->CreateSwapChainForHwnd(
            m_device.Get(), m_hwnd, &scDesc, nullptr, nullptr, &m_swapChain);
        if (FAILED(hr)) return false;

        factory2->MakeWindowAssociation(m_hwnd, DXGI_MWA_NO_ALT_ENTER);
    } else {
        m_rtv.Reset();
        UINT flags = m_allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
        HRESULT hr = m_swapChain->ResizeBuffers(2, m_width, m_height, DXGI_FORMAT_B8G8R8A8_UNORM, flags);
        if (FAILED(hr)) return false;
    }

    ComPtr<ID3D11Texture2D> backBuffer;
    if (FAILED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer)))) return false;
    return SUCCEEDED(m_device->CreateRenderTargetView(backBuffer.Get(), nullptr, &m_rtv));
}

void D3D11Renderer::Resize(uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_device) return;
    if (width == m_width && height == m_height && m_rtv) return;
    CreateSwapChainResources(width, height);
}

bool D3D11Renderer::EnsureNv12TextureLocked(uint32_t videoW, uint32_t videoH) {
    uint32_t alignedW = (videoW + 1u) & ~1u;
    uint32_t alignedH = (videoH + 1u) & ~1u;
    if (alignedW == 0 || alignedH == 0) return false;

    if (m_nv12Tex && m_nv12TexW == alignedW && m_nv12TexH == alignedH) {
        return true;
    }

    m_srvY.Reset();
    m_srvUV.Reset();
    m_nv12Tex.Reset();

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = alignedW;
    desc.Height = alignedH;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_NV12;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    if (FAILED(m_device->CreateTexture2D(&desc, nullptr, &m_nv12Tex))) {
        return false;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC srvYDesc{};
    srvYDesc.Format = DXGI_FORMAT_R8_UNORM;
    srvYDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvYDesc.Texture2D.MipLevels = 1;
    if (FAILED(m_device->CreateShaderResourceView(m_nv12Tex.Get(), &srvYDesc, &m_srvY))) {
        return false;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC srvUVDesc{};
    srvUVDesc.Format = DXGI_FORMAT_R8G8_UNORM;
    srvUVDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvUVDesc.Texture2D.MipLevels = 1;
    if (FAILED(m_device->CreateShaderResourceView(m_nv12Tex.Get(), &srvUVDesc, &m_srvUV))) {
        return false;
    }

    m_nv12TexW = alignedW;
    m_nv12TexH = alignedH;
    return true;
}

void D3D11Renderer::SubmitGpuNv12Frame(ID3D11Texture2D* srcTexture, UINT subresourceIndex, uint32_t videoW, uint32_t videoH) {
    if (!srcTexture || videoW == 0 || videoH == 0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_device || !m_context) return;

    D3D11_TEXTURE2D_DESC srcDesc{};
    srcTexture->GetDesc(&srcDesc);
    uint32_t copyW = std::min(videoW, srcDesc.Width) & ~1u;
    uint32_t copyH = std::min(videoH, srcDesc.Height) & ~1u;
    if (!EnsureNv12TextureLocked(copyW, copyH)) return;

    D3D11_BOX box{0, 0, 0, copyW, copyH, 1};
    m_context->CopySubresourceRegion(m_nv12Tex.Get(), 0, 0, 0, 0, srcTexture, subresourceIndex, &box);

    m_videoWidth.store(copyW);
    m_videoHeight.store(copyH);
    m_hasVideoFrame.store(true);

    m_videoFramesInWindow++;
    ULONGLONG now = GetTickCount64();
    if (now - m_videoFpsWindowStart >= 500) {
        double vfps = (static_cast<double>(m_videoFramesInWindow) * 1000.0) / static_cast<double>(now - m_videoFpsWindowStart);
        m_videoFps.store(vfps);
        m_videoFramesInWindow = 0;
        m_videoFpsWindowStart = now;
    }
}

void D3D11Renderer::SubmitCpuNv12Frame(
    const uint8_t* yPlane, uint32_t yStride,
    const uint8_t* uvPlane, uint32_t uvStride,
    uint32_t videoW, uint32_t videoH) {
    if (!yPlane || !uvPlane || videoW == 0 || videoH == 0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_device || !m_context) return;

    uint32_t copyW = videoW & ~1u;
    uint32_t copyH = videoH & ~1u;
    if (!EnsureNv12TextureLocked(copyW, copyH)) return;

    std::vector<uint8_t> packed(static_cast<size_t>(copyW) * copyH * 3 / 2);
    for (uint32_t r = 0; r < copyH; ++r) {
        memcpy(packed.data() + static_cast<size_t>(r) * copyW, yPlane + static_cast<size_t>(r) * yStride, copyW);
    }
    uint8_t* dstUV = packed.data() + static_cast<size_t>(copyW) * copyH;
    for (uint32_t r = 0; r < copyH / 2; ++r) {
        memcpy(dstUV + static_cast<size_t>(r) * copyW, uvPlane + static_cast<size_t>(r) * uvStride, copyW);
    }

    m_context->UpdateSubresource(m_nv12Tex.Get(), 0, nullptr, packed.data(), copyW, 0);
    m_videoWidth.store(copyW);
    m_videoHeight.store(copyH);
    m_hasVideoFrame.store(true);

    m_videoFramesInWindow++;
    ULONGLONG now = GetTickCount64();
    if (now - m_videoFpsWindowStart >= 500) {
        double vfps = (static_cast<double>(m_videoFramesInWindow) * 1000.0) / static_cast<double>(now - m_videoFpsWindowStart);
        m_videoFps.store(vfps);
        m_videoFramesInWindow = 0;
        m_videoFpsWindowStart = now;
    }
}

void D3D11Renderer::ClearVideoStream() {
    m_hasVideoFrame.store(false);
    m_videoFps.store(0.0);
}

VideoViewportRect D3D11Renderer::ComputeAspectViewport(uint32_t canvasW, uint32_t canvasH, uint32_t vidW, uint32_t vidH) const {
    VideoViewportRect r{0.0f, 0.0f, static_cast<float>(canvasW), static_cast<float>(canvasH)};
    if (canvasW == 0 || canvasH == 0 || vidW == 0 || vidH == 0) return r;

    float canvasAspect = static_cast<float>(canvasW) / static_cast<float>(canvasH);
    float vidAspect = static_cast<float>(vidW) / static_cast<float>(vidH);

    if (vidAspect > canvasAspect) {
        r.width = static_cast<float>(canvasW);
        r.height = r.width / vidAspect;
        r.x = 0.0f;
        r.y = (static_cast<float>(canvasH) - r.height) * 0.5f;
    } else {
        r.height = static_cast<float>(canvasH);
        r.width = r.height * vidAspect;
        r.y = 0.0f;
        r.x = (static_cast<float>(canvasW) - r.width) * 0.5f;
    }
    return r;
}

bool D3D11Renderer::MapPointToVideo(int clientX, int clientY, float& outNormX, float& outNormY) const {
    uint32_t vidW = m_videoWidth.load();
    uint32_t vidH = m_videoHeight.load();
    uint32_t canvasW = m_width;
    uint32_t canvasH = m_height;
    if (canvasW == 0 || canvasH == 0) return false;

    if (!m_hasVideoFrame.load() || vidW == 0 || vidH == 0) {
        outNormX = std::clamp(static_cast<float>(clientX) / static_cast<float>(canvasW), 0.0f, 1.0f);
        outNormY = std::clamp(static_cast<float>(clientY) / static_cast<float>(canvasH), 0.0f, 1.0f);
        return true;
    }

    VideoViewportRect vp = ComputeAspectViewport(canvasW, canvasH, vidW, vidH);
    if (vp.width <= 1.0f || vp.height <= 1.0f) return false;

    float relX = (static_cast<float>(clientX) - vp.x) / vp.width;
    float relY = (static_cast<float>(clientY) - vp.y) / vp.height;
    if (relX < 0.0f || relX > 1.0f || relY < 0.0f || relY > 1.0f) {
        outNormX = std::clamp(relX, 0.0f, 1.0f);
        outNormY = std::clamp(relY, 0.0f, 1.0f);
        return false; // Outside active letterbox area
    }
    outNormX = relX;
    outNormY = relY;
    return true;
}

void D3D11Renderer::SetEcoMode(bool enabled, int ecoFps) {
    m_ecoEnabled.store(enabled);
    m_ecoFps.store(std::clamp(ecoFps, 1, 30));
}

void D3D11Renderer::RenderFrame() {
    ULONGLONG now = GetTickCount64();
    if (m_ecoEnabled.load()) {
        int fps = std::clamp(m_ecoFps.load(), 1, 30);
        ULONGLONG minDeltaMs = static_cast<ULONGLONG>(1000 / fps);
        if (now - m_lastPresentTick < minDeltaMs) {
            return;
        }
    }
    m_lastPresentTick = now;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_device || !m_context || !m_swapChain || !m_rtv) return;

    const float clearBlack[4] = {0.043f, 0.047f, 0.062f, 1.0f};
    m_context->ClearRenderTargetView(m_rtv.Get(), clearBlack);

    ID3D11RenderTargetView* rtvs[] = {m_rtv.Get()};
    m_context->OMSetRenderTargets(1, rtvs, nullptr);
    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_context->IASetInputLayout(nullptr);
    m_context->VSSetShader(m_vs.Get(), nullptr, 0);

    ID3D11SamplerState* samplers[] = {m_sampler.Get()};
    m_context->PSSetSamplers(0, 1, samplers);

    if (m_hasVideoFrame.load() && m_srvY && m_srvUV) {
        VideoViewportRect vp = ComputeAspectViewport(m_width, m_height, m_videoWidth.load(), m_videoHeight.load());
        D3D11_VIEWPORT d3dvp{};
        d3dvp.TopLeftX = vp.x;
        d3dvp.TopLeftY = vp.y;
        d3dvp.Width = vp.width;
        d3dvp.Height = vp.height;
        d3dvp.MinDepth = 0.0f;
        d3dvp.MaxDepth = 1.0f;
        m_context->RSSetViewports(1, &d3dvp);

        ID3D11ShaderResourceView* srvs[] = {m_srvY.Get(), m_srvUV.Get()};
        m_context->PSSetShader(m_psNv12.Get(), nullptr, 0);
        m_context->PSSetShaderResources(0, 2, srvs);
        m_context->Draw(3, 0);

        ID3D11ShaderResourceView* nullSrvs[] = {nullptr, nullptr};
        m_context->PSSetShaderResources(0, 2, nullSrvs);
    } else {
        D3D11_VIEWPORT d3dvp{0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height), 0.0f, 1.0f};
        m_context->RSSetViewports(1, &d3dvp);

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(m_context->Map(m_backdropCBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            auto* cb = static_cast<BackdropConstants*>(mapped.pData);
            cb->resX = static_cast<float>(m_width);
            cb->resY = static_cast<float>(m_height);
            cb->timeSec = static_cast<float>(now - m_startTick) * 0.001f;
            cb->connected = 0.0f;
            m_context->Unmap(m_backdropCBuffer.Get(), 0);
        }

        ID3D11Buffer* cbs[] = {m_backdropCBuffer.Get()};
        m_context->PSSetConstantBuffers(0, 1, cbs);
        m_context->PSSetShader(m_psBackdrop.Get(), nullptr, 0);
        m_context->Draw(3, 0);
    }

    UINT syncInterval = m_ecoEnabled.load() ? 1 : (m_allowTearing ? 0 : 1);
    UINT presentFlags = (syncInterval == 0 && m_allowTearing) ? DXGI_PRESENT_ALLOW_TEARING : 0;
    m_swapChain->Present(syncInterval, presentFlags);

    m_framesInWindow++;
    if (now - m_fpsWindowStart >= 500) {
        double fps = (static_cast<double>(m_framesInWindow) * 1000.0) / static_cast<double>(now - m_fpsWindowStart);
        m_measuredFps.store(fps);
        m_framesInWindow = 0;
        m_fpsWindowStart = now;
    }
}

bool D3D11Renderer::CaptureScreenshotPng(const std::wstring& filePath) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_device || !m_context || !m_swapChain) return false;

    ComPtr<ID3D11Texture2D> backBuffer;
    if (FAILED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer)))) return false;

    D3D11_TEXTURE2D_DESC desc{};
    backBuffer->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;

    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(m_device->CreateTexture2D(&desc, nullptr, &staging))) return false;
    m_context->CopyResource(staging.Get(), backBuffer.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(m_context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;

    bool ok = false;
    ComPtr<IWICImagingFactory> wic;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
        ComPtr<IWICStream> stream;
        if (SUCCEEDED(wic->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromFilename(filePath.c_str(), GENERIC_WRITE))) {
            ComPtr<IWICBitmapEncoder> encoder;
            if (SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
                SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) {
                ComPtr<IWICBitmapFrameEncode> frame;
                if (SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
                    SUCCEEDED(frame->Initialize(nullptr))) {
                    frame->SetSize(desc.Width, desc.Height);
                    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
                    frame->SetPixelFormat(&pf);
                    UINT bufSize = mapped.RowPitch * desc.Height;
                    if (SUCCEEDED(frame->WritePixels(desc.Height, mapped.RowPitch, bufSize, static_cast<BYTE*>(mapped.pData))) &&
                        SUCCEEDED(frame->Commit()) &&
                        SUCCEEDED(encoder->Commit())) {
                        ok = true;
                    }
                }
            }
        }
    }

    m_context->Unmap(staging.Get(), 0);
    return ok;
}

void D3D11Renderer::TrimGpuMemory() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_device) return;
    ComPtr<IDXGIDevice3> dxgi3;
    if (SUCCEEDED(m_device.As(&dxgi3)) && dxgi3) {
        dxgi3->Trim();
    }
}
