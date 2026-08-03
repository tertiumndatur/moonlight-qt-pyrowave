#pragma once

#include "decoder.h"
#include "pyrowave_metal_api.h"
#include "pyrowave_stats.h"

#include <QLibrary>

class IFFmpegRenderer;

class PyroWaveMetalVideoDecoder : public IVideoDecoder {
public:
    explicit PyroWaveMetalVideoDecoder(bool testOnly);
    ~PyroWaveMetalVideoDecoder() override;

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
    const char* resultString(PyroWaveMetal::Result result) const;
    void reset();

    QLibrary m_Library;
    PyroWaveMetalApi m_Api;
    PyroWaveMetal::Device m_Device;
    PyroWaveMetal::Decoder m_Decoder;
    void* m_CommandQueue;
    void* m_SharedEvent;
    std::uint64_t m_SharedEventValue;
    IFFmpegRenderer* m_Renderer;
    int m_Width;
    int m_Height;
    bool m_TestOnly;
    bool m_IsYUV444;
    bool m_IsHdr10;
    PyroWaveStats m_Stats;
};
