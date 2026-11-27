#pragma once
#include <windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wrl/client.h>
#include <cstdint>
#include <vector>

class D3D11Renderer;

class H264Decoder {
public:
    H264Decoder() = default;
    ~H264Decoder();

    bool Initialize(D3D11Renderer* renderer, uint32_t initialWidth, uint32_t initialHeight);
    void Shutdown();

    // Decodes an Annex-B H.264 access unit (config SPS/PPS or coded slice) and submits NV12 to D3D11Renderer
    bool DecodePacket(const uint8_t* data, size_t size, int64_t ptsUs, bool isConfig);

private:
    bool ConfigureOutputType();
    void DrainOutputFrames();

    D3D11Renderer* m_renderer{nullptr};
    Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> m_dxgiManager;
    Microsoft::WRL::ComPtr<IMFTransform> m_decoder;
    UINT m_resetToken{0};
    bool m_mfStarted{false};
    bool m_d3dAware{false};
    uint32_t m_outWidth{0};
    uint32_t m_outHeight{0};
    int m_consecutiveErrors{0};
    std::vector<uint8_t> m_configCache;
};
