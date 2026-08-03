#include "pyrowave_metal.h"
#include "pyrowave_bitstream.h"

#include "ffmpeg-renderers/renderer.h"
#include "ffmpeg-renderers/vt.h"
#include "streaming/session.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStringList>

#import <Metal/Metal.h>

#include <vector>

extern "C" {
#include <libavutil/frame.h>
}

namespace {

constexpr std::uint32_t RequiredApiMajor = 0;
constexpr std::uint32_t RequiredApiMinor = 4;

template<typename T>
bool resolveSymbol(QLibrary& library, const char* name, T& target)
{
    target = reinterpret_cast<T>(library.resolve(name));
    if (!target) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Missing PyroWave Metal symbol '%s': %s",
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
    paths.append(executableDir.absoluteFilePath("../Frameworks/libpyrowave-metal.0.4.0.dylib"));
    paths.append(executableDir.absoluteFilePath("../Frameworks/libpyrowave-metal.0.dylib"));
    paths.append(executableDir.absoluteFilePath("../Frameworks/libpyrowave-metal.dylib"));
    paths.append(executableDir.absoluteFilePath("libpyrowave-metal.0.4.0.dylib"));
    paths.append(QStringLiteral("/opt/homebrew/lib/libpyrowave-metal.0.4.0.dylib"));
    paths.append(QStringLiteral("/usr/local/lib/libpyrowave-metal.0.4.0.dylib"));
    return paths;
}

void pyrowaveMessage(void*, const char* message)
{
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                "PyroWave Metal: %s",
                message ? message : "unknown error");
}

} // namespace

PyroWaveMetalVideoDecoder::PyroWaveMetalVideoDecoder(bool testOnly)
    : m_Device(nullptr),
      m_Decoder(nullptr),
      m_CommandQueue(nullptr),
      m_SharedEvent(nullptr),
      m_SharedEventValue(0),
      m_Renderer(nullptr),
      m_Width(0),
      m_Height(0),
      m_TestOnly(testOnly),
      m_IsYUV444(false),
      m_IsHdr10(false),
      m_Stats("PyroWave Metal")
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
                        "Loaded native PyroWave Metal library: %s",
                        qPrintable(path));
            return true;
        }

        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Unable to load PyroWave Metal library '%s': %s",
                    qPrintable(path),
                    qPrintable(m_Library.errorString()));
    }

    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Unable to locate libpyrowave-metal. "
                 "Set MOONLIGHT_PYROWAVE_METAL_LIBRARY to its dylib path");
    return false;
}

bool PyroWaveMetalVideoDecoder::resolveApi()
{
    return resolveSymbol(m_Library, "pyrowave_get_api_version", m_Api.getApiVersion) &&
           resolveSymbol(m_Library, "pyrowave_result_to_string", m_Api.resultToString) &&
           resolveSymbol(m_Library, "pyrowave_device_is_supported", m_Api.deviceIsSupported) &&
           resolveSymbol(m_Library, "pyrowave_device_create", m_Api.deviceCreate) &&
           resolveSymbol(m_Library, "pyrowave_device_destroy", m_Api.deviceDestroy) &&
           resolveSymbol(m_Library, "pyrowave_decoder_create", m_Api.decoderCreate) &&
           resolveSymbol(m_Library, "pyrowave_decoder_destroy", m_Api.decoderDestroy) &&
           resolveSymbol(m_Library, "pyrowave_decoder_clear", m_Api.decoderClear) &&
           resolveSymbol(m_Library, "pyrowave_decoder_push_packet", m_Api.decoderPushPacket) &&
           resolveSymbol(m_Library, "pyrowave_decoder_decode_is_ready", m_Api.decoderIsReady) &&
           resolveSymbol(m_Library, "pyrowave_decoder_decode_gpu_buffer", m_Api.decoderDecodeGpuBuffer);
}

const char* PyroWaveMetalVideoDecoder::resultString(PyroWaveMetal::Result result) const
{
    return m_Api.resultToString ? m_Api.resultToString(result) : "unknown error";
}

