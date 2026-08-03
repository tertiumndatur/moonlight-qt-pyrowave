#pragma once

#include "renderer.h"

#include <cstdint>

#ifdef __OBJC__
#import <Metal/Metal.h>
class VTBaseRenderer : public IFFmpegRenderer {
public:
    VTBaseRenderer(IFFmpegRenderer::RendererType type);
    virtual ~VTBaseRenderer();
    bool checkDecoderCapabilities(id<MTLDevice> device, PDECODER_PARAMETERS params);
    void setHdrMode(bool enabled) override;

protected:
    bool isAppleSilicon();

    bool m_HdrMetadataChanged; // Manual reset
    CFDataRef m_MasteringDisplayColorVolume;
    CFDataRef m_ContentLightLevelInfo;
};
#endif

// A factory is required to avoid pulling in
// incompatible Objective-C headers.

class VTMetalRendererFactory {
public:
    static
    IFFmpegRenderer* createRenderer(bool hwAccel);

    // Returns the renderer's id<MTLDevice> as a non-owning opaque pointer.
    static
    void* getMetalDevice(IFFmpegRenderer* renderer);

    // Retains three caller-provided id<MTLTexture> planes and an optional
    // id<MTLSharedEvent> until the AVFrame is released. This lets native GPU
    // decoders hand their output directly to the Metal renderer.
    static
    bool attachExternalTextures(AVFrame* frame,
                                void* const planes[3],
                                int planeCount,
                                void* sharedEvent,
                                std::uint64_t value);
};

class VTRendererFactory {
public:
    static
    IFFmpegRenderer* createRenderer();
};
