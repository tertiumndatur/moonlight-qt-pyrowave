#include "pyrowave.h"
#include "pyrowave_bitstream.h"

#include "ffmpeg-renderers/renderer.h"
#include "ffmpeg-renderers/sdlvid.h"
#ifdef Q_OS_MACOS
#include "ffmpeg-renderers/vt.h"
#endif
#include "streaming/session.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutexLocker>
#include <QStringList>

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
                     "Missing PyroWave symbol '%s': %s",
                     name,
                     qPrintable(library.errorString()));
        return false;
    }

    return true;
}

QStringList libraryCandidates()
{
    QStringList paths;
    const QString overridePath = qEnvironmentVariable("MOONLIGHT_PYROWAVE_LIBRARY");
    if (!overridePath.isEmpty()) {
        paths.append(overridePath);
    }

    const QDir executableDir(QCoreApplication::applicationDirPath());
#ifdef Q_OS_MACOS
    paths.append(executableDir.absoluteFilePath("../Frameworks/libpyrowave-shared.0.4.0.dylib"));
    paths.append(executableDir.absoluteFilePath("../Frameworks/libpyrowave-shared.0.dylib"));
    paths.append(executableDir.absoluteFilePath("libpyrowave-shared.0.4.0.dylib"));
    paths.append(QStringLiteral("/opt/homebrew/lib/libpyrowave-shared.0.4.0.dylib"));
    paths.append(QStringLiteral("/usr/local/lib/libpyrowave-shared.0.4.0.dylib"));
#elif defined(Q_OS_LINUX)
    paths.append(executableDir.absoluteFilePath("libpyrowave-shared.so.0.4.0"));
    paths.append(executableDir.absoluteFilePath("libpyrowave-shared.so.0"));
    paths.append(executableDir.absoluteFilePath("libpyrowave-shared.so"));
    paths.append(executableDir.absoluteFilePath("../lib/libpyrowave-shared.so.0.4.0"));
    paths.append(executableDir.absoluteFilePath("../lib/libpyrowave-shared.so.0"));
    paths.append(QStringLiteral("/usr/local/lib/libpyrowave-shared.so.0.4.0"));
    paths.append(QStringLiteral("/usr/local/lib/libpyrowave-shared.so.0"));
    paths.append(QStringLiteral("/usr/lib/libpyrowave-shared.so.0.4.0"));
    paths.append(QStringLiteral("/usr/lib/libpyrowave-shared.so.0"));
    paths.append(QStringLiteral("/usr/lib64/libpyrowave-shared.so.0"));
    paths.append(QStringLiteral("/usr/lib/x86_64-linux-gnu/libpyrowave-shared.so.0"));
    paths.append(QStringLiteral("/usr/lib/aarch64-linux-gnu/libpyrowave-shared.so.0"));

    // Let the dynamic loader search LD_LIBRARY_PATH and its configured cache.
    paths.append(QStringLiteral("pyrowave-shared"));
    paths.append(QStringLiteral("libpyrowave-shared.so.0"));
#endif

    return paths;
}

#ifdef Q_OS_MACOS
QStringList moltenVkCandidates()
{
    QStringList paths;
    const QString overridePath = qEnvironmentVariable("GRANITE_VULKAN_LIBRARY");
    if (!overridePath.isEmpty()) {
        paths.append(overridePath);
    }

    const QDir executableDir(QCoreApplication::applicationDirPath());
    paths.append(executableDir.absoluteFilePath("../Frameworks/libMoltenVK.dylib"));
    paths.append(executableDir.absoluteFilePath("../Frameworks/MoltenVK.framework/MoltenVK"));
    paths.append(QStringLiteral("/opt/homebrew/opt/molten-vk/lib/libMoltenVK.dylib"));
    paths.append(QStringLiteral("/usr/local/opt/molten-vk/lib/libMoltenVK.dylib"));

    return paths;
}
#endif

const char* pyrowaveDecoderName()
{
#ifdef Q_OS_MACOS
    return "PyroWave Vulkan/MoltenVK";
#else
    return "PyroWave Vulkan";
#endif
}

IFFmpegRenderer* createPyroWaveRenderer()
{
#ifdef Q_OS_MACOS
    // The VideoToolbox Metal renderer also supports software YUV frames. It
    // uploads the individual planes and performs YUV-to-RGB conversion in the
    // fragment shader. With V-Sync enabled it late-latches frames through
    // CAMetalDisplayLink instead of blocking the decoder thread in Present().
    return VTMetalRendererFactory::createRenderer(false);
#else
    return new SdlRenderer();
#endif
}

} // namespace

