# PyroWave support

This fork adds PyroWave decoding to Moonlight Qt on macOS and Linux. It uses
the normal Moonlight/Sunshine transport and input path; only the negotiated
video codec and decoder are replaced.

| Platform and option | Decoder | Output path |
| --- | --- | --- |
| Linux: `PyroWave (experimental)` | Upstream C++/Vulkan PyroWave | Native Vulkan through the system `libvulkan.so.1`, followed by CPU YUV readback into Moonlight's SDL renderer |
| macOS: `PyroWave (experimental)` | Upstream C++/Vulkan PyroWave | Vulkan compute through MoltenVK, followed by CPU YUV readback |
| macOS: `PyroWave Metal v2 (experimental)` | [PyrowaveKit-moon](https://github.com/tertiumndatur/PyrowaveKit-moon) | Native Metal compute into IOSurface-backed CoreVideo buffers with GPU-side synchronization |

The Linux build does **not** use, build, or package MoltenVK. Granite opens the
native Linux Vulkan loader and selects a Vulkan device in the normal way. The
current upstream C API still copies the decoded YUV frame back to CPU memory
before presentation; the codec compute itself runs on Vulkan.

The custom Zstd transport experiments are intentionally not included.

## Linux requirements

- x86_64 or AArch64 Linux
- A Vulkan 1.2-capable GPU and driver
- Qt 6 (Qt 5.12 or newer should also work)
- GCC or Clang, CMake, Make, Git, FFmpeg, SDL2 and Opus development packages

On Debian or Ubuntu, install Moonlight's build dependencies plus CMake and the
Vulkan loader/driver:

```sh
sudo apt update
sudo apt install \
  build-essential git cmake pkg-config \
  libegl1-mesa-dev libgl1-mesa-dev libopus-dev libsdl2-dev libsdl2-ttf-dev \
  libssl-dev libavcodec-dev libavformat-dev libswscale-dev libva-dev \
  libvdpau-dev libxkbcommon-dev wayland-protocols libdrm-dev \
  qt6-base-dev qt6-declarative-dev libqt6svg6-dev qt6-wayland \
  qml6-module-qtquick-controls qml6-module-qtquick-templates \
  qml6-module-qtquick-layouts qml6-module-qtqml-workerscript \
  qml6-module-qtquick-window qml6-module-qtquick \
  libvulkan1 mesa-vulkan-drivers vulkan-tools
```

Use the vendor Vulkan package instead of `mesa-vulkan-drivers` when required
by the GPU. `vulkaninfo --summary` should work before starting Moonlight.

## Linux build

Clone recursively and run the native Linux build script:

```sh
git clone --recursive https://github.com/tertiumndatur/moonlight-qt-pyrowave.git
cd moonlight-qt-pyrowave
./scripts/build-pyrowave-client-linux.sh
```

The result is:

```text
build-pyrowave-linux/app/moonlight
build-pyrowave-linux/app/libpyrowave-shared.so.0.4.0
```

Start the produced binary directly:

```sh
./build-pyrowave-linux/app/moonlight
```

The script applies the protocol patch to the `moonlight-common-c` submodule,
builds the pinned upstream PyroWave revision without any macOS patches, builds
Moonlight with `CONFIG+=pyrowave`, and bundles the resulting `.so` beside the
executable. Useful development overrides are:

```sh
PYROWAVE_REPOSITORY=/path/to/pyrowave \
PYROWAVE_COMMIT=HEAD \
QMAKE=/path/to/qmake6 \
BUILD_DIR=/tmp/moonlight-pyrowave-linux \
./scripts/build-pyrowave-client-linux.sh
```

If the shared library is installed or stored somewhere else, select it at
runtime:

```sh
MOONLIGHT_PYROWAVE_LIBRARY=/opt/pyrowave/lib/libpyrowave-shared.so.0 \
./build-pyrowave-linux/app/moonlight
```

`GRANITE_VULKAN_LIBRARY` is optional on Linux. Leave it unset to use
`libvulkan.so.1`; set it only when testing a non-default Vulkan loader.

## macOS requirements and build

- Apple Silicon Mac running macOS 14 or newer
- Qt 6.7 or newer
- Swift 6 toolchain / Xcode command-line tools
- CMake and MoltenVK

```sh
brew install qt cmake molten-vk
./scripts/build-pyrowave-client-macos.sh
```

The result is `build-pyrowave-dual/app/Moonlight.app`. It contains the regular
Vulkan/MoltenVK decoder and the optimized native Metal decoder as independent
options. Metal remains the recommended PyroWave option on Apple Silicon.

## Server protocol

A matching Sunshine fork must advertise and negotiate the extension selected
by the client:

| Mode | `ServerCodecModeSupport` | SDP bitstream format | RTSP/SDP marker |
| --- | ---: | ---: | --- |
| PyroWave Vulkan | `SCM_PYROWAVE` (`0x00800000`) | `3` | `PYROWAVE/90000` / `x-ss-video.pyrowave:1` |
| PyroWave Metal v2 | `SCM_PYROWAVE_METAL` (`0x01000000`) | `4` | `PYROWAVE-METAL-V2/90000` / `x-ss-video.pyrowave-metal-v2:1` |
| PyroWave Metal v2 4:4:4 | `SCM_PYROWAVE_METAL_444` (`0x08000000`) | `4` | same Metal v2 marker |

Linux selects `PyroWave (experimental)` and negotiates `SCM_PYROWAVE`. Metal
codec modes are only compiled into the macOS client.

Each complete PyroWave frame is independently decodable. Sunshine must
preserve the encoded packet boundaries inside the Moonlight RTP frame payload.

## Attribution

- Moonlight Qt and moonlight-common-c retain their upstream licenses.
- [PyroWave](https://github.com/Themaister/pyrowave) and
  [PyrowaveKit](https://github.com/EthanLipnik/PyrowaveKit) are MIT licensed.
- MoltenVK retains its Apache 2.0 license and is used by the macOS Vulkan build
  only.
