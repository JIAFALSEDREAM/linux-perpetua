#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# make-image.sh WORK BRINGUP BASE_BOOT BASE_SHA256 SIGNING_KEY OUTPUT_DIR
set -euo pipefail
umask 077
here=$(cd "$(dirname "$0")" && pwd)
work=$(realpath "$1")
bringup=$(realpath "$2")
base=$(realpath "$3")
sha=$4
key=$(realpath "$5")
out=$(realpath -m "$6")
test ! -e "$out/boot.img"
mkdir -p "$out"
printf '%s  %s\n' "$sha" "$base" | sha256sum -c -
avbtool verify_image --image "$base" --key "$key"
tmp=$(mktemp -d "$out/.image.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
root=$tmp/root
offset=25165824
(umask 000; "${UNSQUASHFS:-unsquashfs}" -processors 4 -no-progress -offset "$offset" -d "$root" "$base")
test "$(stat -c %a "$root/bin/busybox")" = 755
(umask 022; "$here/stage-root.sh" "$work" "$root")

# A rootless extraction loses the D-Bus helper's group. Carry over ownership
# and setuid from the original SquashFS or camera base image.
"${UNSQUASHFS:-unsquashfs}" -lln -offset "$offset" "$base" > "$tmp/base-files"
awk '$2 != "0/0" {
    if ($2 != "0/101" || $1 != "-rwsr-x---" || $6 != "squashfs-root/usr/libexec/dbus-daemon-launch-helper")
        exit 1
    print "usr/libexec/dbus-daemon-launch-helper m 4750 0 101"
}' "$tmp/base-files" > "$tmp/pseudo"
test -s "$tmp/pseudo"
"${MKSQUASHFS:-mksquashfs}" "$root" "$tmp/root.squashfs" -noappend -no-progress -processors 4 \
    -all-root -comp xz -b 262144 -mkfs-time 1794952800 -all-time 1794952800 \
    -pseudo-override -pf "$tmp/pseudo"
stat -c 'SquashFS size %s bytes' "$tmp/root.squashfs"

unpack_bootimg --boot_img "$base" --out "$tmp/unpacked"
lz4 -qdc "$tmp/unpacked/kernel" > "$tmp/Image"
"$bringup/stage3/usb-firstboot/pack.sh" "$tmp/Image" "$key" "$tmp/signed" "$tmp/root.squashfs"
cmp -n "$offset" "$base" "$tmp/signed/boot.img"
cmp -i "0:$offset" -n "$(stat -c %s "$tmp/root.squashfs")" \
    "$tmp/root.squashfs" "$tmp/signed/boot.img"
mv "$tmp/root.squashfs" "$out/"
mv "$tmp/signed/"{boot.img,header.txt,verification.txt} "$out/"
(cd "$out" && sha256sum boot.img root.squashfs > SHA256SUMS)