PyroWaveVideoDecoder::PyroWaveVideoDecoder(bool testOnly)
    : m_Device(nullptr),
      m_Decoder(nullptr),
      m_Renderer(nullptr),
      m_Frame(nullptr),
      m_PendingFrame(nullptr),
      m_PendingDecodeTimeUs(0),
      m_Width(0),
      m_Height(0),
      m_RenderOnMainThread(false),
      m_TestOnly(testOnly),
      m_Stats(pyrowaveDecoderName())
{
}

PyroWaveVideoDecoder::~PyroWaveVideoDecoder()
{
    reset();
}

bool PyroWaveVideoDecoder::initializeVulkanLoader()
{
#ifdef Q_OS_MACOS
    if (!qEnvironmentVariable("GRANITE_VULKAN_LIBRARY").isEmpty()) {
        return true;
    }

    for (const QString& path : moltenVkCandidates()) {
        if (QFileInfo(path).isFile()) {
            qputenv("GRANITE_VULKAN_LIBRARY", QFile::encodeName(path));
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Using MoltenVK for PyroWave: %s",
                        qPrintable(path));
            return true;
        }
    }

    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Unable to locate MoltenVK. Set GRANITE_VULKAN_LIBRARY to libMoltenVK.dylib");
    return false;
#else
    const QString overridePath = qEnvironmentVariable("GRANITE_VULKAN_LIBRARY");
    if (overridePath.isEmpty()) {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Using the native system Vulkan loader for PyroWave");
    }
    else {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Using the Vulkan loader selected by GRANITE_VULKAN_LIBRARY: %s",
                    qPrintable(overridePath));
    }
    return true;
#endif
}

bool PyroWaveVideoDecoder::loadLibrary()
{
    for (const QString& path : libraryCandidates()) {
        const QFileInfo candidate(path);
        if (candidate.isAbsolute() && !candidate.isFile()) {
            continue;
        }

        m_Library.setFileName(path);
        if (m_Library.load()) {
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                        "Loaded PyroWave library: %s",
                        qPrintable(path));
            return true;
        }

        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Unable to load PyroWave library '%s': %s",
                    qPrintable(path),
                    qPrintable(m_Library.errorString()));
    }

    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Unable to locate libpyrowave. Set MOONLIGHT_PYROWAVE_LIBRARY to the shared library path");
    return false;
}

bool PyroWaveVideoDecoder::resolveApi()
{
    return resolveSymbol(m_Library, "pyrowave_get_api_version", m_Api.getApiVersion) &&
           resolveSymbol(m_Library, "pyrowave_create_default_device", m_Api.createDefaultDevice) &&
           resolveSymbol(m_Library, "pyrowave_device_destroy", m_Api.deviceDestroy) &&
           resolveSymbol(m_Library, "pyrowave_decoder_device_prefers_fragment_path", m_Api.decoderDevicePrefersFragmentPath) &&
           resolveSymbol(m_Library, "pyrowave_decoder_create", m_Api.decoderCreate) &&
           resolveSymbol(m_Library, "pyrowave_decoder_destroy", m_Api.decoderDestroy) &&
           resolveSymbol(m_Library, "pyrowave_decoder_clear", m_Api.decoderClear) &&
           resolveSymbol(m_Library, "pyrowave_decoder_push_packet", m_Api.decoderPushPacket) &&
           resolveSymbol(m_Library, "pyrowave_decoder_decode_is_ready", m_Api.decoderDecodeIsReady) &&
           resolveSymbol(m_Library, "pyrowave_decoder_decode_cpu_buffer_synchronous", m_Api.decoderDecodeCpuBufferSynchronous);
}

