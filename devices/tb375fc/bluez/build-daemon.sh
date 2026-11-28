#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# build-daemon.sh SOURCE_CACHE TOOLCHAIN_DIR ALPINE_SYSROOT OUTPUT_DIR
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
cache=$(realpath "$1")
toolchain=$(realpath "$2")
sysroot=$(realpath "$3")
out=$(realpath -m "$4")
mkdir -p "$(dirname "$out")"
mkdir "$out"
(cd "$cache" && sha256sum -c "$here/SHA256SUMS.sources")

mkdir "$out/distro-src" "$out/build"
tar -xJf "$cache/bluez-5.85.tar.xz" -C "$out/distro-src"
source=$out/distro-src/bluez-5.85
while read -r digest name; do
    case "$name" in
        *.patch) patch -d "$source" --batch --forward -p1 < "$cache/$name" ;;
    esac
done < "$here/SHA256SUMS.sources"
patch -d "$source" --batch --forward -p1 < "$here/bluez-5.85-services-resolved-per-bearer.patch"

export PATH="$toolchain/bin:$PATH" LC_ALL=C
export PKG_CONFIG=pkg-config PKG_CONFIG_SYSROOT_DIR="$sysroot"
export PKG_CONFIG_LIBDIR="$sysroot/usr/lib/pkgconfig:$sysroot/usr/share/pkgconfig"
export CPPFLAGS="-isystem $sysroot/usr/include"
export LDFLAGS="-L$sysroot/lib -L$sysroot/usr/lib -Wl,-rpath-link,$sysroot/lib:$sysroot/usr/lib"
export CFLAGS="-Os -pipe -fstack-protector-strong -ffile-prefix-map=$out=."

cd "$out/build"
"$source/configure" --build=x86_64-pc-linux-gnu --host=aarch64-buildroot-linux-musl \
    --prefix=/usr --sysconfdir=/etc --localstatedir=/var --libexecdir=/usr/lib \
    --disable-systemd --enable-library --enable-deprecated --enable-hid2hci \
    --enable-mesh --enable-sixaxis --with-dbusconfdir=/usr/share \
    --with-udevdir=/usr/lib/udev --disable-obex --disable-manpages > "$out/configure.log" 2>&1
make src/builtin.h > "$out/build.log" 2>&1
make -j"${JOBS:-4}" src/bluetoothd >> "$out/build.log" 2>&1
aarch64-buildroot-linux-musl-strip --strip-unneeded -o "$out/bluetoothd" src/bluetoothd
sha256sum "$out/bluetoothd"
