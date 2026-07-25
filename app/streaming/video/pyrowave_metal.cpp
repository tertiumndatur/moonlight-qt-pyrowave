#include "pyrowave_metal.h"
#include "pyrowave_bitstream.h"

#include "ffmpeg-renderers/renderer.h"
#include "ffmpeg-renderers/sdlvid.h"
#ifdef Q_OS_MACOS
#include "ffmpeg-renderers/vt.h"
#endif
#include "streaming/session.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStringList>

#include <CoreVideo/CoreVideo.h>

#include <vector>

extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/frame.h>
}

namespace {

constexpr std::uint32_t RequiredApiVersion = 4;

template<typename T>
bool resolveSymbol(QLibrary& library, const char* name, T& target)
{
    target = reinterpret_cast<T>(library.resolve(name));
    if (!target) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Missing PyrowaveKit Metal bridge symbol '%s': %s",
                     name,
                     qPrintable(library.errorString()));
        return false;
    }
    return true;
}

QStringList libraryCandidates()
{
    QStringList paths;
    const QString overridePath = qEnvironmentVariable("MOONLIGHT_PYROWAVE_METAL_LIBRARY");
    if (!overridePath.isEmpty()) {
        paths.append(overridePath);
    }

    const QDir executableDir(QCoreApplication::applicationDirPath());
    paths.append(executableDir.absoluteFilePath("../Frameworks/libPyrowaveMetalBridge.dylib"));
    paths.append(executableDir.absoluteFilePath("libPyrowaveMetalBridge.dylib"));
    return paths;
}

IFFmpegRenderer* createPyroWaveMetalRenderer()
{
#ifdef Q_OS_MACOS
    return VTMetalRendererFactory::createRenderer(false);
#else
    return new SdlRenderer();
#endif
}

void releasePixelBuffer(void* opaque, std::uint8_t*)
{
    CVPixelBufferRelease(static_cast<CVPixelBufferRef>(opaque));
}

} // namespace

PyroWaveMetalVideoDecoder::PyroWaveMetalVideoDecoder(bool testOnly)
    : m_Decoder(nullptr),
      m_Renderer(nullptr),
      m_Width(0),
      m_Height(0),
      m_TestOnly(testOnly),
      m_IsYUV444(false),
      m_Stats("PyroWave Metal v2")
{
}

PyroWaveMetalVideoDecoder::~PyroWaveMetalVideoDecoder()
{
    reset();
}

bool PyroWaveMetalVideoDecoder::loadLibrary()
{
    for (const QString& path : libraryCandidates()) {
        if (!QFileInfo(path).isFile()) {
            continue;
        }

        m_Library.setFileName(path);
        if (m_Library.load()) {
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Loaded native PyrowaveKit Metal bridge: %s",
                        qPrintable(path));
            return true;
        }

        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Unable to load PyrowaveKit Metal bridge '%s': %s",
                    qPrintable(path),
                    qPrintable(m_Library.errorString()));
    }

    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Unable to locate libPyrowaveMetalBridge.dylib. "
                 "Set MOONLIGHT_PYROWAVE_METAL_LIBRARY to its path");
    return false;
}

bool PyroWaveMetalVideoDecoder::resolveApi()
{
    return resolveSymbol(m_Library, "pyrowave_metal_api_version", m_Api.apiVersion) &&
           resolveSymbol(m_Library, "pyrowave_metal_decoder_create", m_Api.decoderCreate) &&
           resolveSymbol(m_Library, "pyrowave_metal_last_create_error", m_Api.lastCreateError) &&
           resolveSymbol(m_Library, "pyrowave_metal_decoder_destroy", m_Api.decoderDestroy) &&
           resolveSymbol(m_Library, "pyrowave_metal_decoder_clear", m_Api.decoderClear) &&
           resolveSymbol(m_Library, "pyrowave_metal_decoder_push_packet", m_Api.decoderPushPacket) &&
           resolveSymbol(m_Library, "pyrowave_metal_decoder_is_ready", m_Api.decoderIsReady) &&
           resolveSymbol(m_Library, "pyrowave_metal_decoder_submit_nv12", m_Api.decoderSubmitNv12) &&
           resolveSymbol(m_Library, "pyrowave_metal_decoder_last_metrics", m_Api.decoderLastMetrics) &&
           resolveSymbol(m_Library, "pyrowave_metal_pixel_buffer_release", m_Api.pixelBufferRelease) &&
           resolveSymbol(m_Library, "pyrowave_metal_decoder_last_error", m_Api.decoderLastError);
}

QString PyroWaveMetalVideoDecoder::lastError() const
{
    if (!m_Decoder || !m_Api.decoderLastError) {
        return QStringLiteral("unknown error");
    }

    char text[512] {};
    m_Api.decoderLastError(m_Decoder, text, sizeof(text));
    return QString::fromUtf8(text);
}

