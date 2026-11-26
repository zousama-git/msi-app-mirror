#pragma once
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_5.h>
#include <wrl/client.h>
#include <cstdint>
#include <mutex>
#include <atomic>
#include <string>

struct VideoViewportRect {
    float x{0.0f};
    float y{0.0f};
    float width{0.0f};
    float height{0.0f};
};

class D3D11Renderer {
public:
    D3D11Renderer() = default;
    ~D3D11Renderer();

    bool Initialize(HWND viewportHwnd, uint32_t width, uint32_t height);
    void Shutdown();

    void Resize(uint32_t width, uint32_t height);
    void RenderFrame();

    // Zero-copy GPU NV12 texture submission from DXVA / Media Foundation
    void SubmitGpuNv12Frame(ID3D11Texture2D* srcTexture, UINT subresourceIndex, uint32_t videoW, uint32_t videoH);

    // CPU NV12 fallback submission
    void SubmitCpuNv12Frame(
        const uint8_t* yPlane, uint32_t yStride,
        const uint8_t* uvPlane, uint32_t uvStride,
        uint32_t videoW, uint32_t videoH);

    void ClearVideoStream();
    bool CaptureScreenshotPng(const std::wstring& filePath);
    void TrimGpuMemory();

    void SetEcoMode(bool enabled, int ecoFps);
    bool IsEcoMode() const { return m_ecoEnabled.load(); }
    int GetEcoFps() const { return m_ecoFps.load(); }

    ID3D11Device* GetDevice() const { return m_device.Get(); }
    std::wstring GetAdapterName() const { return m_adapterName; }
    double GetCurrentFps() const { return m_measuredFps.load(); }
    double GetVideoFps() const { return m_videoFps.load(); }
    bool HasVideoFrame() const { return m_hasVideoFrame.load(); }

    // Maps client coordinates inside viewport HWND to normalized [0..1] video coordinates
    bool MapPointToVideo(int clientX, int clientY, float& outNormX, float& outNormY) const;
    uint32_t GetVideoWidth() const { return m_videoWidth.load(); }
    uint32_t GetVideoHeight() const { return m_videoHeight.load(); }

private:
    bool CreateSwapChainResources(uint32_t width, uint32_t height);
    bool CompileShaders();
    bool EnsureNv12TextureLocked(uint32_t videoW, uint32_t videoH);
    VideoViewportRect ComputeAspectViewport(uint32_t canvasW, uint32_t canvasH, uint32_t vidW, uint32_t vidH) const;

    HWND m_hwnd{nullptr};
    mutable std::mutex m_mutex;

    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> m_swapChain;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_rtv;

    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vs;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_psNv12;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_psBackdrop;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_sampler;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_backdropCBuffer;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_nv12Tex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_srvY;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_srvUV;

    uint32_t m_width{1};
    uint32_t m_height{1};
    uint32_t m_nv12TexW{0};
    uint32_t m_nv12TexH{0};

    std::atomic<uint32_t> m_videoWidth{0};
    std::atomic<uint32_t> m_videoHeight{0};
    std::atomic<bool> m_hasVideoFrame{false};
    bool m_allowTearing{false};

    std::atomic<bool> m_ecoEnabled{false};
    std::atomic<int> m_ecoFps{5};
    ULONGLONG m_lastPresentTick{0};
    ULONGLONG m_fpsWindowStart{0};
    uint32_t m_framesInWindow{0};
    std::atomic<double> m_measuredFps{60.0};
    ULONGLONG m_videoFpsWindowStart{0};
    uint32_t m_videoFramesInWindow{0};
    std::atomic<double> m_videoFps{0.0};
    ULONGLONG m_startTick{0};

    std::wstring m_adapterName{L"Direct3D 11 Hardware Adapter"};
};
