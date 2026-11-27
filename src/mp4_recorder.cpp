#include "mp4_recorder.h"
#include <mferror.h>
#include <codecapi.h>
#include <cstdio>

using Microsoft::WRL::ComPtr;

static std::string HexHr(HRESULT hr) {
    char buf[32]{};
    snprintf(buf, sizeof(buf), "0x%08lX", static_cast<unsigned long>(hr));
    return buf;
}

Mp4Recorder::~Mp4Recorder() {
    Stop();
    if (m_mfStarted) {
        MFShutdown();
        m_mfStarted = false;
    }
}

std::wstring Mp4Recorder::GetOutputPath() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_outputPath;
}

std::string Mp4Recorder::GetDiag() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_diag + " seen=" + std::to_string(m_videoPacketsSeen) +
           " kf=" + std::to_string(m_keyframesSeen) +
           " wrote=" + std::to_string(m_videoSamplesWritten) +
           " aud=" + std::to_string(m_audioSamplesWritten) +
           " sps=" + std::to_string(m_spsPpsCache.size());
}

bool Mp4Recorder::Start(const std::wstring& outputPath, uint32_t width, uint32_t height, uint32_t fps) {
    Stop();
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_mfStarted) {
        if (SUCCEEDED(MFStartup(MF_VERSION))) {
            m_mfStarted = true;
        }
    }
    m_outputPath = outputPath;
    m_width = width > 0 ? width : 1080;
    m_height = height > 0 ? height : 1920;
    m_fps = fps > 0 ? fps : 60;
    m_writerStarted = false;
    m_hasFirstVideoPts = false;
    m_hasKeyframeWritten = false;
    m_firstPtsUs = 0;
    m_audioSamplesWritten = 0;
    m_videoPacketsSeen = 0;
    m_keyframesSeen = 0;
    m_videoSamplesWritten = 0;
    m_hasAudioStream = false;
    m_diag = "started";
    m_recording.store(true);
    return true;
}

bool Mp4Recorder::EnsureWriterInitializedLocked() {
    if (m_writerStarted) return true;
    if (m_spsPpsCache.empty()) { m_diag = "no sps/pps"; return false; }

    ComPtr<IMFAttributes> attrs;
    MFCreateAttributes(&attrs, 1);
    if (attrs) {
        attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    }

    HRESULT hr = MFCreateSinkWriterFromURL(m_outputPath.c_str(), nullptr, attrs.Get(), &m_writer);
    if (FAILED(hr) || !m_writer) { m_diag = "CreateSinkWriter:" + HexHr(hr); return false; }

    // Video output stream (H.264 passthrough in MP4 container)
    ComPtr<IMFMediaType> videoOut;
    if (FAILED(MFCreateMediaType(&videoOut))) return false;
    videoOut->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    videoOut->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    videoOut->SetUINT32(MF_MT_AVG_BITRATE, 12000000);
    videoOut->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(videoOut.Get(), MF_MT_FRAME_SIZE, m_width, m_height);
    MFSetAttributeRatio(videoOut.Get(), MF_MT_FRAME_RATE, m_fps, 1);
    MFSetAttributeRatio(videoOut.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    videoOut->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, m_spsPpsCache.data(), static_cast<UINT32>(m_spsPpsCache.size()));

    hr = m_writer->AddStream(videoOut.Get(), &m_videoStreamIndex);
    if (FAILED(hr)) {
        m_diag = "AddStream(v):" + HexHr(hr);
        m_writer.Reset();
        return false;
    }

    // Pass exact same videoOut IMFMediaType so IMFSinkWriter enables direct compressed H.264 passthrough
    hr = m_writer->SetInputMediaType(m_videoStreamIndex, videoOut.Get(), nullptr);
    if (FAILED(hr)) {
        m_diag = "SetInput(v):" + HexHr(hr);
        m_writer.Reset();
        return false;
    }

    // Optional AAC audio stream encoded from 48kHz stereo PCM
    ComPtr<IMFMediaType> audioOut;
    if (SUCCEEDED(MFCreateMediaType(&audioOut))) {
        audioOut->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        audioOut->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        audioOut->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        audioOut->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        audioOut->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        audioOut->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000);
        if (SUCCEEDED(m_writer->AddStream(audioOut.Get(), &m_audioStreamIndex))) {
            ComPtr<IMFMediaType> audioIn;
            if (SUCCEEDED(MFCreateMediaType(&audioIn))) {
                audioIn->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                audioIn->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
                audioIn->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
                audioIn->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
                audioIn->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
                audioIn->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
                audioIn->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 48000 * 4);
                if (SUCCEEDED(m_writer->SetInputMediaType(m_audioStreamIndex, audioIn.Get(), nullptr))) {
                    m_hasAudioStream = true;
                }
            }
        }
    }

    hr = m_writer->BeginWriting();
    if (FAILED(hr)) {
        m_diag = "BeginWriting:" + HexHr(hr);
        m_writer.Reset();
        m_hasAudioStream = false;
        return false;
    }

    m_diag = "writing";
    m_writerStarted = true;
    return true;
}

