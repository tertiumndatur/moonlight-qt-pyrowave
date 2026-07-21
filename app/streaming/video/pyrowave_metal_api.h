#pragma once

#include <cstddef>
#include <cstdint>

struct PyroWaveMetalApi {
    using ApiVersionFn = std::uint32_t (*)();
    using DecoderCreateFn = void* (*)(std::int32_t width,
                                      std::int32_t height,
                                      std::int32_t chromaSubsampling);
    using LastCreateErrorFn = std::ptrdiff_t (*)(char* destination, std::ptrdiff_t capacity);
    using DecoderDestroyFn = void (*)(void* decoder);
    using DecoderClearFn = void (*)(void* decoder);
    using DecoderPushPacketFn = std::int32_t (*)(void* decoder,
                                                 const std::uint8_t* data,
                                                 std::ptrdiff_t size);
    using DecoderIsReadyFn = std::int32_t (*)(void* decoder);
    using DecoderSubmitNv12Fn = std::int32_t (*)(void* decoder,
                                                 void** outputPixelBuffer,
                                                 void** outputCompletionEvent,
                                                 std::uint64_t* outputCompletionValue);
    using DecoderLastMetricsFn = void (*)(void* decoder,
                                          double* outputAcquisitionMilliseconds,
                                          double* textureCreationMilliseconds,
                                          double* packetParseMilliseconds,
                                          double* metalDecodeMilliseconds,
                                          double* totalMilliseconds);
    using PixelBufferReleaseFn = void (*)(void* pixelBuffer);
    using DecoderLastErrorFn = std::ptrdiff_t (*)(void* decoder,
                                                  char* destination,
                                                  std::ptrdiff_t capacity);

    ApiVersionFn apiVersion = nullptr;
    DecoderCreateFn decoderCreate = nullptr;
    LastCreateErrorFn lastCreateError = nullptr;
    DecoderDestroyFn decoderDestroy = nullptr;
    DecoderClearFn decoderClear = nullptr;
    DecoderPushPacketFn decoderPushPacket = nullptr;
    DecoderIsReadyFn decoderIsReady = nullptr;
    DecoderSubmitNv12Fn decoderSubmitNv12 = nullptr;
    DecoderLastMetricsFn decoderLastMetrics = nullptr;
    PixelBufferReleaseFn pixelBufferRelease = nullptr;
    DecoderLastErrorFn decoderLastError = nullptr;
};
