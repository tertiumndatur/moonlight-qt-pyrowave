#pragma once

#include <cstddef>
#include <cstdint>

// Minimal copy of the unstable PyroWave 0.4 C ABI used by Moonlight. Keeping
// Vulkan types out of this header lets the client load PyroWave at runtime and
// avoids coupling Moonlight's build to a particular Vulkan SDK.

enum pyrowave_result {
    PYROWAVE_SUCCESS = 0,
    PYROWAVE_TIMEOUT = 1,
    PYROWAVE_ERROR_GENERIC = -1,
    PYROWAVE_ERROR_INVALID_ARGUMENT = -2,
    PYROWAVE_ERROR_OUT_OF_HOST_MEMORY = -3,
    PYROWAVE_ERROR_OUT_OF_DEVICE_MEMORY = -4,
    PYROWAVE_ERROR_NO_VULKAN = -5,
    PYROWAVE_ERROR_NOT_IMPLEMENTED = -6,
    PYROWAVE_ERROR_UNSUPPORTED_EXTERNAL_HANDLE = -7,
    PYROWAVE_ERROR_FAILED_EXTERNAL_HANDLE = -8,
};

enum pyrowave_chroma_subsampling {
    PYROWAVE_CHROMA_SUBSAMPLING_420 = 0,
    PYROWAVE_CHROMA_SUBSAMPLING_444 = 1,
};

enum pyrowave_cpu_buffer_format {
    PYROWAVE_CPU_BUFFER_FORMAT_NV12 = 0,
    PYROWAVE_CPU_BUFFER_FORMAT_YUV420P = 1,
    PYROWAVE_CPU_BUFFER_FORMAT_YUV444P = 2,
};

using pyrowave_device = struct pyrowave_device_opaque*;
using pyrowave_decoder = struct pyrowave_decoder_opaque*;

struct pyrowave_decoder_create_info {
    pyrowave_device device;
    int width;
    int height;
    pyrowave_chroma_subsampling chroma;
    bool fragment_path;
};

struct pyrowave_cpu_buffer {
    void* data[3];
    std::size_t row_stride_in_bytes[3];
    std::size_t plane_size_in_bytes[3];
    int width;
    int height;
    pyrowave_cpu_buffer_format format;
};

struct PyroWaveApi {
    using GetApiVersion = void (*)(std::uint32_t*, std::uint32_t*, std::uint32_t*);
    using CreateDefaultDevice = pyrowave_result (*)(pyrowave_device*);
    using DeviceDestroy = void (*)(pyrowave_device);
    using DecoderDevicePrefersFragmentPath = bool (*)(pyrowave_device);
    using DecoderCreate = pyrowave_result (*)(const pyrowave_decoder_create_info*, pyrowave_decoder*);
    using DecoderDestroy = void (*)(pyrowave_decoder);
    using DecoderClear = void (*)(pyrowave_decoder);
    using DecoderPushPacket = pyrowave_result (*)(pyrowave_decoder, const void*, std::size_t);
    using DecoderDecodeIsReady = bool (*)(pyrowave_decoder, bool);
    using DecoderDecodeCpuBufferSynchronous = pyrowave_result (*)(pyrowave_decoder, const pyrowave_cpu_buffer*);

    GetApiVersion getApiVersion = nullptr;
    CreateDefaultDevice createDefaultDevice = nullptr;
    DeviceDestroy deviceDestroy = nullptr;
    DecoderDevicePrefersFragmentPath decoderDevicePrefersFragmentPath = nullptr;
    DecoderCreate decoderCreate = nullptr;
    DecoderDestroy decoderDestroy = nullptr;
    DecoderClear decoderClear = nullptr;
    DecoderPushPacket decoderPushPacket = nullptr;
    DecoderDecodeIsReady decoderDecodeIsReady = nullptr;
    DecoderDecodeCpuBufferSynchronous decoderDecodeCpuBufferSynchronous = nullptr;
};