bool PyroWaveMetalVideoDecoder::initialize(PDECODER_PARAMETERS params)
{
    // The upstream Metal and Vulkan backends consume the same PyroWave 0.4
    // bitstream and therefore use the same negotiated video format.
    if (!(params->videoFormat & VIDEO_FORMAT_MASK_PYROWAVE)) {
        return false;
    }

    m_IsYUV444 = (params->videoFormat & VIDEO_FORMAT_MASK_YUV444) != 0;
    m_IsHdr10 = (params->videoFormat & VIDEO_FORMAT_MASK_10BIT) != 0;
    m_Stats = PyroWaveStats(m_IsHdr10 ?
        (m_IsYUV444 ? "PyroWave Metal HDR10 4:4:4" : "PyroWave Metal HDR10 4:2:0") :
        (m_IsYUV444 ? "PyroWave Metal SDR 4:4:4" : "PyroWave Metal SDR 4:2:0"));

    if (!m_IsYUV444 && ((params->width & 1) || (params->height & 1))) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "PyroWave Metal YUV420 requires even dimensions: %dx%d",
                     params->width,
                     params->height);
        return false;
    }

    if (!loadLibrary() || !resolveApi()) {
        return false;
    }

    std::uint32_t major = 0;
    std::uint32_t minor = 0;
    std::uint32_t patch = 0;
    m_Api.getApiVersion(&major, &minor, &patch);
    if (major != RequiredApiMajor || minor < RequiredApiMinor) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Unsupported PyroWave Metal API %u.%u.%u (need %u.%u.x)",
                     major,
                     minor,
                     patch,
                     RequiredApiMajor,
                     RequiredApiMinor);
        return false;
    }

    m_Renderer = VTMetalRendererFactory::createRenderer(false);
    if (!m_Renderer || !m_Renderer->initialize(params)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Unable to initialize the Metal renderer for PyroWave");
        return false;
    }

    auto metalDevice = static_cast<id<MTLDevice>>(
        VTMetalRendererFactory::getMetalDevice(m_Renderer));
    if (!metalDevice || !m_Api.deviceIsSupported(static_cast<void*>(metalDevice))) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "The selected Metal GPU does not support PyroWave (Apple7 or newer required)");
        return false;
    }

    PyroWaveMetal::DeviceCreateInfo deviceInfo {};
    deviceInfo.metalDevice = static_cast<void*>(metalDevice);
    deviceInfo.messageCallback = pyrowaveMessage;
    PyroWaveMetal::Result result = m_Api.deviceCreate(&deviceInfo, &m_Device);
    if (result != PyroWaveMetal::Success) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "PyroWave failed to initialize Metal: %s",
                     resultString(result));
        return false;
    }

    PyroWaveMetal::DecoderCreateInfo decoderInfo {};
    decoderInfo.device = m_Device;
    decoderInfo.width = params->width;
    decoderInfo.height = params->height;
    decoderInfo.chroma = m_IsYUV444 ?
        PyroWaveMetal::Chroma444 :
        PyroWaveMetal::Chroma420;
    result = m_Api.decoderCreate(&decoderInfo, &m_Decoder);
    if (result != PyroWaveMetal::Success) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "PyroWave failed to create a %dx%d Metal decoder: %s",
                     params->width,
                     params->height,
                     resultString(result));
        return false;
    }

    id<MTLCommandQueue> commandQueue = [metalDevice newCommandQueue];
    id<MTLSharedEvent> sharedEvent = [metalDevice newSharedEvent];
    if (!commandQueue || !sharedEvent) {
        [commandQueue release];
        [sharedEvent release];
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Unable to create the PyroWave Metal command queue or shared event");
        return false;
    }
    m_CommandQueue = static_cast<void*>(commandQueue);
    m_SharedEvent = static_cast<void*>(sharedEvent);

    m_Width = params->width;
    m_Height = params->height;
    m_Stats.initialize(m_Width, m_Height);

    if (!m_TestOnly) {
        Session::get()->getOverlayManager().setOverlayRenderer(m_Renderer);
        m_Renderer->prepareToRender();
    }

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Native PyroWave Metal %u.%u.%u decoder initialized for %dx%d %s YUV 4:%s using %s",
                major,
                minor,
                patch,
                m_Width,
                m_Height,
                m_IsHdr10 ? "10-bit HDR10" : "8-bit SDR",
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

    auto commandQueue = static_cast<id<MTLCommandQueue>>(m_CommandQueue);
    if (commandQueue) {
        id<MTLCommandBuffer> drain = [commandQueue commandBuffer];
        [drain commit];
        [drain waitUntilCompleted];
    }

    if (m_Decoder && m_Api.decoderDestroy) {
        m_Api.decoderDestroy(m_Decoder);
        m_Decoder = nullptr;
    }
    if (m_Device && m_Api.deviceDestroy) {
        m_Api.deviceDestroy(m_Device);
        m_Device = nullptr;
    }

    [static_cast<id<MTLSharedEvent>>(m_SharedEvent) release];
    [commandQueue release];
    m_SharedEvent = nullptr;
    m_CommandQueue = nullptr;
    m_SharedEventValue = 0;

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
    return true;
}

