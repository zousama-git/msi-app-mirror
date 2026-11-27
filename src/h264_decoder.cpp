#include "h264_decoder.h"
#include "d3d11_renderer.h"
#include <mferror.h>
#include <codecapi.h>
#include <wmcodecdsp.h>

using Microsoft::WRL::ComPtr;

namespace {
// CLSID_CMSH264DecoderMFT: {62CE7E72-4C71-4D20-B15D-452831A87D9D}
static constexpr GUID kCLSID_CMSH264DecoderMFT =
    {0x62ce7e72, 0x4c71, 0x4d20, {0xb1, 0x5d, 0x45, 0x28, 0x31, 0xa8, 0x7d, 0x9d}};
} // namespace

H264Decoder::~H264Decoder() {
    Shutdown();
}

bool H264Decoder::Initialize(D3D11Renderer* renderer, uint32_t initialWidth, uint32_t initialHeight) {
    Shutdown();
    if (!renderer || !renderer->GetDevice()) return false;
    m_renderer = renderer;

    if (FAILED(MFStartup(MF_VERSION))) {
        return false;
    }
    m_mfStarted = true;

    HRESULT hr = CoCreateInstance(
        kCLSID_CMSH264DecoderMFT,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&m_decoder));
    if (FAILED(hr) || !m_decoder) {
        return false;
    }

    // Enable zero-frame-delay low-latency gaming decode mode
    ComPtr<IMFAttributes> attrs;
    if (SUCCEEDED(m_decoder->GetAttributes(&attrs)) && attrs) {
        UINT32 d3dAware = 0;
        if (SUCCEEDED(attrs->GetUINT32(MF_SA_D3D11_AWARE, &d3dAware)) && d3dAware != 0) {
            if (SUCCEEDED(MFCreateDXGIDeviceManager(&m_resetToken, &m_dxgiManager)) &&
                SUCCEEDED(m_dxgiManager->ResetDevice(renderer->GetDevice(), m_resetToken))) {
                if (SUCCEEDED(m_decoder->ProcessMessage(
                        MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(m_dxgiManager.Get())))) {
                    m_d3dAware = true;
                }
            }
        }
        attrs->SetUINT32(CODECAPI_AVLowLatencyMode, TRUE);
    }

    ComPtr<ICodecAPI> codecApi;
    if (SUCCEEDED(m_decoder.As(&codecApi)) && codecApi) {
        VARIANT var{};
        var.vt = VT_BOOL;
        var.boolVal = VARIANT_TRUE;
        codecApi->SetValue(&CODECAPI_AVLowLatencyMode, &var);
    }

    // Set H.264 input media type
    ComPtr<IMFMediaType> inType;
    if (FAILED(MFCreateMediaType(&inType))) return false;
    inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    if (initialWidth > 0 && initialHeight > 0) {
        MFSetAttributeSize(inType.Get(), MF_MT_FRAME_SIZE, initialWidth, initialHeight);
    }
    MFSetAttributeRatio(inType.Get(), MF_MT_FRAME_RATE, 60, 1);
    inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);

    if (FAILED(m_decoder->SetInputType(0, inType.Get(), 0))) {
        return false;
    }

    if (!ConfigureOutputType()) {
        return false;
    }

    m_decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    m_decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    return true;
}

void H264Decoder::Shutdown() {
    if (m_decoder) {
        m_decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        m_decoder->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
    }
    m_decoder.Reset();
    m_dxgiManager.Reset();
    m_configCache.clear();
    m_d3dAware = false;
    if (m_mfStarted) {
        MFShutdown();
        m_mfStarted = false;
    }
}

