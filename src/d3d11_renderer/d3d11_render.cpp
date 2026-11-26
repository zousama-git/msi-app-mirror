#include "d3d11_renderer/d3d11_helpers.h"

using Microsoft::WRL::ComPtr;
using namespace d3d_detail;

bool D3D11Renderer::EnsureNv12TextureLocked(uint32_t videoW, uint32_t videoH) {
    if (m_nv12Tex && m_nv12TexW == videoW && m_nv12TexH == videoH) return true;
    m_srvUV.Reset();
    m_srvY.Reset();
    m_nv12Tex.Reset();

    D3D11_TEXTURE2D_DESC td{};
    td.Width = videoW;
    td.Height = videoH;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_NV12;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(m_device->CreateTexture2D(&td, nullptr, &m_nv12Tex))) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC yDesc{};
    yDesc.Format = DXGI_FORMAT_R8_UNORM;
    yDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    yDesc.Texture2D.MipLevels = 1;
    if (FAILED(m_device->CreateShaderResourceView(m_nv12Tex.Get(), &yDesc, &m_srvY))) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC uvDesc{};
    uvDesc.Format = DXGI_FORMAT_R8G8_UNORM;
    uvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    uvDesc.Texture2D.MipLevels = 1;
    if (FAILED(m_device->CreateShaderResourceView(m_nv12Tex.Get(), &uvDesc, &m_srvUV))) return false;

    m_nv12TexW = videoW;
    m_nv12TexH = videoH;
    return true;
}

void D3D11Renderer::SubmitGpuNv12Frame(ID3D11Texture2D* srcTexture, UINT subresourceIndex, uint32_t videoW, uint32_t videoH) {
    if (!srcTexture || videoW == 0 || videoH == 0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_device || !m_context) return;
    if (!EnsureNv12TextureLocked(videoW, videoH)) return;
    m_context->CopySubresourceRegion(m_nv12Tex.Get(), 0, 0, 0, 0, srcTexture, subresourceIndex, nullptr);
    m_videoWidth.store(videoW);
    m_videoHeight.store(videoH);
    m_hasVideoFrame.store(true);
    ++m_videoFramesInWindow;
}

void D3D11Renderer::SubmitCpuNv12Frame(
    const uint8_t* yPlane, uint32_t yStride,
    const uint8_t* uvPlane, uint32_t uvStride,
    uint32_t videoW, uint32_t videoH) {
    if (!yPlane || !uvPlane || videoW == 0 || videoH == 0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_device || !m_context) return;
    if (!EnsureNv12TextureLocked(videoW, videoH)) return;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = videoW;
    td.Height = videoH;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_NV12;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(m_device->CreateTexture2D(&td, nullptr, &staging))) return;

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(m_context->Map(staging.Get(), 0, D3D11_MAP_WRITE, 0, &mapped))) {
        uint8_t* dstY = static_cast<uint8_t*>(mapped.pData);
        for (uint32_t r = 0; r < videoH; ++r) {
            memcpy(dstY + r * mapped.RowPitch, yPlane + r * yStride, videoW);
        }
        uint8_t* dstUV = dstY + mapped.RowPitch * videoH;
        for (uint32_t r = 0; r < videoH / 2; ++r) {
            memcpy(dstUV + r * mapped.RowPitch, uvPlane + r * uvStride, videoW);
        }
        m_context->Unmap(staging.Get(), 0);
        m_context->CopyResource(m_nv12Tex.Get(), staging.Get());
        m_videoWidth.store(videoW);
        m_videoHeight.store(videoH);
        m_hasVideoFrame.store(true);
        ++m_videoFramesInWindow;
    }
}

void D3D11Renderer::ClearVideoStream() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_hasVideoFrame.store(false);
    m_videoWidth.store(0);
    m_videoHeight.store(0);
    m_videoFps.store(0.0);
}

VideoViewportRect D3D11Renderer::ComputeAspectViewport(uint32_t canvasW, uint32_t canvasH, uint32_t vidW, uint32_t vidH) const {
    VideoViewportRect rc{};
    if (canvasW == 0 || canvasH == 0 || vidW == 0 || vidH == 0) {
        rc.width = static_cast<float>(canvasW);
        rc.height = static_cast<float>(canvasH);
        return rc;
    }
    float canvasAsp = static_cast<float>(canvasW) / static_cast<float>(canvasH);
    float vidAsp = static_cast<float>(vidW) / static_cast<float>(vidH);
    if (vidAsp > canvasAsp) {
        rc.width = static_cast<float>(canvasW);
        rc.height = rc.width / vidAsp;
        rc.x = 0.0f;
        rc.y = (static_cast<float>(canvasH) - rc.height) * 0.5f;
    } else {
        rc.height = static_cast<float>(canvasH);
        rc.width = rc.height * vidAsp;
        rc.y = 0.0f;
        rc.x = (static_cast<float>(canvasW) - rc.width) * 0.5f;
    }
    return rc;
}

bool D3D11Renderer::MapPointToVideo(int clientX, int clientY, float& outNormX, float& outNormY) const {
    uint32_t vw = m_videoWidth.load();
    uint32_t vh = m_videoHeight.load();
    if (vw == 0 || vh == 0) return false;
    VideoViewportRect vp = ComputeAspectViewport(m_width, m_height, vw, vh);
    if (vp.width <= 1.0f || vp.height <= 1.0f) return false;
    float nx = (static_cast<float>(clientX) - vp.x) / vp.width;
    float ny = (static_cast<float>(clientY) - vp.y) / vp.height;
    outNormX = std::clamp(nx, 0.0f, 1.0f);
    outNormY = std::clamp(ny, 0.0f, 1.0f);
    return true;
}

