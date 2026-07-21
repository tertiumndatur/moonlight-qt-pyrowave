#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
DEPS_DIR="$ROOT/.deps"
BUILD_DIR=${BUILD_DIR:-"$ROOT/build-pyrowave-dual"}

PYROWAVE_REPOSITORY=${PYROWAVE_REPOSITORY:-https://github.com/Themaister/pyrowave.git}
PYROWAVE_COMMIT=${PYROWAVE_COMMIT:-509e4f887b585a3f97471fcc804e9de649f2c16f}
PYROWAVE_SOURCE="$DEPS_DIR/pyrowave"
PYROWAVE_BUILD="$PYROWAVE_SOURCE/build-macos"

PYROWAVEKIT_REPOSITORY=${PYROWAVEKIT_REPOSITORY:-https://github.com/tertiumndatur/PyrowaveKit-moon.git}
PYROWAVEKIT_COMMIT=${PYROWAVEKIT_COMMIT:-548c7f06842372aac7aa49466bce386819eb647a}
PYROWAVEKIT_SOURCE="$DEPS_DIR/PyrowaveKit"

QT_PREFIX=${QT_PREFIX:-/opt/homebrew/opt/qt}
MOLTENVK_PREFIX=${MOLTENVK_PREFIX:-/opt/homebrew/opt/molten-vk}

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

    if [ ! -d "$destination/.git" ]; then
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

for command in git cmake make python3 swift codesign; do
    command -v "$command" >/dev/null 2>&1 || die "missing required command: $command"
done

QMAKE="$QT_PREFIX/bin/qmake6"
MACDEPLOYQT="$QT_PREFIX/bin/macdeployqt"
[ -x "$QMAKE" ] && [ -x "$MACDEPLOYQT" ] || die "Qt 6 was not found at $QT_PREFIX"
[ -f "$MOLTENVK_PREFIX/lib/libMoltenVK.dylib" ] || die "MoltenVK was not found at $MOLTENVK_PREFIX"

git -C "$ROOT" submodule update --init --recursive
apply_patch_once \
    "$ROOT/moonlight-common-c/moonlight-common-c" \
    "$ROOT/patches/moonlight-common-pyrowave.patch"

mkdir -p "$DEPS_DIR"
clone_or_update "$PYROWAVE_REPOSITORY" "$PYROWAVE_SOURCE" "$PYROWAVE_COMMIT"
(cd "$PYROWAVE_SOURCE" && ./checkout_granite.sh)
apply_patch_once "$PYROWAVE_SOURCE" "$ROOT/patches/pyrowave-macos.patch"
apply_patch_once "$PYROWAVE_SOURCE/Granite" "$ROOT/patches/granite-macos-timer.patch"

cmake -S "$PYROWAVE_SOURCE" -B "$PYROWAVE_BUILD" \
    -DCMAKE_BUILD_TYPE=Release \
    -DPYROWAVE_DEVEL=OFF
cmake --build "$PYROWAVE_BUILD" --target pyrowave-shared --parallel

clone_or_update "$PYROWAVEKIT_REPOSITORY" "$PYROWAVEKIT_SOURCE" "$PYROWAVEKIT_COMMIT"
swift build --package-path "$ROOT/metal-bridge" -c release --arch arm64

if [ ! -d "$ROOT/libs/mac" ]; then
    (cd "$ROOT" && python3 setup-deps.py)
fi

mkdir -p "$BUILD_DIR"
(cd "$BUILD_DIR" && "$QMAKE" "$ROOT/moonlight-qt.pro" \
    QMAKE_APPLE_DEVICE_ARCHS=arm64 \
    "CONFIG+=pyrowave" \
    "CONFIG+=pyrowave_metal")
(cd "$BUILD_DIR" && make release)

APP="$BUILD_DIR/app/Moonlight.app"
BRIDGE_BUILD="$ROOT/metal-bridge/.build/arm64-apple-macosx/release"
[ -d "$APP" ] || die "Moonlight.app was not produced"
[ -f "$BRIDGE_BUILD/libPyrowaveMetalBridge.dylib" ] || die "Metal bridge was not produced"
[ -d "$BRIDGE_BUILD/PyrowaveKit_PyrowaveKit.bundle" ] || die "PyrowaveKit resource bundle was not produced"

"$MACDEPLOYQT" "$APP" -qmldir="$ROOT/app/gui" -verbose=1 -no-codesign
mkdir -p "$APP/Contents/Frameworks" "$APP/Contents/Resources"
cp "$PYROWAVE_BUILD/libpyrowave-shared.0.4.0.dylib" "$APP/Contents/Frameworks/"
cp "$MOLTENVK_PREFIX/lib/libMoltenVK.dylib" "$APP/Contents/Frameworks/"
cp "$BRIDGE_BUILD/libPyrowaveMetalBridge.dylib" "$APP/Contents/Frameworks/"
rm -rf "$APP/Contents/Resources/PyrowaveKit_PyrowaveKit.bundle"
cp -R "$BRIDGE_BUILD/PyrowaveKit_PyrowaveKit.bundle" "$APP/Contents/Resources/"

codesign --force --deep --sign - "$APP"
codesign --verify --deep --strict "$APP"

echo "Built: $APP"
