#!/bin/bash
# Build the native Linux version: the SDK (once, or with --sdk after its patches changed), then
# the game. Needs clang 20, lld 20, cmake, ninja, pkg-config, python3 and the development packages
# of GTK 3, xcb, libcurl and SDL's audio and input back ends.
#
# Usage: tools/build/linux/build.sh [--sdk] [--config release|relwithdebinfo|debug] [-j <jobs>]
#                                   [-- <cmake configure arguments of the game>]
# The game ends up in out/build/linux-amd64-<config>/nhllegacy.
set -euo pipefail

repo=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
sdk=$repo/third_party/rexglue-sdk
install=$repo/out/sdk/linux-amd64
config=release
jobs=$(( ($(nproc) + 1) * 2 / 3 ))
build_sdk=
while [[ $# -gt 0 ]]; do
    case $1 in
        --sdk) build_sdk=1; shift ;;
        --config) config=${2,,}; shift 2 ;;
        -j) jobs=$2; shift 2 ;;
        --) shift; break ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
done

if [[ -n $build_sdk || ! -f $install/lib/cmake/rexglue/rexglueConfig.cmake ]]; then
    "$repo/tools/build/setup_sdk.sh"
    # One configuration, the released one, whatever the game's is. FidelityFX is Windows only.
    cmake -S "$sdk" -B "$repo/out/build/sdk-linux-amd64" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$install" -DCMAKE_INSTALL_LIBDIR=lib \
        -DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 \
        -DCMAKE_C_FLAGS=-march=x86-64-v3 -DCMAKE_CXX_FLAGS=-march=x86-64-v3 \
        -DREXGLUE_USE_VULKAN=ON -DREXGLUE_ENABLE_FIDELITYFX=OFF \
        -DREXGLUE_ENABLE_TRACY=OFF -DREXGLUE_ENABLE_PERF_COUNTERS=OFF
    nice cmake --build "$repo/out/build/sdk-linux-amd64" -j "$jobs"
    cmake --install "$repo/out/build/sdk-linux-amd64"
fi

cd "$repo"
cmake --preset "linux-amd64-$config" "$@"
nice cmake --build "out/build/linux-amd64-$config" -j "$jobs"
echo "[build] $repo/out/build/linux-amd64-$config/nhllegacy"
