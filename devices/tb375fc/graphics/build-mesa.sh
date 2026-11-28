#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Build host shader compilers, then cross-build Mesa against Alpine aarch64.
set -euo pipefail
work=$(realpath "$1")
src="$work/mesa-26.3.1"
tools="$work/mesa-tools"
sysroot="$work/sysroot"
cc="$work/toolchain/bin/aarch64-buildroot-linux-musl-gcc"
test -x "$cc"
test -f "$src/meson.build"
test -f "$sysroot/usr/lib/pkgconfig/libdrm.pc"

export SOURCE_DATE_EPOCH=1794952800
export LC_ALL=C
common=(
    --wrap-mode=nodownload -Doptimization=2 -Ddebug=false -Db_ndebug=true
    -Dglx=disabled -Dvideo-codecs= -Dvalgrind=disabled -Dlibunwind=disabled
)
native=()
if [[ -n ${MESA_NATIVE_FILE:-} ]]; then
    native=(--native-file "$MESA_NATIVE_FILE")
fi

meson setup "$work/build-native" "$src" "${common[@]}" "${native[@]}" --prefix="$tools" \
    -Dplatforms= -Dgallium-drivers= -Dvulkan-drivers= -Dopengl=false \
    -Degl=disabled -Dgbm=disabled -Dllvm=enabled -Dshared-llvm=enabled \
    -Dexpat=disabled -Dxmlconfig=disabled \
    -Dmesa-clc=enabled -Dinstall-mesa-clc=true -Dtools=panfrost \
    -Dinstall-precomp-compiler=true
ninja -C "$work/build-native"
meson install -C "$work/build-native"
export PATH="$tools/bin:$PATH"

# A native wayland-scanner matching Alpine's target version can also be used.
if [[ -n ${QEMU_AARCH64:-} ]]; then
    mkdir -p "$work/host-tools"
    printf '#!/bin/bash\nexec %q -L %q -E %q %q "$@"\n' \
        "$QEMU_AARCH64" "$sysroot" "LD_LIBRARY_PATH=$sysroot/usr/lib" \
        "$sysroot/usr/bin/wayland-scanner" > "$work/host-tools/wayland-scanner"
    chmod 755 "$work/host-tools/wayland-scanner"
    export PATH="$work/host-tools:$PATH"
fi

# The Bootlin compiler supplies musl headers and libstdc++ headers. Alpine
# libraries and pkg-config files come from the target's signed packages.
cat > "$work/aarch64.ini" <<MESON
[binaries]
c = '$cc'
cpp = '${cc%-gcc}-g++'
ar = '${cc%-gcc}-ar'
strip = '${cc%-gcc}-strip'
pkg-config = 'pkg-config'

[host_machine]
system = 'linux'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'

[properties]
needs_exe_wrapper = true
pkg_config_libdir = ['$sysroot/usr/lib/pkgconfig', '$sysroot/usr/share/pkgconfig']
sys_root = '$sysroot'

[built-in options]
c_link_args = ['-L$sysroot/lib', '-Wl,-rpath-link,$sysroot/lib:$sysroot/usr/lib']
cpp_link_args = ['-L$sysroot/lib', '-Wl,-rpath-link,$sysroot/lib:$sysroot/usr/lib']
MESON

meson setup "$work/build-aarch64" "$src" "${common[@]}" \
    --cross-file "$work/aarch64.ini" --prefix=/usr --libdir=lib \
    -Dplatforms=wayland \
    -Dgallium-drivers=panfrost,softpipe -Dvulkan-drivers=panfrost \
    -Dvulkan-layers= -Dglvnd=disabled -Dopengl=true \
    -Degl=enabled -Dgbm=enabled -Dgles2=enabled -Dllvm=disabled \
    -Dspirv-tools=disabled -Dmesa-clc=system -Dprecomp-compiler=system
ninja -C "$work/build-aarch64"
mesa="$work/mesa-root"
DESTDIR="$mesa" meson install -C "$work/build-aarch64" --strip
rm -rf "$mesa/usr/include" "$mesa/usr/lib/pkgconfig"
install -Dm644 "$src/docs/license.rst" "$mesa/usr/share/licenses/tb375fc-mesa/LICENSE"
