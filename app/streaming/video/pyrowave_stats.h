#pragma once

#include "decoder.h"

#include <cstdint>

class PyroWaveStats {
public:
    explicit PyroWaveStats(const char* codecName);

    void initialize(int width, int height);
    void beginFrame(PDECODE_UNIT du);
    void completeFrame(std::uint64_t decodeTimeUs, std::uint64_t renderTimeUs);
    void setMetalStageTimings(double outputAcquisitionMs,
                              double textureCreationMs,
                              double packetParseMs,
                              double metalDecodeMs);

private:
    static void addVideoStats(const VIDEO_STATS& source, VIDEO_STATS& destination);
    static void calculateFrameRates(VIDEO_STATS& stats, std::uint64_t nowUs);

    void updateOverlay(std::uint64_t nowUs);
    void stringifyVideoStats(const VIDEO_STATS& stats, char* output, int length) const;

    const char* m_CodecName;
    int m_Width;
    int m_Height;
    int m_LastFrameNumber;
    VIDEO_STATS m_ActiveWindow;
    VIDEO_STATS m_LastWindow;
    double m_OutputAcquisitionMs;
    double m_TextureCreationMs;
    double m_PacketParseMs;
    double m_MetalDecodeMs;
};