bool PyroWaveVideoDecoder::initialize(PDECODER_PARAMETERS params)
{
    if (!(params->videoFormat & VIDEO_FORMAT_MASK_PYROWAVE)) {
        return false;
    }

    m_Stats = PyroWaveStats(pyrowaveDecoderName());

    if ((params->width & 1) || (params->height & 1)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "PyroWave YUV420 requires even dimensions: %dx%d",
                     params->width,
                     params->height);
        return false;
    }

    if (!initializeVulkanLoader() || !loadLibrary() || !resolveApi()) {
        return false;
    }

    std::uint32_t major = 0;
    std::uint32_t minor = 0;
    std::uint32_t patch = 0;
    m_Api.getApiVersion(&major, &minor, &patch);
    if (major != RequiredApiMajor || minor < RequiredApiMinor) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Unsupported PyroWave API version %u.%u.%u (need %u.%u.x)",
                     major, minor, patch, RequiredApiMajor, RequiredApiMinor);
        return false;
    }

    pyrowave_result result = m_Api.createDefaultDevice(&m_Device);
    if (result != PYROWAVE_SUCCESS) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "PyroWave failed to create a Vulkan device: %d",
                     static_cast<int>(result));
        return false;
    }

    pyrowave_decoder_create_info decoderInfo {};
    decoderInfo.device = m_Device;
    decoderInfo.width = params->width;
    decoderInfo.height = params->height;
    decoderInfo.chroma = PYROWAVE_CHROMA_SUBSAMPLING_420;
    decoderInfo.fragment_path = qEnvironmentVariableIntValue("MOONLIGHT_PYROWAVE_FRAGMENT_PATH") != 0;

    result = m_Api.decoderCreate(&decoderInfo, &m_Decoder);
    if (result != PYROWAVE_SUCCESS) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "PyroWave failed to create a %dx%d decoder: %d",
                     params->width,
                     params->height,
                     static_cast<int>(result));
        return false;
    }

    m_Width = params->width;
    m_Height = params->height;
    m_Stats.initialize(m_Width, m_Height);

    m_Frame = av_frame_alloc();
    if (!m_Frame) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Unable to allocate PyroWave output frame");
        return false;
    }

    m_Frame->format = AV_PIX_FMT_YUV420P;
    m_Frame->width = m_Width;
    m_Frame->height = m_Height;
    m_Frame->colorspace = AVCOL_SPC_BT709;
    m_Frame->color_range = AVCOL_RANGE_JPEG;
    if (av_frame_get_buffer(m_Frame, 64) < 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Unable to allocate PyroWave YUV output buffers");
        return false;
    }

    m_Renderer = createPyroWaveRenderer();
    if (!m_Renderer->initialize(params)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Unable to initialize renderer for PyroWave");
        return false;
    }
    m_RenderOnMainThread = !m_TestOnly && !m_Renderer->isRenderThreadSupported();

    if (!m_TestOnly) {
        Session::get()->getOverlayManager().setOverlayRenderer(m_Renderer);
        m_Renderer->prepareToRender();
    }

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "PyroWave %u.%u.%u decoder initialized for %dx%d YUV420 using %s",
                major, minor, patch, m_Width, m_Height, m_Renderer->getRendererName());
    return true;
}

void PyroWaveVideoDecoder::reset()
{
    if (!m_TestOnly && Session::get() != nullptr) {
        Session::get()->getOverlayManager().setOverlayRenderer(nullptr);
    }

    delete m_Renderer;
    m_Renderer = nullptr;

    {
        QMutexLocker locker(&m_PendingFrameMutex);
        av_frame_free(&m_PendingFrame);
        m_PendingDecodeTimeUs = 0;
    }

    av_frame_free(&m_Frame);

    if (m_Decoder && m_Api.decoderDestroy) {
        m_Api.decoderDestroy(m_Decoder);
        m_Decoder = nullptr;
    }
    if (m_Device && m_Api.deviceDestroy) {
        m_Api.deviceDestroy(m_Device);
        m_Device = nullptr;
    }

    if (m_Library.isLoaded()) {
        m_Library.unload();
    }
}

bool PyroWaveVideoDecoder::isHardwareAccelerated()
{
    return true;
}

bool PyroWaveVideoDecoder::isAlwaysFullScreen()
{
    return false;
}

bool PyroWaveVideoDecoder::isHdrSupported()
{
    return false;
}

int PyroWaveVideoDecoder::getDecoderCapabilities()
{
    // PyroWave is intra-only, so reference-frame invalidation is unnecessary.
    return 0;
}

int PyroWaveVideoDecoder::getDecoderColorspace()
{
    return COLORSPACE_REC_709;
}

int PyroWaveVideoDecoder::getDecoderColorRange()
{
    return COLOR_RANGE_FULL;
}

QSize PyroWaveVideoDecoder::getDecoderMaxResolution()
{
    return QSize(8192, 8192);
}