bool H264Decoder::ConfigureOutputType() {
    if (!m_decoder) return false;
    for (DWORD idx = 0;; ++idx) {
        ComPtr<IMFMediaType> availType;
        HRESULT hr = m_decoder->GetOutputAvailableType(0, idx, &availType);
        if (hr == MF_E_NO_MORE_TYPES || FAILED(hr)) break;

        GUID subtype{};
        if (SUCCEEDED(availType->GetGUID(MF_MT_SUBTYPE, &subtype)) && subtype == MFVideoFormat_NV12) {
            if (SUCCEEDED(m_decoder->SetOutputType(0, availType.Get(), 0))) {
                UINT32 w = 0, h = 0;
                if (SUCCEEDED(MFGetAttributeSize(availType.Get(), MF_MT_FRAME_SIZE, &w, &h))) {
                    // Check aperture / crop if present
                    MFVideoArea area{};
                    UINT32 blobSize = 0;
                    if (SUCCEEDED(availType->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE,
                            reinterpret_cast<UINT8*>(&area), sizeof(area), &blobSize)) &&
                        area.Area.cx > 0 && area.Area.cy > 0) {
                        m_outWidth = static_cast<uint32_t>(area.Area.cx);
                        m_outHeight = static_cast<uint32_t>(area.Area.cy);
                    } else {
                        m_outWidth = w;
                        m_outHeight = h;
                    }
                }
                return true;
            }
        }
    }
    return false;
}

bool H264Decoder::DecodePacket(const uint8_t* data, size_t size, int64_t ptsUs, bool isConfig) {
    if (!m_decoder || !data || size == 0) return false;

    if (isConfig) {
        m_configCache.assign(data, data + size);
        if (m_consecutiveErrors > 0) {
            m_decoder->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
            m_decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        }
    }

    const uint8_t* payload = data;
    size_t payloadLen = size;
    std::vector<uint8_t> combined;
    if (!isConfig && !m_configCache.empty()) {
        // Prepend SPS/PPS on IDR frames if needed, or feed directly
        // Check if NAL is IDR (type 5)
        for (size_t i = 0; i + 4 < size; ++i) {
            if (data[i] == 0 && data[i + 1] == 0 &&
                ((data[i + 2] == 1) || (data[i + 2] == 0 && data[i + 3] == 1))) {
                size_t nalIdx = (data[i + 2] == 1) ? (i + 3) : (i + 4);
                if (nalIdx < size && (data[nalIdx] & 0x1F) == 5) {
                    combined.reserve(m_configCache.size() + size);
                    combined.insert(combined.end(), m_configCache.begin(), m_configCache.end());
                    combined.insert(combined.end(), data, data + size);
                    payload = combined.data();
                    payloadLen = combined.size();
                }
                break;
            }
        }
    }

    ComPtr<IMFMediaBuffer> mfBuf;
    if (FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(payloadLen), &mfBuf))) return false;

    BYTE* dst = nullptr;
    if (FAILED(mfBuf->Lock(&dst, nullptr, nullptr))) return false;
    memcpy(dst, payload, payloadLen);
    mfBuf->Unlock();
    mfBuf->SetCurrentLength(static_cast<DWORD>(payloadLen));

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample))) return false;
    sample->AddBuffer(mfBuf.Get());
    sample->SetSampleTime(ptsUs * 10); // 100-ns units
    sample->SetSampleDuration(166667);

    HRESULT hr = m_decoder->ProcessInput(0, sample.Get(), 0);
    if (hr == MF_E_NOTACCEPTING) {
        DrainOutputFrames();
        hr = m_decoder->ProcessInput(0, sample.Get(), 0);
    }
    if (FAILED(hr)) {
        m_decoder->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        m_decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        hr = m_decoder->ProcessInput(0, sample.Get(), 0);
    }
    if (SUCCEEDED(hr)) {
        m_consecutiveErrors = 0;
        DrainOutputFrames();
        return true;
    }

    if (++m_consecutiveErrors >= 5 && m_renderer) {
        std::vector<uint8_t> savedCfg = m_configCache;
        uint32_t w = m_outWidth > 0 ? m_outWidth : 1920;
        uint32_t h = m_outHeight > 0 ? m_outHeight : 1080;
        if (Initialize(m_renderer, w, h)) {
            m_consecutiveErrors = 0;
            m_configCache = savedCfg;
            if (!savedCfg.empty()) {
                DecodePacket(savedCfg.data(), savedCfg.size(), ptsUs, true);
            }
        }
    }
    return false;
}

