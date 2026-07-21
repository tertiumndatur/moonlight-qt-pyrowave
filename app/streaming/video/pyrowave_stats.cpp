#include "pyrowave_stats.h"

#include "streaming/session.h"

#include <algorithm>
#include <cstdio>

namespace {

constexpr std::uint64_t StatsWindowUs = 1000000;

} // namespace

PyroWaveStats::PyroWaveStats(const char* codecName)
    : m_CodecName(codecName),
      m_Width(0),
      m_Height(0),
      m_LastFrameNumber(0),
      m_ActiveWindow {},
      m_LastWindow {},
      m_OutputAcquisitionMs(-1.0),
      m_TextureCreationMs(-1.0),
      m_PacketParseMs(-1.0),
      m_MetalDecodeMs(-1.0)
{
}

void PyroWaveStats::initialize(int width, int height)
{
    m_Width = width;
    m_Height = height;
    m_LastFrameNumber = 0;
    m_ActiveWindow = {};
    m_LastWindow = {};
    m_OutputAcquisitionMs = -1.0;
    m_TextureCreationMs = -1.0;
    m_PacketParseMs = -1.0;
    m_MetalDecodeMs = -1.0;
}

void PyroWaveStats::addVideoStats(const VIDEO_STATS& source, VIDEO_STATS& destination)
{
    destination.receivedFrames += source.receivedFrames;
    destination.decodedFrames += source.decodedFrames;
    destination.renderedFrames += source.renderedFrames;
    destination.totalFrames += source.totalFrames;
    destination.networkDroppedFrames += source.networkDroppedFrames;
    destination.pacerDroppedFrames += source.pacerDroppedFrames;
    destination.totalReassemblyTimeUs += source.totalReassemblyTimeUs;
    destination.totalDecodeTimeUs += source.totalDecodeTimeUs;
    destination.totalPacerTimeUs += source.totalPacerTimeUs;
    destination.totalRenderTimeUs += source.totalRenderTimeUs;

    if (destination.minHostProcessingLatency == 0) {
        destination.minHostProcessingLatency = source.minHostProcessingLatency;
    }
    else if (source.minHostProcessingLatency != 0) {
        destination.minHostProcessingLatency = std::min(destination.minHostProcessingLatency,
                                                        source.minHostProcessingLatency);
    }
    destination.maxHostProcessingLatency = std::max(destination.maxHostProcessingLatency,
                                                    source.maxHostProcessingLatency);
    destination.totalHostProcessingLatency += source.totalHostProcessingLatency;
    destination.framesWithHostProcessingLatency += source.framesWithHostProcessingLatency;

    if (destination.measurementStartUs == 0 ||
        (source.measurementStartUs != 0 && source.measurementStartUs < destination.measurementStartUs)) {
        destination.measurementStartUs = source.measurementStartUs;
    }
}

void PyroWaveStats::calculateFrameRates(VIDEO_STATS& stats, std::uint64_t nowUs)
{
    if (stats.measurementStartUs == 0 || nowUs <= stats.measurementStartUs) {
        return;
    }

    const double elapsedSeconds = static_cast<double>(nowUs - stats.measurementStartUs) / 1000000.0;
    stats.totalFps = static_cast<double>(stats.totalFrames) / elapsedSeconds;
    stats.receivedFps = static_cast<double>(stats.receivedFrames) / elapsedSeconds;
    stats.decodedFps = static_cast<double>(stats.decodedFrames) / elapsedSeconds;
    stats.renderedFps = static_cast<double>(stats.renderedFrames) / elapsedSeconds;
}

void PyroWaveStats::stringifyVideoStats(const VIDEO_STATS& stats, char* output, int length) const
{
    std::uint32_t rtt = 0;
    std::uint32_t rttVariance = 0;
    LiGetEstimatedRttInfo(&rtt, &rttVariance);

    char rttText[48] {};
    if (rtt != 0) {
        std::snprintf(rttText, sizeof(rttText), "%u ms (variance: %u ms)", rtt, rttVariance);
    }
    else {
        std::snprintf(rttText, sizeof(rttText), "N/A");
    }

    const double networkDropPercentage = stats.totalFrames != 0 ?
        static_cast<double>(stats.networkDroppedFrames) / stats.totalFrames * 100.0 : 0.0;
    const double jitterDropPercentage = stats.decodedFrames != 0 ?
        static_cast<double>(stats.pacerDroppedFrames) / stats.decodedFrames * 100.0 : 0.0;
    const double averageDecodeMs = stats.decodedFrames != 0 ?
        static_cast<double>(stats.totalDecodeTimeUs) / 1000.0 / stats.decodedFrames : 0.0;
    const double averageRenderMs = stats.renderedFrames != 0 ?
        static_cast<double>(stats.totalRenderTimeUs) / 1000.0 / stats.renderedFrames : 0.0;
    const double averageReassemblyMs = stats.receivedFrames != 0 ?
        static_cast<double>(stats.totalReassemblyTimeUs) / 1000.0 / stats.receivedFrames : 0.0;

    int offset = std::snprintf(output,
                               length,
                               "Video stream: %dx%d %.2f FPS (Codec: %s)\n"
                               "Incoming frame rate from network: %.2f FPS\n"
                               "Decoding frame rate: %.2f FPS\n"
                               "Rendering frame rate: %.2f FPS\n",
                               m_Width,
                               m_Height,
                               stats.totalFps,
                               m_CodecName,
                               stats.receivedFps,
                               stats.decodedFps,
                               stats.renderedFps);
    if (offset < 0 || offset >= length) {
        output[length - 1] = '\0';
        return;
    }

    if (stats.framesWithHostProcessingLatency != 0) {
        const int written = std::snprintf(
            output + offset,
            length - offset,
            "Host processing latency min/max/average: %.1f/%.1f/%.1f ms\n",
            static_cast<double>(stats.minHostProcessingLatency) / 10.0,
            static_cast<double>(stats.maxHostProcessingLatency) / 10.0,
            static_cast<double>(stats.totalHostProcessingLatency) / 10.0 /
                stats.framesWithHostProcessingLatency);
        if (written < 0 || written >= length - offset) {
            output[length - 1] = '\0';
            return;
        }
        offset += written;
    }

    const int written = std::snprintf(
        output + offset,
        length - offset,
        "Frames dropped by your network connection: %.2f%%\n"
        "Frames dropped due to network jitter: %.2f%%\n"
        "Average network latency: %s\n"
        "Average network reassembly time: %.2f ms\n"
        "Average PyroWave decoding time: %.2f ms\n"
        "Average renderer submission time: %.2f ms\n",
        networkDropPercentage,
        jitterDropPercentage,
        rttText,
        averageReassemblyMs,
        averageDecodeMs,
        averageRenderMs);
    if (written < 0 || written >= length - offset) {
        output[length - 1] = '\0';
        return;
    }
    offset += written;

    if (m_MetalDecodeMs >= 0.0) {
        std::snprintf(
            output + offset,
            length - offset,
            "Metal stages EMA: pool %.2f + textures %.2f + parse %.2f + GPU %.2f ms\n",
            m_OutputAcquisitionMs,
            m_TextureCreationMs,
            m_PacketParseMs,
            m_MetalDecodeMs);
    }
}