int PyroWaveMetalVideoDecoder::getDecoderCapabilities()
{
    return 0;
}

int PyroWaveMetalVideoDecoder::getDecoderColorspace()
{
    return m_IsHdr10 ? COLORSPACE_REC_2020 : COLORSPACE_REC_709;
}

int PyroWaveMetalVideoDecoder::getDecoderColorRange()
{
    return m_IsHdr10 ? COLOR_RANGE_LIMITED : COLOR_RANGE_FULL;
}

QSize PyroWaveMetalVideoDecoder::getDecoderMaxResolution()
{
    return QSize(8192, 8192);
}

int PyroWaveMetalVideoDecoder::submitDecodeUnit(PDECODE_UNIT du)
{
    if (!m_Decoder || !m_CommandQueue || !m_SharedEvent || !m_Renderer) {
        return DR_NEED_IDR;
    }

    m_Stats.beginFrame(du);
    const std::uint64_t decodeStartUs = LiGetMicroseconds();

    m_Api.decoderClear(m_Decoder);
    std::vector<std::uint8_t> bitstream;
    if (!assemblePyroWaveBitstream(du, bitstream)) {
        return DR_NEED_IDR;
    }

    PyroWaveMetal::Result result = m_Api.decoderPushPacket(
        m_Decoder,
        bitstream.data(),
        bitstream.size());
    if (result != PyroWaveMetal::Success) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "PyroWave Metal rejected frame %d (%zu bytes): %s",
                    du->frameNumber,
                    bitstream.size(),
                    resultString(result));
        m_Api.decoderClear(m_Decoder);
        return DR_NEED_IDR;
    }

    if (!m_Api.decoderIsReady(m_Decoder, false)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "PyroWave Metal frame %d is incomplete",
                    du->frameNumber);
        m_Api.decoderClear(m_Decoder);
        return DR_NEED_IDR;
    }

    @autoreleasepool {
        auto commandQueue = static_cast<id<MTLCommandQueue>>(m_CommandQueue);
        auto sharedEvent = static_cast<id<MTLSharedEvent>>(m_SharedEvent);
        id<MTLDevice> metalDevice = commandQueue.device;

        id<MTLTexture> textures[3] = {};
        for (int plane = 0; plane < 3; plane++) {
            const bool chromaPlane = plane != 0;
            const int planeWidth = chromaPlane && !m_IsYUV444 ? m_Width / 2 : m_Width;
            const int planeHeight = chromaPlane && !m_IsYUV444 ? m_Height / 2 : m_Height;
            auto descriptor = [MTLTextureDescriptor
                texture2DDescriptorWithPixelFormat:m_IsHdr10 ? MTLPixelFormatR16Unorm : MTLPixelFormatR8Unorm
                                             width:planeWidth
                                            height:planeHeight
                                         mipmapped:NO];
            descriptor.storageMode = MTLStorageModePrivate;
            descriptor.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
            textures[plane] = [metalDevice newTextureWithDescriptor:descriptor];
            if (!textures[plane]) {
                SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                             "Unable to allocate PyroWave Metal output plane %d",
                             plane);
                for (int i = 0; i < 3; i++) {
                    [textures[i] release];
                }
                m_Api.decoderClear(m_Decoder);
                return DR_NEED_IDR;
            }
        }

        id<MTLCommandBuffer> commandBuffer = [commandQueue commandBuffer];
        if (!commandBuffer) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                         "Unable to create a PyroWave Metal command buffer");
            for (id<MTLTexture> texture : textures) {
                [texture release];
            }
            m_Api.decoderClear(m_Decoder);
            return DR_NEED_IDR;
        }

        PyroWaveMetal::GpuBuffers output {};
        for (int plane = 0; plane < 3; plane++) {
            output.planes[plane] = static_cast<void*>(textures[plane]);
        }

        result = m_Api.decoderDecodeGpuBuffer(
            m_Decoder,
            static_cast<void*>(commandBuffer),
            &output);
        m_Api.decoderClear(m_Decoder);
        if (result != PyroWaveMetal::Success) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "PyroWave Metal failed to decode frame %d: %s",
                        du->frameNumber,
                        resultString(result));
            for (id<MTLTexture> texture : textures) {
                [texture release];
            }
            return DR_NEED_IDR;
        }

        const std::uint64_t readyValue = ++m_SharedEventValue;
        [commandBuffer encodeSignalEvent:sharedEvent value:readyValue];

        AVFrame* frame = av_frame_alloc();
        if (!frame) {
            [commandBuffer commit];
            for (id<MTLTexture> texture : textures) {
                [texture release];
            }
            return DR_NEED_IDR;
        }

        frame->format = m_IsHdr10 ?
            (m_IsYUV444 ? AV_PIX_FMT_YUV444P10 : AV_PIX_FMT_YUV420P10) :
            (m_IsYUV444 ? AV_PIX_FMT_YUV444P : AV_PIX_FMT_YUV420P);
        frame->width = m_Width;
        frame->height = m_Height;
        frame->colorspace = m_IsHdr10 ? AVCOL_SPC_BT2020_NCL : AVCOL_SPC_BT709;
        frame->color_primaries = m_IsHdr10 ? AVCOL_PRI_BT2020 : AVCOL_PRI_BT709;
        frame->color_trc = m_IsHdr10 ? AVCOL_TRC_SMPTE2084 : AVCOL_TRC_IEC61966_2_1;
        frame->color_range = m_IsHdr10 ? AVCOL_RANGE_MPEG : AVCOL_RANGE_JPEG;
        frame->pts = du->rtpTimestamp;

        void* opaqueTextures[3] = {
            static_cast<void*>(textures[0]),
            static_cast<void*>(textures[1]),
            static_cast<void*>(textures[2]),
        };
        if (!VTMetalRendererFactory::attachExternalTextures(
                frame,
                opaqueTextures,
                3,
                static_cast<void*>(sharedEvent),
                readyValue)) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                         "Unable to attach PyroWave Metal output textures");
            [commandBuffer commit];
            av_frame_free(&frame);
            for (id<MTLTexture> texture : textures) {
                [texture release];
            }
            return DR_NEED_IDR;
        }

        for (id<MTLTexture> texture : textures) {
            [texture release];
        }
        [commandBuffer commit];

        const std::uint64_t renderStartUs = LiGetMicroseconds();
        m_Renderer->renderFrame(frame);
        const std::uint64_t renderEndUs = LiGetMicroseconds();
        m_Stats.completeFrame(renderStartUs - decodeStartUs,
                              renderEndUs - renderStartUs);
        av_frame_free(&frame);
    }

    return DR_OK;
}

void PyroWaveMetalVideoDecoder::renderFrameOnMainThread()
{
}

void PyroWaveMetalVideoDecoder::setHdrMode(bool enabled)
{
    if (m_Renderer) {
        m_Renderer->setHdrMode(enabled);
    }
}

bool PyroWaveMetalVideoDecoder::notifyWindowChanged(PWINDOW_STATE_CHANGE_INFO info)
{
    return m_Renderer && m_Renderer->notifyWindowChanged(info);
}