void H264Decoder::DrainOutputFrames() {
    if (!m_decoder || !m_renderer) return;

    while (true) {
        MFT_OUTPUT_STREAM_INFO streamInfo{};
        if (FAILED(m_decoder->GetOutputStreamInfo(0, &streamInfo))) break;

        bool mftAllocates = (streamInfo.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;

        MFT_OUTPUT_DATA_BUFFER outBuf{};
        outBuf.dwStreamID = 0;

        ComPtr<IMFSample> clientSample;
        if (!mftAllocates) {
            if (FAILED(MFCreateSample(&clientSample))) break;
            ComPtr<IMFMediaBuffer> memBuf;
            DWORD cb = streamInfo.cbSize > 0 ? streamInfo.cbSize : (m_outWidth * m_outHeight * 3 / 2);
            if (cb == 0) cb = 1920 * 1080 * 3 / 2;
            if (FAILED(MFCreateMemoryBuffer(cb, &memBuf))) break;
            clientSample->AddBuffer(memBuf.Get());
            outBuf.pSample = clientSample.Get();
        }

        DWORD status = 0;
        HRESULT hr = m_decoder->ProcessOutput(0, 1, &outBuf, &status);

        if (outBuf.pEvents) {
            outBuf.pEvents->Release();
            outBuf.pEvents = nullptr;
        }

        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
            break;
        }

        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            ConfigureOutputType();
            continue;
        }

        if (FAILED(hr)) {
            if (mftAllocates && outBuf.pSample) outBuf.pSample->Release();
            break;
        }

        IMFSample* sample = outBuf.pSample;
        if (sample) {
            ComPtr<IMFMediaBuffer> buf;
            HRESULT bufHr = sample->GetBufferByIndex(0, &buf);
            if (FAILED(bufHr)) {
                bufHr = sample->ConvertToContiguousBuffer(&buf);
            }
            if (SUCCEEDED(bufHr) && buf) {
                ComPtr<IMFDXGIBuffer> dxgiBuf;
                if (m_d3dAware && SUCCEEDED(buf.As(&dxgiBuf)) && dxgiBuf) {
                    ComPtr<ID3D11Texture2D> tex;
                    UINT subIdx = 0;
                    if (SUCCEEDED(dxgiBuf->GetResource(IID_PPV_ARGS(&tex))) && tex) {
                        dxgiBuf->GetSubresourceIndex(&subIdx);
                        m_renderer->SubmitGpuNv12Frame(tex.Get(), subIdx, m_outWidth, m_outHeight);
                    }
                } else {
                    ComPtr<IMF2DBuffer> buf2d;
                    if (SUCCEEDED(buf.As(&buf2d)) && buf2d) {
                        BYTE* scanline0 = nullptr;
                        LONG pitch = 0;
                        if (SUCCEEDED(buf2d->Lock2D(&scanline0, &pitch))) {
                            uint32_t stride = static_cast<uint32_t>(pitch > 0 ? pitch : -pitch);
                            const uint8_t* yPtr = scanline0;
                            const uint8_t* uvPtr = scanline0 + static_cast<size_t>(stride) * m_outHeight;
                            m_renderer->SubmitCpuNv12Frame(yPtr, stride, uvPtr, stride, m_outWidth, m_outHeight);
                            buf2d->Unlock2D();
                        }
                    } else {
                        BYTE* raw = nullptr;
                        DWORD curLen = 0;
                        if (SUCCEEDED(buf->Lock(&raw, nullptr, &curLen)) && raw && m_outWidth > 0 && m_outHeight > 0) {
                            const uint8_t* yPtr = raw;
                            const uint8_t* uvPtr = raw + static_cast<size_t>(m_outWidth) * m_outHeight;
                            m_renderer->SubmitCpuNv12Frame(yPtr, m_outWidth, uvPtr, m_outWidth, m_outWidth, m_outHeight);
                            buf->Unlock();
                        }
                    }
                }
            }
            if (mftAllocates) {
                sample->Release();
            }
        }
    }
}
