#include "d3d11_renderer/d3d11_helpers.h"

using Microsoft::WRL::ComPtr;
using namespace d3d_detail;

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

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    D3D_FEATURE_LEVEL obtained = D3D_FEATURE_LEVEL_11_0;

    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
        &m_device, &obtained, &m_context);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
            levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
            &m_device, &obtained, &m_context);
        if (FAILED(hr)) {
            LogRendererErr("D3D11CreateDevice", hr);
            return false;
        }
    }

    ComPtr<ID3D11Multithread> mt;
    if (SUCCEEDED(m_device.As(&mt)) && mt) {
        mt->SetMultithreadProtected(TRUE);
    }

    ComPtr<IDXGIDevice> dxgiDev;
    if (SUCCEEDED(m_device.As(&dxgiDev)) && dxgiDev) {
        ComPtr<IDXGIAdapter> adapter;
        if (SUCCEEDED(dxgiDev->GetAdapter(&adapter)) && adapter) {
            DXGI_ADAPTER_DESC desc{};
            if (SUCCEEDED(adapter->GetDesc(&desc))) {
                m_adapterName = desc.Description;
            }
        }
    }

    if (!CompileShaders()) return false;
    return CreateSwapChainResources(m_width, m_height);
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
    HRESULT hr = D3DCompile(kShaderSource, strlen(kShaderSource), "d3d11_shaders", nullptr, nullptr,
                            "VSMain", "vs_5_0", 0, 0, &vsBlob, &errBlob);
    if (FAILED(hr)) { LogRendererErr("CompileVS", hr); return false; }

    hr = D3DCompile(kShaderSource, strlen(kShaderSource), "d3d11_shaders", nullptr, nullptr,
                    "PSNv12", "ps_5_0", 0, 0, &psNv12Blob, &errBlob);
    if (FAILED(hr)) { LogRendererErr("CompilePSNv12", hr); return false; }

    hr = D3DCompile(kShaderSource, strlen(kShaderSource), "d3d11_shaders", nullptr, nullptr,
                    "PSBackdrop", "ps_5_0", 0, 0, &psBackBlob, &errBlob);
    if (FAILED(hr)) { LogRendererErr("CompilePSBackdrop", hr); return false; }

    if (FAILED(m_device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &m_vs))) return false;
    if (FAILED(m_device->CreatePixelShader(psNv12Blob->GetBufferPointer(), psNv12Blob->GetBufferSize(), nullptr, &m_psNv12))) return false;
    if (FAILED(m_device->CreatePixelShader(psBackBlob->GetBufferPointer(), psBackBlob->GetBufferSize(), nullptr, &m_psBackdrop))) return false;

    D3D11_SAMPLER_DESC samp{};
    samp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samp.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(m_device->CreateSamplerState(&samp, &m_sampler))) return false;

    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = sizeof(BackdropConstants);
    cbd.Usage = D3D11_USAGE_DEFAULT;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    return SUCCEEDED(m_device->CreateBuffer(&cbd, nullptr, &m_backdropCBuffer));
}

bool D3D11Renderer::CreateSwapChainResources(uint32_t width, uint32_t height) {
    ComPtr<IDXGIDevice> dxgiDev;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(m_device.As(&dxgiDev)) || FAILED(dxgiDev->GetAdapter(&adapter)) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) {
        return false;
    }

    ComPtr<IDXGIFactory5> factory5;
    if (SUCCEEDED(factory.As(&factory5)) && factory5) {
        BOOL tearing = FALSE;
        if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing)))) {
            m_allowTearing = (tearing == TRUE);
        }
    }

    DXGI_SWAP_CHAIN_DESC1 scDesc{};
    scDesc.Width = width;
    scDesc.Height = height;
    scDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scDesc.SampleDesc.Count = 1;
    scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scDesc.BufferCount = 2;
    scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scDesc.Flags = m_allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

    HRESULT hr = factory->CreateSwapChainForHwnd(m_device.Get(), m_hwnd, &scDesc, nullptr, nullptr, &m_swapChain);
    if (FAILED(hr)) {
        LogRendererErr("CreateSwapChainForHwnd", hr);
        return false;
    }

    ComPtr<ID3D11Texture2D> backBuf;
    if (FAILED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuf)))) return false;
    return SUCCEEDED(m_device->CreateRenderTargetView(backBuf.Get(), nullptr, &m_rtv));
}

void D3D11Renderer::Resize(uint32_t width, uint32_t height) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_swapChain || width == 0 || height == 0) return;
    if (m_width == width && m_height == height) return;
    m_width = width;
    m_height = height;
    m_rtv.Reset();
    UINT flags = m_allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    if (SUCCEEDED(m_swapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, flags))) {
        ComPtr<ID3D11Texture2D> backBuf;
        if (SUCCEEDED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuf)))) {
            m_device->CreateRenderTargetView(backBuf.Get(), nullptr, &m_rtv);
        }
    }
}
