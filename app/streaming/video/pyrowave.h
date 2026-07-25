#pragma once

#include "decoder.h"
#include "pyrowave_api.h"
#include "pyrowave_stats.h"

#include <QLibrary>
#include <QMutex>

struct AVFrame;
class IFFmpegRenderer;

class PyroWaveVideoDecoder : public IVideoDecoder {
public:
    explicit PyroWaveVideoDecoder(bool testOnly);
    ~PyroWaveVideoDecoder() override;

    bool initialize(PDECODER_PARAMETERS params) override;
    bool isHardwareAccelerated() override;
    bool isAlwaysFullScreen() override;
    bool isHdrSupported() override;
    int getDecoderCapabilities() override;
    int getDecoderColorspace() override;
    int getDecoderColorRange() override;
    QSize getDecoderMaxResolution() override;
    int submitDecodeUnit(PDECODE_UNIT du) override;
    void renderFrameOnMainThread() override;
    void setHdrMode(bool enabled) override;
    bool notifyWindowChanged(PWINDOW_STATE_CHANGE_INFO info) override;

private:
    bool loadLibrary();
    bool resolveApi();
    bool initializeVulkanLoader();
    void reset();

    QLibrary m_Library;
    PyroWaveApi m_Api;
    pyrowave_device m_Device;
    pyrowave_decoder m_Decoder;
    IFFmpegRenderer* m_Renderer;
    AVFrame* m_Frame;
    AVFrame* m_PendingFrame;
    std::uint64_t m_PendingDecodeTimeUs;
    QMutex m_PendingFrameMutex;
    QMutex m_StatsMutex;
    int m_Width;
    int m_Height;
    bool m_RenderOnMainThread;
    bool m_TestOnly;
    PyroWaveStats m_Stats;
};