int PyroWaveVideoDecoder::submitDecodeUnit(PDECODE_UNIT du)
{
    if (!m_Decoder || !m_Frame || !m_Renderer) {
        return DR_NEED_IDR;
    }

    {
        QMutexLocker locker(&m_StatsMutex);
        m_Stats.beginFrame(du);
    }
    const std::uint64_t decodeStartUs = LiGetMicroseconds();

    m_Api.decoderClear(m_Decoder);

    std::vector<std::uint8_t> bitstream;
    if (!assemblePyroWaveBitstream(du, bitstream)) {
        m_Api.decoderClear(m_Decoder);
        return DR_NEED_IDR;
    }

    const pyrowave_result pushResult = m_Api.decoderPushPacket(m_Decoder, bitstream.data(), bitstream.size());
    if (pushResult != PYROWAVE_SUCCESS) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "PyroWave rejected frame %d (%zu bytes): %d",
                    du->frameNumber,
                    bitstream.size(),
                    static_cast<int>(pushResult));
        m_Api.decoderClear(m_Decoder);
        return DR_NEED_IDR;
    }

    if (!m_Api.decoderDecodeIsReady(m_Decoder, false)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "PyroWave frame %d is incomplete",
                    du->frameNumber);
        m_Api.decoderClear(m_Decoder);
        return DR_NEED_IDR;
    }

    if (av_frame_make_writable(m_Frame) < 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Unable to make PyroWave output frame writable");
        m_Api.decoderClear(m_Decoder);
        return DR_NEED_IDR;
    }

    pyrowave_cpu_buffer output {};
    output.data[0] = m_Frame->data[0];
    output.data[1] = m_Frame->data[1];
    output.data[2] = m_Frame->data[2];
    output.row_stride_in_bytes[0] = static_cast<std::size_t>(m_Frame->linesize[0]);
    output.row_stride_in_bytes[1] = static_cast<std::size_t>(m_Frame->linesize[1]);
    output.row_stride_in_bytes[2] = static_cast<std::size_t>(m_Frame->linesize[2]);
    output.plane_size_in_bytes[0] = output.row_stride_in_bytes[0] * static_cast<std::size_t>(m_Height);
    output.plane_size_in_bytes[1] = output.row_stride_in_bytes[1] * static_cast<std::size_t>(m_Height / 2);
    output.plane_size_in_bytes[2] = output.row_stride_in_bytes[2] * static_cast<std::size_t>(m_Height / 2);
    output.width = m_Width;
    output.height = m_Height;
    output.format = PYROWAVE_CPU_BUFFER_FORMAT_YUV420P;

    const pyrowave_result result = m_Api.decoderDecodeCpuBufferSynchronous(m_Decoder, &output);
    m_Api.decoderClear(m_Decoder);
    if (result != PYROWAVE_SUCCESS) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "PyroWave failed to decode frame %d: %d",
                    du->frameNumber,
                    static_cast<int>(result));
        return DR_NEED_IDR;
    }

    m_Frame->pts = du->rtpTimestamp;
    AVFrame* displayFrame = av_frame_clone(m_Frame);
    if (!displayFrame) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Unable to retain PyroWave frame for presentation");
        return DR_NEED_IDR;
    }

    if (!m_RenderOnMainThread) {
        const std::uint64_t renderStartUs = LiGetMicroseconds();
        m_Renderer->renderFrame(displayFrame);
        const std::uint64_t renderEndUs = LiGetMicroseconds();
        av_frame_free(&displayFrame);

        QMutexLocker locker(&m_StatsMutex);
        m_Stats.completeFrame(renderStartUs - decodeStartUs, renderEndUs - renderStartUs);
        return DR_OK;
    }

    {
        QMutexLocker locker(&m_PendingFrameMutex);
        av_frame_free(&m_PendingFrame);
        m_PendingFrame = displayFrame;
        m_PendingDecodeTimeUs = LiGetMicroseconds() - decodeStartUs;
    }

    // SDL's OpenGL renderer (used by Gamescope) may only be accessed from the
    // main thread. Queue a presentation event instead of calling into SDL from
    // Moonlight's decoder thread.
    SDL_Event event {};
    event.type = SDL_USEREVENT;
    event.user.code = SDL_CODE_FRAME_READY;
    if (SDL_PushEvent(&event) < 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Unable to queue PyroWave frame for presentation: %s",
                     SDL_GetError());
        return DR_NEED_IDR;
    }

    return DR_OK;
}

void PyroWaveVideoDecoder::renderFrameOnMainThread()
{
    if (!m_RenderOnMainThread) {
        return;
    }

    AVFrame* displayFrame = nullptr;
    std::uint64_t decodeTimeUs = 0;
    {
        QMutexLocker locker(&m_PendingFrameMutex);
        displayFrame = m_PendingFrame;
        m_PendingFrame = nullptr;
        decodeTimeUs = m_PendingDecodeTimeUs;
        m_PendingDecodeTimeUs = 0;
    }

    if (!displayFrame || !m_Renderer) {
        av_frame_free(&displayFrame);
        return;
    }

    const std::uint64_t renderStartUs = LiGetMicroseconds();
    m_Renderer->renderFrame(displayFrame);
    const std::uint64_t renderEndUs = LiGetMicroseconds();
    av_frame_free(&displayFrame);

    QMutexLocker locker(&m_StatsMutex);
    m_Stats.completeFrame(decodeTimeUs, renderEndUs - renderStartUs);
}

void PyroWaveVideoDecoder::setHdrMode(bool)
{
    // PyroWave 0.4 currently exposes only 8-bit output.
}

bool PyroWaveVideoDecoder::notifyWindowChanged(PWINDOW_STATE_CHANGE_INFO info)
{
    return m_Renderer && m_Renderer->notifyWindowChanged(info);
}
