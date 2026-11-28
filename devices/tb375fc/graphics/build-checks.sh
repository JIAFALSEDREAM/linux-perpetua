#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=$(realpath "$1")
bringup=$(realpath "$2")
build="$work/build-checks"
sysroot="$work/sysroot"
cc="$work/toolchain/bin/aarch64-buildroot-linux-musl-gcc"
mkdir -p "$build"
for stage in vert frag; do
    glslangValidator -V --target-env vulkan1.0 --vn "check_$stage" \
        -o "$build/check-$stage.h" "$here/check.$stage"
    glslangValidator -V --target-env vulkan1.0 \
        -o "$build/check-$stage.spv" "$here/check.$stage"
    spirv-val --target-env vulkan1.0 "$build/check-$stage.spv"
done
flags=(-Os -Wall -Wextra -Werror -Wl,--build-id=sha1
       -I"$sysroot/usr/include" -L"$sysroot/lib" -L"$sysroot/usr/lib"
       -Wl,-rpath-link,"$sysroot/lib:$sysroot/usr/lib")
"$cc" "${flags[@]}" -I"$build" "$here/vk-check.c" -lvulkan -s -o "$build/vk-check"
"$cc" "${flags[@]}" -I"$sysroot/usr/include/libdrm" \
    "$bringup/stage4/pen/vblank-check.c" -s -o "$build/vblank-check"
"$cc" "${flags[@]}" "$bringup/stage4/gpu/render-check.c" \
    -L"$work/mesa-root/usr/lib" -Wl,-rpath-link,"$work/mesa-root/usr/lib" \
    -lgbm -lEGL -lGLESv2 -s -o "$build/gles-check"