void PyroWaveStats::updateOverlay(std::uint64_t nowUs)
{
    Session* session = Session::get();
    if (session == nullptr) {
        return;
    }

    auto& overlayManager = session->getOverlayManager();
    if (!overlayManager.isOverlayEnabled(Overlay::OverlayDebug)) {
        return;
    }

    VIDEO_STATS stats {};
    addVideoStats(m_LastWindow, stats);
    addVideoStats(m_ActiveWindow, stats);
    calculateFrameRates(stats, nowUs);

    stringifyVideoStats(stats,
                        overlayManager.getOverlayText(Overlay::OverlayDebug),
                        overlayManager.getOverlayMaxTextLength());
    overlayManager.setOverlayTextUpdated(Overlay::OverlayDebug);
}

void PyroWaveStats::beginFrame(PDECODE_UNIT du)
{
    const std::uint64_t nowUs = LiGetMicroseconds();
    if (m_ActiveWindow.measurementStartUs == 0) {
        m_ActiveWindow.measurementStartUs = nowUs;
        m_LastFrameNumber = du->frameNumber;
    }
    else {
        if (du->frameNumber > m_LastFrameNumber + 1) {
            const std::uint32_t droppedFrames = du->frameNumber - (m_LastFrameNumber + 1);
            m_ActiveWindow.networkDroppedFrames += droppedFrames;
            m_ActiveWindow.totalFrames += droppedFrames;
        }
        m_LastFrameNumber = du->frameNumber;
    }

    if (nowUs >= m_ActiveWindow.measurementStartUs + StatsWindowUs) {
        updateOverlay(nowUs);
        m_LastWindow = m_ActiveWindow;
        m_ActiveWindow = {};
        m_ActiveWindow.measurementStartUs = nowUs;
    }

    if (du->frameHostProcessingLatency != 0) {
        if (m_ActiveWindow.minHostProcessingLatency == 0) {
            m_ActiveWindow.minHostProcessingLatency = du->frameHostProcessingLatency;
        }
        else {
            m_ActiveWindow.minHostProcessingLatency = std::min(
                m_ActiveWindow.minHostProcessingLatency,
                du->frameHostProcessingLatency);
        }
        m_ActiveWindow.framesWithHostProcessingLatency++;
    }
    m_ActiveWindow.maxHostProcessingLatency = std::max(
        m_ActiveWindow.maxHostProcessingLatency,
        du->frameHostProcessingLatency);
    m_ActiveWindow.totalHostProcessingLatency += du->frameHostProcessingLatency;

    m_ActiveWindow.receivedFrames++;
    m_ActiveWindow.totalFrames++;
    if (du->enqueueTimeUs >= du->receiveTimeUs) {
        m_ActiveWindow.totalReassemblyTimeUs += du->enqueueTimeUs - du->receiveTimeUs;
    }
}

void PyroWaveStats::completeFrame(std::uint64_t decodeTimeUs, std::uint64_t renderTimeUs)
{
    m_ActiveWindow.decodedFrames++;
    m_ActiveWindow.renderedFrames++;
    m_ActiveWindow.totalDecodeTimeUs += decodeTimeUs;
    m_ActiveWindow.totalRenderTimeUs += renderTimeUs;
}

void PyroWaveStats::setMetalStageTimings(double outputAcquisitionMs,
                                         double textureCreationMs,
                                         double packetParseMs,
                                         double metalDecodeMs)
{
    constexpr double alpha = 0.1;
    const auto smooth = [](double previous, double current) {
        return previous < 0.0 ? current : previous * (1.0 - alpha) + current * alpha;
    };
    m_OutputAcquisitionMs = smooth(m_OutputAcquisitionMs, outputAcquisitionMs);
    m_TextureCreationMs = smooth(m_TextureCreationMs, textureCreationMs);
    m_PacketParseMs = smooth(m_PacketParseMs, packetParseMs);
    m_MetalDecodeMs = smooth(m_MetalDecodeMs, metalDecodeMs);
}
