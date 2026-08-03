# PyroWave support

This fork produces two separate Moonlight clients for Apple Silicon. Both
consume the same upstream PyroWave 0.4 bitstream and use the same
Moonlight/Sunshine protocol extension; only the local decoder differs.

| Build | Moonlight option | Decoder and output path |
| --- | --- | --- |
| Metal | `PyroWave Metal (experimental)` | Upstream native Metal decoder; three private `R8Unorm` (SDR) or `R16Unorm` (HDR10) textures are passed directly to Moonlight's Metal renderer with GPU-side event synchronization |
| Vulkan | `PyroWave (experimental)` | Upstream Vulkan decoder through MoltenVK, followed by CPU YUV readback into Moonlight's renderer |

Metal is the recommended Apple Silicon path. It does not use PyrowaveKit, a
Swift bridge, IOSurface conversion, MoltenVK, or a decoded-frame CPU copy.

The custom Zstd transport experiments are intentionally not included.

## Requirements

- Apple Silicon Mac (the Metal decoder requires Metal family Apple7 or newer)
- Qt 6.7 or newer
- Xcode command-line tools
- CMake
- MoltenVK only for the Vulkan build

Homebrew can install the dependencies for both variants:

```sh
brew install qt cmake molten-vk
```

## Build the two clients

Clone recursively and run the script once per backend:

```sh
git clone --recursive https://github.com/tertiumndatur/moonlight-qt-pyrowave.git
cd moonlight-qt-pyrowave

PYROWAVE_BACKEND=metal ./scripts/build-pyrowave-client-macos.sh
PYROWAVE_BACKEND=vulkan ./scripts/build-pyrowave-client-macos.sh
```

The results are separate application bundles:

- `build-pyrowave-metal/app/Moonlight.app`
- `build-pyrowave-vulkan/app/Moonlight.app`

The Metal bundle contains `libpyrowave-metal.0.4.0.dylib`. The Vulkan bundle
contains `libpyrowave-shared.0.4.0.dylib` and `libMoltenVK.dylib`. The script
ad-hoc signs and verifies each completed bundle.

The default backend is `metal`. Dependency locations and revisions can be
overridden for development, for example:

```sh
PYROWAVE_BACKEND=metal \
PYROWAVE_REPOSITORY=/path/to/pyrowave \
PYROWAVE_COMMIT=HEAD \
MAKE_JOBS=12 \
./scripts/build-pyrowave-client-macos.sh
```

The default pinned upstream revision is
`6d7392cf37a0b9541c555e11a4320aaa5d81cfd0`.

## Shared server protocol

The server does not select Metal or Vulkan. It advertises PyroWave chroma
capabilities; the selected Moonlight build chooses its own local decoder.

| Field | Value |
| --- | --- |
| `ServerCodecModeSupport` | `SCM_PYROWAVE` (`0x00800000`) for 4:2:0; `SCM_PYROWAVE_444` (`0x02000000`) for 4:4:4 |
| Moonlight video format | `VIDEO_FORMAT_PYROWAVE` (`0x00010000`) for 4:2:0; `VIDEO_FORMAT_PYROWAVE_444` (`0x00020000`) for 4:4:4 |
| SDP `bitStreamFormat` | `3` |
| RTSP marker | `PYROWAVE/90000` |
| SDP marker | `x-ss-video.pyrowave:1` |

HDR10 uses two additional capability and video-format pairs:

| Chroma | Server capability | Moonlight video format |
| --- | --- | --- |
| 4:2:0 10-bit | `SCM_PYROWAVE_MAIN10` (`0x04000000`) | `VIDEO_FORMAT_PYROWAVE_MAIN10` (`0x00040000`) |
| 4:4:4 10-bit | `SCM_PYROWAVE_MAIN10_444` (`0x08000000`) | `VIDEO_FORMAT_PYROWAVE_MAIN10_444` (`0x00080000`) |

Enable Moonlight's `HDR` option to request 10-bit BT.2020/PQ and its `YUV
4:4:4` option to request full chroma. The native Metal decoder writes normalized
10-bit samples into `R16Unorm` planes, and Moonlight's Metal renderer presents
them through a 10-bit HDR `CAMetalLayer` with the HDR10 mastering metadata sent
by Sunshine. The explicit capability bits prevent HDR or 4:4:4 from being
requested from an older Sunshine build.

Each compressed PyroWave packet is indivisible, so Sunshine must preserve
packet boundaries when placing data into RTP payloads. Until the server
transport records the original length of recovered variable-size packets,
PyroWave FEC should remain disabled; padded recovery payloads are not part of
the PyroWave bitstream.

## Attribution

- Moonlight Qt and moonlight-common-c retain their upstream licenses.
- [PyroWave](https://github.com/Themaister/pyrowave) is MIT licensed.
- MoltenVK retains its Apache 2.0 license.