bool PyroWaveMetalVideoDecoder::initialize(PDECODER_PARAMETERS params)
{
    if (!(params->videoFormat & VIDEO_FORMAT_MASK_PYROWAVE_METAL)) {
        return false;
    }

    m_IsYUV444 = (params->videoFormat & VIDEO_FORMAT_MASK_YUV444) != 0;
    m_Stats = PyroWaveStats(m_IsYUV444 ?
        "PyroWave Metal v2 4:4:4" :
        "PyroWave Metal v2");

    if (!m_IsYUV444 && ((params->width & 1) || (params->height & 1))) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "PyrowaveKit Metal NV12 requires even dimensions: %dx%d",
                     params->width,
                     params->height);
        return false;
    }

    if (!loadLibrary() || !resolveApi()) {
        return false;
    }

    const std::uint32_t apiVersion = m_Api.apiVersion();
    if (apiVersion != RequiredApiVersion) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Unsupported PyrowaveKit Metal bridge API %u (need %u)",
                     apiVersion,
                     RequiredApiVersion);
        return false;
    }

    m_Decoder = m_Api.decoderCreate(params->width, params->height, m_IsYUV444 ? 1 : 0);
    if (!m_Decoder) {
        char errorText[512] {};
        m_Api.lastCreateError(errorText, sizeof(errorText));
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "PyrowaveKit Metal failed to create a %dx%d decoder: %s",
                     params->width,
                     params->height,
                     errorText);
        return false;
    }

    m_Width = params->width;
    m_Height = params->height;
    m_Stats.initialize(m_Width, m_Height);
    m_Renderer = createPyroWaveMetalRenderer();
    if (!m_Renderer->initialize(params)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Unable to initialize renderer for PyrowaveKit");
        return false;
    }

    if (!m_TestOnly) {
        Session::get()->getOverlayManager().setOverlayRenderer(m_Renderer);
        m_Renderer->prepareToRender();
    }

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Native PyrowaveKit Metal async decoder initialized for %dx%d YUV 4:%s using %s",
                m_Width,
                m_Height,
                m_IsYUV444 ? "4:4" : "2:0",
                m_Renderer->getRendererName());
    return true;
}

void PyroWaveMetalVideoDecoder::reset()
{
    if (!m_TestOnly && Session::get() != nullptr) {
        Session::get()->getOverlayManager().setOverlayRenderer(nullptr);
    }

    delete m_Renderer;
    m_Renderer = nullptr;

    if (m_Decoder && m_Api.decoderDestroy) {
        m_Api.decoderDestroy(m_Decoder);
        m_Decoder = nullptr;
    }

    if (m_Library.isLoaded()) {
        m_Library.unload();
    }
}

bool PyroWaveMetalVideoDecoder::isHardwareAccelerated()
{
    return true;
}

bool PyroWaveMetalVideoDecoder::isAlwaysFullScreen()
{
    return false;
}

bool PyroWaveMetalVideoDecoder::isHdrSupported()
{
    return false;
}

int PyroWaveMetalVideoDecoder::getDecoderCapabilities()
{
    return 0;
}

int PyroWaveMetalVideoDecoder::getDecoderColorspace()
{
    return COLORSPACE_REC_709;
}

int PyroWaveMetalVideoDecoder::getDecoderColorRange()
{
    // PyroWave's extended sequence header defaults to full range. Request the
    // same range from Sunshine so the RGB->YUV converter, bitstream metadata,
    // CVPixelBuffer type, and Metal CSC all agree.
    return COLOR_RANGE_FULL;
}

QSize PyroWaveMetalVideoDecoder::getDecoderMaxResolution()
{
    return QSize(8192, 8192);
}

