#pragma once
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>
#include <atomic>

class Mp4Recorder {
public:
    Mp4Recorder() = default;
    ~Mp4Recorder();

    bool Start(const std::wstring& outputPath, uint32_t width, uint32_t height, uint32_t fps = 60);
    void Stop();

    bool IsRecording() const { return m_recording.load(); }
    std::wstring GetOutputPath() const;
    std::string GetDiag() const;

    void OnVideoPacket(const uint8_t* data, size_t size, int64_t ptsUs, bool isConfig, bool isKeyFrame);
    void OnAudioPcm(const uint8_t* pcmBytes, size_t size);

private:
    bool EnsureWriterInitializedLocked();

    mutable std::mutex m_mutex;
    std::atomic<bool> m_recording{false};
    bool m_writerStarted{false};
    bool m_hasFirstVideoPts{false};
    bool m_hasKeyframeWritten{false};

    std::wstring m_outputPath;
    uint32_t m_width{1080};
    uint32_t m_height{1920};
    uint32_t m_fps{60};

    std::vector<uint8_t> m_spsPpsCache;
    int64_t m_firstPtsUs{0};
    int64_t m_audioSamplesWritten{0};
    int64_t m_videoPacketsSeen{0};
    int64_t m_keyframesSeen{0};
    int64_t m_videoSamplesWritten{0};
    std::string m_diag;
    bool m_mfStarted{false};

    Microsoft::WRL::ComPtr<IMFSinkWriter> m_writer;
    DWORD m_videoStreamIndex{0};
    DWORD m_audioStreamIndex{1};
    bool m_hasAudioStream{false};
};
