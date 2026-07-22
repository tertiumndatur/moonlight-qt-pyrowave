#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
DEPS_DIR=${DEPS_DIR:-"$ROOT/.deps"}
BUILD_DIR=${BUILD_DIR:-"$ROOT/build-pyrowave-linux"}

PYROWAVE_REPOSITORY=${PYROWAVE_REPOSITORY:-https://github.com/Themaister/pyrowave.git}
PYROWAVE_COMMIT=${PYROWAVE_COMMIT:-509e4f887b585a3f97471fcc804e9de649f2c16f}
PYROWAVE_SOURCE=${PYROWAVE_SOURCE:-"$DEPS_DIR/pyrowave"}
PYROWAVE_BUILD=${PYROWAVE_BUILD:-"$PYROWAVE_SOURCE/build-linux"}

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

if [ "$(uname -s)" != Linux ]; then
    die "this build script targets Linux; use build-pyrowave-client-macos.sh on macOS"
fi

for command in git cmake make; do
    command -v "$command" >/dev/null 2>&1 || die "missing required command: $command"
done

if [ -n "${QMAKE:-}" ]; then
    :
elif command -v qmake6 >/dev/null 2>&1; then
    QMAKE=qmake6
elif command -v qmake >/dev/null 2>&1; then
    QMAKE=qmake
else
    die "Qt qmake was not found (install qmake6 or set QMAKE=/path/to/qmake)"
fi

if [ -z "${MAKE_JOBS:-}" ]; then
    if command -v nproc >/dev/null 2>&1; then
        MAKE_JOBS=$(nproc)
    else
        MAKE_JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
    fi
fi

git -C "$ROOT" submodule update --init --recursive
apply_patch_once \
    "$ROOT/moonlight-common-c/moonlight-common-c" \
    "$ROOT/patches/moonlight-common-pyrowave.patch"

mkdir -p "$DEPS_DIR"
clone_or_update "$PYROWAVE_REPOSITORY" "$PYROWAVE_SOURCE" "$PYROWAVE_COMMIT"
(cd "$PYROWAVE_SOURCE" && ./checkout_granite.sh)

# This is intentionally the unpatched upstream Vulkan implementation. Granite
# loads libvulkan.so.1 on Linux; MoltenVK and the macOS compatibility patches
# are neither built nor packaged here.
cmake -S "$PYROWAVE_SOURCE" -B "$PYROWAVE_BUILD" \
    -DCMAKE_BUILD_TYPE=Release \
    -DPYROWAVE_DEVEL=OFF
cmake --build "$PYROWAVE_BUILD" --target pyrowave-shared --parallel "$MAKE_JOBS"

mkdir -p "$BUILD_DIR"
(cd "$BUILD_DIR" && "$QMAKE" "$ROOT/moonlight-qt.pro" "CONFIG+=pyrowave")
(cd "$BUILD_DIR" && make -j"$MAKE_JOBS" release)

APP_DIR="$BUILD_DIR/app"
APP="$APP_DIR/moonlight"
PYROWAVE_LIBRARY="$PYROWAVE_BUILD/libpyrowave-shared.so.0.4.0"
[ -x "$APP" ] || die "Moonlight was not produced at $APP"
[ -f "$PYROWAVE_LIBRARY" ] || die "PyroWave was not produced at $PYROWAVE_LIBRARY"

cp -L "$PYROWAVE_LIBRARY" "$APP_DIR/libpyrowave-shared.so.0.4.0"
ln -sfn libpyrowave-shared.so.0.4.0 "$APP_DIR/libpyrowave-shared.so.0"
ln -sfn libpyrowave-shared.so.0 "$APP_DIR/libpyrowave-shared.so"

echo "Built: $APP"
echo "Bundled native Vulkan decoder: $APP_DIR/libpyrowave-shared.so.0.4.0"
echo "Run: $APP"