int PyroWaveMetalVideoDecoder::submitDecodeUnit(PDECODE_UNIT du)
{
    if (!m_Decoder || !m_Renderer) {
        return DR_NEED_IDR;
    }

    m_Stats.beginFrame(du);
    const std::uint64_t decodeStartUs = LiGetMicroseconds();

    m_Api.decoderClear(m_Decoder);
    std::vector<std::uint8_t> bitstream;
    if (!assemblePyroWaveBitstream(du, bitstream)) {
        m_Api.decoderClear(m_Decoder);
        return DR_NEED_IDR;
    }

    if (bitstream.empty() ||
        m_Api.decoderPushPacket(m_Decoder, bitstream.data(), bitstream.size()) != 0) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "PyrowaveKit rejected frame %d (%zu bytes): %s",
                    du->frameNumber,
                    bitstream.size(),
                    qPrintable(lastError()));
        m_Api.decoderClear(m_Decoder);
        return DR_NEED_IDR;
    }

    if (!m_Api.decoderIsReady(m_Decoder)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "PyrowaveKit Metal frame %d is incomplete",
                    du->frameNumber);
        m_Api.decoderClear(m_Decoder);
        return DR_NEED_IDR;
    }

    void* opaquePixelBuffer = nullptr;
    void* completionEvent = nullptr;
    std::uint64_t completionValue = 0;
    const std::int32_t submitResult = m_Api.decoderSubmitNv12(
        m_Decoder,
        &opaquePixelBuffer,
        &completionEvent,
        &completionValue);
    if (submitResult == 1) {
        // PyroWave is intra-only. If the GPU is already three frames behind,
        // dropping the newest frame is safer for latency than extending the
        // decode queue, and no IDR recovery is required.
        m_Api.decoderClear(m_Decoder);
        return DR_OK;
    }
    if (submitResult != 0 || !opaquePixelBuffer || !completionEvent) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "PyrowaveKit Metal failed to submit frame %d: %s",
                    du->frameNumber,
                    qPrintable(lastError()));
        m_Api.decoderClear(m_Decoder);
        return DR_NEED_IDR;
    }

    double outputAcquisitionMs = 0.0;
    double textureCreationMs = 0.0;
    double packetParseMs = 0.0;
    double metalDecodeMs = 0.0;
    m_Api.decoderLastMetrics(m_Decoder,
                             &outputAcquisitionMs,
                             &textureCreationMs,
                             &packetParseMs,
                             &metalDecodeMs,
                             nullptr);
    m_Stats.setMetalStageTimings(outputAcquisitionMs,
                                 textureCreationMs,
                                 packetParseMs,
                                 metalDecodeMs);

    CVPixelBufferRef pixelBuffer = static_cast<CVPixelBufferRef>(opaquePixelBuffer);
    if (CVPixelBufferGetPlaneCount(pixelBuffer) < 2) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "PyrowaveKit returned a non-planar CVPixelBuffer");
        m_Api.pixelBufferRelease(opaquePixelBuffer);
        m_Api.decoderClear(m_Decoder);
        return DR_NEED_IDR;
    }

    AVFrame* frame = av_frame_alloc();
    if (!frame) {
        m_Api.pixelBufferRelease(opaquePixelBuffer);
        m_Api.decoderClear(m_Decoder);
        return DR_NEED_IDR;
    }

    // The retained IOSurface-backed CVPixelBuffer is passed straight into the
    // VideoToolbox/Metal renderer. PyroWave compute writes these exact textures;
    // no base-address lock, full-frame CPU copy, or replaceRegion upload occurs.
    frame->buf[0] = av_buffer_create(
        reinterpret_cast<std::uint8_t*>(pixelBuffer),
        1,
        releasePixelBuffer,
        pixelBuffer,
        AV_BUFFER_FLAG_READONLY);
    if (!frame->buf[0]) {
        av_frame_free(&frame);
        m_Api.pixelBufferRelease(opaquePixelBuffer);
        m_Api.decoderClear(m_Decoder);
        return DR_NEED_IDR;
    }

    frame->format = AV_PIX_FMT_VIDEOTOOLBOX;
    frame->width = m_Width;
    frame->height = m_Height;
    frame->colorspace = AVCOL_SPC_BT709;
    frame->color_primaries = AVCOL_PRI_BT709;
    // PyroWave applies the BT.709 YUV matrix directly to an SDR game
    // framebuffer, whose transfer function remains sRGB.
    frame->color_trc = AVCOL_TRC_IEC61966_2_1;
    frame->color_range = AVCOL_RANGE_JPEG;
    frame->pts = du->rtpTimestamp;
    frame->data[3] = reinterpret_cast<std::uint8_t*>(pixelBuffer);

    if (!VTMetalRendererFactory::attachFrameReadyEvent(frame, completionEvent, completionValue)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Unable to attach PyrowaveKit Metal completion event");
        av_frame_free(&frame);
        m_Api.decoderClear(m_Decoder);
        return DR_NEED_IDR;
    }

    const std::uint64_t renderStartUs = LiGetMicroseconds();
    m_Renderer->renderFrame(frame);
    const std::uint64_t renderEndUs = LiGetMicroseconds();
    m_Stats.completeFrame(renderStartUs - decodeStartUs, renderEndUs - renderStartUs);

    av_frame_free(&frame);
    m_Api.decoderClear(m_Decoder);
    return DR_OK;
}

void PyroWaveMetalVideoDecoder::renderFrameOnMainThread()
{
}

void PyroWaveMetalVideoDecoder::setHdrMode(bool)
{
}

bool PyroWaveMetalVideoDecoder::notifyWindowChanged(PWINDOW_STATE_CHANGE_INFO info)
{
    return m_Renderer && m_Renderer->notifyWindowChanged(info);
}