void D3D11Renderer::SetEcoMode(bool enabled, int ecoFps) {
    m_ecoEnabled.store(enabled);
    m_ecoFps.store(std::clamp(ecoFps, 1, 60));
}

void D3D11Renderer::RenderFrame() {
    ULONGLONG now = GetTickCount64();
    if (m_ecoEnabled.load()) {
        ULONGLONG minInterval = static_cast<ULONGLONG>(1000 / std::max(1, m_ecoFps.load()));
        if (now - m_lastPresentTick < minInterval) return;
    }
    m_lastPresentTick = now;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_context || !m_swapChain || !m_rtv) return;

    const float clearCol[4] = {0.043f, 0.047f, 0.062f, 1.0f};
    m_context->ClearRenderTargetView(m_rtv.Get(), clearCol);
    ID3D11RenderTargetView* rtvs[] = { m_rtv.Get() };
    m_context->OMSetRenderTargets(1, rtvs, nullptr);

    D3D11_VIEWPORT fullVp{0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height), 0.0f, 1.0f};
    m_context->RSSetViewports(1, &fullVp);
    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_context->VSSetShader(m_vs.Get(), nullptr, 0);

    BackdropConstants cb{};
    cb.resX = static_cast<float>(m_width);
    cb.resY = static_cast<float>(m_height);
    cb.timeSec = static_cast<float>(now - m_startTick) * 0.001f;
    cb.connected = m_hasVideoFrame.load() ? 1.0f : 0.0f;
    m_context->UpdateSubresource(m_backdropCBuffer.Get(), 0, nullptr, &cb, 0, 0);
    ID3D11Buffer* cbs[] = { m_backdropCBuffer.Get() };
    m_context->PSSetConstantBuffers(0, 1, cbs);
    m_context->PSSetShader(m_psBackdrop.Get(), nullptr, 0);
    m_context->Draw(3, 0);

    if (m_hasVideoFrame.load() && m_srvY && m_srvUV) {
        VideoViewportRect vpRect = ComputeAspectViewport(m_width, m_height, m_videoWidth.load(), m_videoHeight.load());
        D3D11_VIEWPORT vidVp{vpRect.x, vpRect.y, vpRect.width, vpRect.height, 0.0f, 1.0f};
        m_context->RSSetViewports(1, &vidVp);
        ID3D11ShaderResourceView* srvs[] = { m_srvY.Get(), m_srvUV.Get() };
        ID3D11SamplerState* samps[] = { m_sampler.Get() };
        m_context->PSSetShaderResources(0, 2, srvs);
        m_context->PSSetSamplers(0, 1, samps);
        m_context->PSSetShader(m_psNv12.Get(), nullptr, 0);
        m_context->Draw(3, 0);
        ID3D11ShaderResourceView* nullSrvs[2] = {nullptr, nullptr};
        m_context->PSSetShaderResources(0, 2, nullSrvs);
    }

    UINT syncInterval = m_ecoEnabled.load() ? 1 : 0;
    UINT presentFlags = (syncInterval == 0 && m_allowTearing) ? DXGI_PRESENT_ALLOW_TEARING : 0;
    m_swapChain->Present(syncInterval, presentFlags);

    ++m_framesInWindow;
    if (now - m_fpsWindowStart >= 500) {
        double dt = static_cast<double>(now - m_fpsWindowStart) / 1000.0;
        m_measuredFps.store(static_cast<double>(m_framesInWindow) / std::max(dt, 0.01));
        m_framesInWindow = 0;
        m_fpsWindowStart = now;
    }
    if (now - m_videoFpsWindowStart >= 500) {
        double dt = static_cast<double>(now - m_videoFpsWindowStart) / 1000.0;
        m_videoFps.store(static_cast<double>(m_videoFramesInWindow) / std::max(dt, 0.01));
        m_videoFramesInWindow = 0;
        m_videoFpsWindowStart = now;
    }
}

bool D3D11Renderer::CaptureScreenshotPng(const std::wstring& filePath) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_device || !m_context || !m_swapChain) return false;
    ComPtr<ID3D11Texture2D> backBuf;
    if (FAILED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuf)))) return false;

    D3D11_TEXTURE2D_DESC desc{};
    backBuf->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;

    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(m_device->CreateTexture2D(&desc, nullptr, &staging))) return false;
    m_context->CopyResource(staging.Get(), backBuf.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(m_context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;

    ComPtr<IWICImagingFactory> wic;
    bool ok = false;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapEncoder> enc;
        ComPtr<IWICBitmapFrameEncode> frame;
        if (SUCCEEDED(wic->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromFilename(filePath.c_str(), GENERIC_WRITE)) &&
            SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
            SUCCEEDED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
            SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) &&
            SUCCEEDED(frame->Initialize(nullptr))) {
            frame->SetSize(desc.Width, desc.Height);
            WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
            frame->SetPixelFormat(&pf);
            frame->WritePixels(desc.Height, mapped.RowPitch, mapped.RowPitch * desc.Height, static_cast<BYTE*>(mapped.pData));
            ok = SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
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
