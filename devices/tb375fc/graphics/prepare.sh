#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# prepare.sh WORK EXTRACTED_BASE_ROOT
set -euo pipefail
umask 077
here=$(cd "$(dirname "$0")" && pwd)
work=$(realpath -m "$1")
base=$(realpath "$2")
keys="$base/etc/apk/keys"
apk=${APK:-apk.static}
cache="$work/cache"
sdk=aarch64--musl--stable-2025.08-1
mkdir -p "$cache/apks" "$work/toolchain" "$work/sysroot"

fetch() {
    local output=$1 url=$2
    if [[ ! -f $output ]]; then
        curl -fsSL --retry 4 --connect-timeout 15 --continue-at - "$url" -o "$output.partial"
        mv "$output.partial" "$output"
    fi
}

fetch "$cache/mesa-26.3.1.tar.xz" "https://archive.mesa3d.org/mesa-26.3.1.tar.xz"
printf '%s  %s\n' 9d56fe98a0b3199f671363c1e3c195eaf5a7465cff6b4fddf6663ca2272537f950b666c466468f5e94318d660f6ef503c4e523feda42c0d1ef89b31392a26272 \
    "$cache/mesa-26.3.1.tar.xz" | sha512sum -c -
if [[ ! -e $work/mesa-26.3.1/meson.build ]]; then
    tar -xJf "$cache/mesa-26.3.1.tar.xz" --no-same-owner -C "$work"
fi
fetch "$cache/$sdk.tar.xz" "https://toolchains.bootlin.com/downloads/releases/toolchains/aarch64/tarballs/$sdk.tar.xz"
printf '%s  %s\n' defba831ffa1175236f137069333e21ed46d4d19feb5080a90cf248b6fc2cb08 \
    "$cache/$sdk.tar.xz" | sha256sum -c -
if [[ ! -x $work/toolchain/bin/aarch64-buildroot-linux-musl-gcc ]]; then
    tar -xJf "$cache/$sdk.tar.xz" --no-same-owner -C "$work/toolchain" --strip-components=1
fi

while read -r kind repo name version sha; do
    pkg=$name-$version.apk
    path="$cache/apks/$pkg"
    fetch "$path" "https://dl-cdn.alpinelinux.org/alpine/$repo/aarch64/$pkg"
    printf '%s  %s\n' "$sha" "$path" | sha256sum --quiet -c -
    "$apk" verify --keys-dir "$keys" "$path"
    tar -xzf "$path" --ignore-zeros --warning=no-unknown-keyword --no-same-owner \
        --exclude='.SIGN.*' --exclude='.PKGINFO' --exclude='.*install' \
        --exclude='.*upgrade' --exclude='.*deinstall' --exclude='.trigger' -C "$work/sysroot"
done < "$here/alpine-packages.tsv"

# These dependencies are already present in the Alpine base image.
mkdir -p "$work/sysroot/lib"
cp -a "$base/lib/"*musl* "$work/sysroot/lib/"
ln -sfn libc.musl-aarch64.so.1 "$work/sysroot/lib/libc.so"
cp -a "$base/usr/lib/"lib{expat,ffi,udev}.so.* "$work/sysroot/usr/lib/"