void Mp4Recorder::OnVideoPacket(const uint8_t* data, size_t size, int64_t ptsUs, bool isConfig, bool isKeyFrame) {
    if (!data || size == 0) return;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (isConfig) {
        m_spsPpsCache.assign(data, data + size);
        return;
    }
    if (!m_recording.load()) return;
    ++m_videoPacketsSeen;

    // Detect IDR keyframe NAL if flag wasn't explicitly set
    if (!isKeyFrame) {
        for (size_t i = 0; i + 4 < size; ++i) {
            if (data[i] == 0 && data[i + 1] == 0 &&
                ((data[i + 2] == 1) || (data[i + 2] == 0 && data[i + 3] == 1))) {
                size_t nalIdx = (data[i + 2] == 1) ? (i + 3) : (i + 4);
                if (nalIdx < size && (data[nalIdx] & 0x1F) == 5) {
                    isKeyFrame = true;
                    break;
                }
            }
        }
    }
    if (isKeyFrame) ++m_keyframesSeen;

    if (!m_writerStarted) {
        if (!EnsureWriterInitializedLocked()) return;
    }

    // Start MP4 recording cleanly on a keyframe so video starts instantaneously without grey artifacts
    if (!m_hasKeyframeWritten && !isKeyFrame) {
        return;
    }

    std::vector<uint8_t> prefixed;
    const uint8_t* writePtr = data;
    size_t writeLen = size;
    if (isKeyFrame && !m_spsPpsCache.empty()) {
        prefixed.reserve(m_spsPpsCache.size() + size);
        prefixed.insert(prefixed.end(), m_spsPpsCache.begin(), m_spsPpsCache.end());
        prefixed.insert(prefixed.end(), data, data + size);
        writePtr = prefixed.data();
        writeLen = prefixed.size();
    }

    if (!m_hasFirstVideoPts) {
        m_firstPtsUs = ptsUs;
        m_hasFirstVideoPts = true;
    }
    int64_t relPts100ns = std::max<int64_t>(0, (ptsUs - m_firstPtsUs) * 10);

    ComPtr<IMFMediaBuffer> buf;
    if (FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(writeLen), &buf))) return;
    BYTE* dst = nullptr;
    if (FAILED(buf->Lock(&dst, nullptr, nullptr))) return;
    memcpy(dst, writePtr, writeLen);
    buf->Unlock();
    buf->SetCurrentLength(static_cast<DWORD>(writeLen));

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample))) return;
    sample->AddBuffer(buf.Get());
    sample->SetSampleTime(relPts100ns);
    sample->SetSampleDuration(10000000LL / std::max<uint32_t>(1, m_fps));
    if (isKeyFrame) {
        sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
        m_hasKeyframeWritten = true;
    }

    HRESULT hr = m_writer->WriteSample(m_videoStreamIndex, sample.Get());
    if (SUCCEEDED(hr)) {
        ++m_videoSamplesWritten;
    } else {
        m_diag = "WriteSample(v):" + HexHr(hr);
    }
}

void Mp4Recorder::OnAudioPcm(const uint8_t* pcmBytes, size_t size) {
    if (!pcmBytes || size == 0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_recording.load() || !m_writerStarted || !m_hasAudioStream || !m_hasKeyframeWritten) return;

    ComPtr<IMFMediaBuffer> buf;
    if (FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(size), &buf))) return;
    BYTE* dst = nullptr;
    if (FAILED(buf->Lock(&dst, nullptr, nullptr))) return;
    memcpy(dst, pcmBytes, size);
    buf->Unlock();
    buf->SetCurrentLength(static_cast<DWORD>(size));

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample))) return;
    sample->AddBuffer(buf.Get());

    int64_t numSamples = static_cast<int64_t>(size / 4); // 48kHz 16-bit stereo = 4 bytes/sample
    int64_t sampleTime = (m_audioSamplesWritten * 10000000LL) / 48000LL;
    int64_t sampleDur = (numSamples * 10000000LL) / 48000LL;
    m_audioSamplesWritten += numSamples;

    sample->SetSampleTime(sampleTime);
    sample->SetSampleDuration(sampleDur);
    m_writer->WriteSample(m_audioStreamIndex, sample.Get());
}

void Mp4Recorder::Stop() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_recording.store(false);
    if (m_writer) {
        if (m_writerStarted) {
            HRESULT hr = m_writer->Finalize();
            if (FAILED(hr)) {
                m_diag += " Finalize:" + HexHr(hr);
            } else {
                m_diag += " finalized";
            }
        }
        m_writer.Reset();
    }
    m_writerStarted = false;
    m_hasKeyframeWritten = false;
    m_hasFirstVideoPts = false;
}
