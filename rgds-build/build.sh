#!/bin/sh
# Build the aarch64 pokedaisy for the RG DS (Plus) in a Debian 12 container.
# Needs .rgds-sysroot/{include/SDL2,lib/libSDL2-2.0.so.0}: the SDL2 headers of the device's version and the
# device's own library (ssh HANDHELD 'cat /usr/lib/libSDL2-2.0.so.0' > .rgds-sysroot/lib/libSDL2-2.0.so.0).
# Output: build-rgds/rgds/pokedaisy (upstream 1.7 session) and build-rgds/rgds/pokedaisy-legacy (the old port's host)
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
engine=${ENGINE:-docker}
[ -f "$here/.rgds-sysroot/lib/libSDL2-2.0.so.0" ] || { echo "missing .rgds-sysroot (see the header)" >&2; exit 1; }
cp "$here/rgds-build/SDL2Config.cmake" "$here/.rgds-sysroot/SDL2Config.cmake"
$engine build -q -t pokedaisy-rgds-build "$here/rgds-build" >/dev/null
$engine run --rm -v "$here:/work/pokedaisy" -w /work/pokedaisy pokedaisy-rgds-build sh -c '
  set -e
  git config --global --add safe.directory "*"
  cmake -S . -B build-rgds/rgds -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE=/work/pokedaisy/rgds-build/toolchain.cmake \
    -DSDL2_DIR=/work/pokedaisy/.rgds-sysroot \
    -DCMAKE_EXE_LINKER_FLAGS=-Wl,--allow-shlib-undefined >/dev/null
  cmake --build build-rgds/rgds -j"$(nproc)" --target pokedaisy pokedaisy-legacy
  file build-rgds/rgds/pokedaisy build-rgds/rgds/pokedaisy-legacy
  chown -R '"$(id -u):$(id -g)"' build-rgds .rgds-sysroot upstream
'
