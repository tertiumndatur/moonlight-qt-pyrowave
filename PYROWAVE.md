# PyroWave support

This fork adds two independent PyroWave decoders to Moonlight Qt on Apple
Silicon. Both use the normal Moonlight/Sunshine transport and input path; only
the video codec and decoder are replaced.

| Moonlight option | Decoder | Output path |
| --- | --- | --- |
| `PyroWave (experimental)` | Upstream C++/Vulkan PyroWave | Vulkan compute through MoltenVK, followed by CPU YUV readback |
| `PyroWave Metal v2 (experimental)` | [PyrowaveKit-moon](https://github.com/tertiumndatur/PyrowaveKit-moon) | Native Metal compute into IOSurface-backed CoreVideo buffers with GPU-side synchronization |

The Metal implementation is the recommended option on Apple Silicon. It keeps
decoded pixels on the GPU, submits frames asynchronously, and exposes its
packet parsing and GPU timing in Moonlight's performance overlay. The regular
Vulkan/MoltenVK implementation remains available for comparison and fallback.

The custom Zstd transport experiments are intentionally not included.

## Requirements

- Apple Silicon Mac running macOS 14 or newer
- Qt 6.7 or newer
- Swift 6 toolchain / Xcode command-line tools
- CMake and MoltenVK

Homebrew can install the non-system dependencies:

```sh
brew install qt cmake molten-vk
```

## Build

Clone recursively and run the fork build script:

```sh
git clone --recursive https://github.com/tertiumndatur/moonlight-qt-pyrowave.git
cd moonlight-qt-pyrowave
./scripts/build-pyrowave-client-macos.sh
```

The result is `build-pyrowave-dual/app/Moonlight.app`. The script:

1. applies `patches/moonlight-common-pyrowave.patch` to the checked-out
   `moonlight-common-c` submodule;
2. builds the pinned Vulkan PyroWave library and applies the macOS patches;
3. builds the pinned PyrowaveKit Metal bridge;
4. builds Moonlight with `CONFIG+=pyrowave CONFIG+=pyrowave_metal`;
5. embeds both decoder libraries, MoltenVK, and the Metal resource bundle;
6. ad-hoc signs and verifies the application bundle.

The dependency repositories and revisions can be overridden for development:

```sh
PYROWAVEKIT_REPOSITORY=/path/to/PyrowaveKit-moon \
PYROWAVEKIT_COMMIT=HEAD \
./scripts/build-pyrowave-client-macos.sh
```

## Server protocol

A matching Sunshine fork must advertise and negotiate the extension selected
by the client:

| Mode | `ServerCodecModeSupport` | SDP bitstream format | RTSP/SDP marker |
| --- | ---: | ---: | --- |
| PyroWave Vulkan | `SCM_PYROWAVE` (`0x00800000`) | `3` | `PYROWAVE/90000` / `x-ss-video.pyrowave:1` |
| PyroWave Metal v2 | `SCM_PYROWAVE_METAL` (`0x01000000`) | `4` | `PYROWAVE-METAL-V2/90000` / `x-ss-video.pyrowave-metal-v2:1` |
| PyroWave Metal v2 4:4:4 | `SCM_PYROWAVE_METAL_444` (`0x08000000`) | `4` | same Metal v2 marker |

Each complete PyroWave frame is independently decodable. Sunshine must preserve
the encoded packet boundaries inside the Moonlight RTP frame payload. Native
Metal 4:4:4 is still experimental; 4:2:0 Metal is the current recommended
streaming mode.

## Attribution

- Moonlight Qt and moonlight-common-c retain their upstream licenses.
- [PyroWave](https://github.com/Themaister/pyrowave) and
  [PyrowaveKit](https://github.com/EthanLipnik/PyrowaveKit) are MIT licensed.
- MoltenVK retains its Apache 2.0 license.
