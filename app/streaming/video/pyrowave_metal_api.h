#pragma once

#include <cstddef>
#include <cstdint>

// Keep the upstream Metal ABI types in a namespace so a dual-backend build can
// also include pyrowave_api.h without colliding with the Vulkan C API enums.
namespace PyroWaveMetal {

using Device = void*;
using Decoder = void*;

enum Result : std::int32_t {
    Success = 0,
};

enum ChromaSubsampling : std::int32_t {
    Chroma420 = 0,
    Chroma444 = 1,
};

using MessageCallback = void (*)(void* userdata, const char* message);

struct DeviceCreateInfo {
    void* metalDevice;
    MessageCallback messageCallback;
    void* messageUserdata;
};

struct DecoderCreateInfo {
    Device device;
    int width;
    int height;
    ChromaSubsampling chroma;
};

struct GpuBuffers {
    void* planes[3];
};

} // namespace PyroWaveMetal

struct PyroWaveMetalApi {
    using GetApiVersionFn = void (*)(std::uint32_t* major,
                                     std::uint32_t* minor,
                                     std::uint32_t* patch);
    using ResultToStringFn = const char* (*)(PyroWaveMetal::Result result);
    using DeviceIsSupportedFn = bool (*)(void* metalDevice);
    using DeviceCreateFn = PyroWaveMetal::Result (*)(
        const PyroWaveMetal::DeviceCreateInfo* info,
        PyroWaveMetal::Device* device);
    using DeviceDestroyFn = void (*)(PyroWaveMetal::Device device);
    using DecoderCreateFn = PyroWaveMetal::Result (*)(
        const PyroWaveMetal::DecoderCreateInfo* info,
        PyroWaveMetal::Decoder* decoder);
    using DecoderDestroyFn = void (*)(PyroWaveMetal::Decoder decoder);
    using DecoderClearFn = void (*)(PyroWaveMetal::Decoder decoder);
    using DecoderPushPacketFn = PyroWaveMetal::Result (*)(
        PyroWaveMetal::Decoder decoder,
        const void* data,
        std::size_t size);
    using DecoderIsReadyFn = bool (*)(PyroWaveMetal::Decoder decoder,
                                      bool allowPartialFrame);
    using DecoderDecodeGpuBufferFn = PyroWaveMetal::Result (*)(
        PyroWaveMetal::Decoder decoder,
        void* commandBuffer,
        const PyroWaveMetal::GpuBuffers* buffers);

    GetApiVersionFn getApiVersion = nullptr;
    ResultToStringFn resultToString = nullptr;
    DeviceIsSupportedFn deviceIsSupported = nullptr;
    DeviceCreateFn deviceCreate = nullptr;
    DeviceDestroyFn deviceDestroy = nullptr;
    DecoderCreateFn decoderCreate = nullptr;
    DecoderDestroyFn decoderDestroy = nullptr;
    DecoderClearFn decoderClear = nullptr;
    DecoderPushPacketFn decoderPushPacket = nullptr;
    DecoderIsReadyFn decoderIsReady = nullptr;
    DecoderDecodeGpuBufferFn decoderDecodeGpuBuffer = nullptr;
};
