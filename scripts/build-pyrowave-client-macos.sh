#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
DEPS_DIR="$ROOT/.deps"
PYROWAVE_BACKEND=${PYROWAVE_BACKEND:-metal}
BUILD_DIR=${BUILD_DIR:-"$ROOT/build-pyrowave-$PYROWAVE_BACKEND"}

PYROWAVE_REPOSITORY=${PYROWAVE_REPOSITORY:-https://github.com/Themaister/pyrowave.git}
PYROWAVE_COMMIT=${PYROWAVE_COMMIT:-6d7392cf37a0b9541c555e11a4320aaa5d81cfd0}
PYROWAVE_SOURCE=${PYROWAVE_SOURCE:-"$DEPS_DIR/pyrowave-$PYROWAVE_BACKEND"}
PYROWAVE_BUILD="$PYROWAVE_SOURCE/build-macos-$PYROWAVE_BACKEND"

QT_PREFIX=${QT_PREFIX:-/opt/homebrew/opt/qt}
MOLTENVK_PREFIX=${MOLTENVK_PREFIX:-/opt/homebrew/opt/molten-vk}
MAKE_JOBS=${MAKE_JOBS:-8}

die() {
    echo "error: $*" >&2
    exit 1
}

apply_patch_once() {
    repository=$1
    patch=$2

    if git -C "$repository" apply --check "$patch" >/dev/null 2>&1; then
        git -C "$repository" apply "$patch"
    elif git -C "$repository" apply --reverse --check "$patch" >/dev/null 2>&1; then
        echo "Already applied: $patch"
    else
        die "cannot apply $patch cleanly in $repository"
    fi
}

clone_or_update() {
    repository=$1
    destination=$2
    revision=$3

    if [ ! -e "$destination/.git" ]; then
        git clone "$repository" "$destination"
    fi

    if [ "$revision" = HEAD ]; then
        return
    fi

    if ! git -C "$destination" cat-file -e "$revision^{commit}" 2>/dev/null; then
        git -C "$destination" fetch origin "$revision"
    fi
    git -C "$destination" checkout --detach "$revision"
}

if [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
    die "this build currently targets Apple Silicon macOS only"
fi

case "$PYROWAVE_BACKEND" in
    metal|vulkan)
        ;;
    *)
        die "PYROWAVE_BACKEND must be 'metal' or 'vulkan'"
        ;;
esac

for command in git cmake make python3 codesign; do
    command -v "$command" >/dev/null 2>&1 || die "missing required command: $command"
done

QMAKE="$QT_PREFIX/bin/qmake6"
MACDEPLOYQT="$QT_PREFIX/bin/macdeployqt"
[ -x "$QMAKE" ] && [ -x "$MACDEPLOYQT" ] || die "Qt 6 was not found at $QT_PREFIX"

git -C "$ROOT" submodule update --init --recursive
apply_patch_once \
    "$ROOT/moonlight-common-c/moonlight-common-c" \
    "$ROOT/patches/moonlight-common-pyrowave.patch"

mkdir -p "$DEPS_DIR"
clone_or_update "$PYROWAVE_REPOSITORY" "$PYROWAVE_SOURCE" "$PYROWAVE_COMMIT"

if [ "$PYROWAVE_BACKEND" = metal ]; then
    cmake -S "$PYROWAVE_SOURCE/metal" -B "$PYROWAVE_BUILD" \
        -DCMAKE_BUILD_TYPE=Release
    cmake --build "$PYROWAVE_BUILD" --target pyrowave-metal --parallel
    QMAKE_CONFIG=pyrowave_metal
    PYROWAVE_DYLIB="$PYROWAVE_BUILD/libpyrowave-metal.0.4.0.dylib"
else
    [ -f "$MOLTENVK_PREFIX/lib/libMoltenVK.dylib" ] || \
        die "MoltenVK was not found at $MOLTENVK_PREFIX"

    GRANITE_COMMIT=$(awk -F= '/^GRANITE_COMMIT=/{print $2; exit}' \
        "$PYROWAVE_SOURCE/checkout_granite.sh")
    [ -n "$GRANITE_COMMIT" ] || die "cannot determine the pinned Granite revision"
    if [ -d "$PYROWAVE_SOURCE/Granite/.git" ] &&
            git -C "$PYROWAVE_SOURCE/Granite" cat-file -e "$GRANITE_COMMIT^{commit}" 2>/dev/null; then
        git -C "$PYROWAVE_SOURCE/Granite" checkout --detach "$GRANITE_COMMIT"
    else
        (cd "$PYROWAVE_SOURCE" && ./checkout_granite.sh)
    fi
    git -C "$PYROWAVE_SOURCE/Granite" submodule update --init \
        third_party/stb/stb \
        third_party/rapidjson
    apply_patch_once "$PYROWAVE_SOURCE" "$ROOT/patches/pyrowave-macos.patch"
    apply_patch_once "$PYROWAVE_SOURCE/Granite" "$ROOT/patches/granite-macos-timer.patch"

    cmake -S "$PYROWAVE_SOURCE" -B "$PYROWAVE_BUILD" \
        -DCMAKE_BUILD_TYPE=Release \
        -DPYROWAVE_DEVEL=OFF
    cmake --build "$PYROWAVE_BUILD" --target pyrowave-shared --parallel
    QMAKE_CONFIG=pyrowave
    PYROWAVE_DYLIB="$PYROWAVE_BUILD/libpyrowave-shared.0.4.0.dylib"
fi

[ -f "$PYROWAVE_DYLIB" ] || die "PyroWave library was not produced: $PYROWAVE_DYLIB"

if [ ! -d "$ROOT/libs/mac" ]; then
    (cd "$ROOT" && python3 setup-deps.py)
fi

mkdir -p "$BUILD_DIR"
(cd "$BUILD_DIR" && "$QMAKE" "$ROOT/moonlight-qt.pro" \
    QMAKE_APPLE_DEVICE_ARCHS=arm64 \
    "CONFIG+=$QMAKE_CONFIG")
(cd "$BUILD_DIR" && make release -j"$MAKE_JOBS")

APP="$BUILD_DIR/app/Moonlight.app"
[ -d "$APP" ] || die "Moonlight.app was not produced"

"$MACDEPLOYQT" "$APP" -qmldir="$ROOT/app/gui" -verbose=1 -no-codesign
mkdir -p "$APP/Contents/Frameworks"

# Keep repeated builds backend-pure even when the output directory was used by
# an older dual-decoder build of this fork.
rm -f \
    "$APP/Contents/Frameworks/libpyrowave-metal.0.4.0.dylib" \
    "$APP/Contents/Frameworks/libpyrowave-shared.0.4.0.dylib" \
    "$APP/Contents/Frameworks/libPyrowaveMetalBridge.dylib" \
    "$APP/Contents/Frameworks/libMoltenVK.dylib"
rm -rf "$APP/Contents/Resources/PyrowaveKit_PyrowaveKit.bundle"

cp "$PYROWAVE_DYLIB" "$APP/Contents/Frameworks/"
if [ "$PYROWAVE_BACKEND" = vulkan ]; then
    cp "$MOLTENVK_PREFIX/lib/libMoltenVK.dylib" "$APP/Contents/Frameworks/"
fi

codesign --force --deep --sign - "$APP"
codesign --verify --deep --strict "$APP"

echo "Built PyroWave $PYROWAVE_BACKEND client: $APP"
