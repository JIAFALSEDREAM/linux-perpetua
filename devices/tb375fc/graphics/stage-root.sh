#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Install graphics into an extracted TB375FC Alpine 3.23 root.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=$(realpath "$1")
root=$(realpath "$2")
apk=${APK:-apk.static}
mesa="$work/mesa-root"
test "$root" != /
test "$(cat "$root/etc/apk/arch")" = aarch64
grep -Eq '^3\.23\.[0-9]+$' "$root/etc/alpine-release"
test -x "$root/sbin/tb-init"
test -r "$mesa/usr/lib/libEGL.so.1"
test -f "$root/lib/firmware/arm/mali/arch11.8/mali_csffw.bin.zst"
test -r "$root/lib/tb-modules/panthor.ko"

"$apk" mkpkg --files "$mesa" --output "$work/tb375fc-mesa-26.3.1-r0.apk" \
    -I name:tb375fc-mesa -I version:26.3.1-r0 -I arch:aarch64 \
    -I 'description:Mesa GLES and Vulkan for Mali-G615' \
    -I 'provides:so:libEGL.so.1 so:libGLESv1_CM.so.1 so:libGLESv2.so.2 so:libgbm.so.1' \
    -I 'depends:eudev-libs libdrm libexpat libgcc libstdc++ wayland-libs-client zlib'

packages=()
while read -r kind repo name version sha; do
    [[ $kind = runtime ]] || continue
    pkg="$work/cache/apks/$name-$version.apk"
    printf '%s  %s\n' "$sha" "$pkg" | sha256sum --quiet -c -
    packages+=("$pkg")
done < "$here/alpine-packages.tsv"
"$apk" verify --keys-dir "$root/etc/apk/keys" "${packages[@]}"
"$apk" --root "$root" --arch aarch64 --no-network --no-cache --no-scripts --no-logfile \
    --usermode --repositories-file /dev/null --allow-untrusted \
    add "$work/tb375fc-mesa-26.3.1-r0.apk" "${packages[@]}"

install -Dm644 "$here/sway.conf" "$root/etc/tb375fc/sway.conf"
install -Dm755 "$here/desktop" "$root/usr/libexec/tb375fc/desktop"
install -Dm755 "$here/graphics-check" "$root/usr/sbin/tb-graphics-check"
install -m755 "$work/build-checks/"{gles-check,vk-check,vblank-check} "$root/usr/libexec/tb375fc/"
install -d "$root/etc/udev/rules.d"
printf '%s\n' 'SUBSYSTEM=="drm", KERNEL=="renderD*", GROUP="video", MODE="0660"' \
    > "$root/etc/udev/rules.d/99-tb375fc-render.rules"

python3 - "$root" <<'PY'
from pathlib import Path
import sys

root = Path(sys.argv[1])
uid = 1000
for name in ('passwd', 'group'):
    path = root / 'etc' / name
    if any(row.split(':')[0] == 'graphics' or row.split(':')[2] == str(uid)
           for row in path.read_text().splitlines()):
        raise SystemExit(f'{path}: graphics account or ID {uid} already exists')

etc = root / 'etc'
with (etc / 'passwd').open('a') as passwd:
    passwd.write('graphics:x:1000:1000:Graphics:/run/tb375fc-graphics/session:/bin/sh\n')
with (etc / 'shadow').open('a') as shadow:
    shadow.write('graphics:!:0:0:99999:7:::\n')
group = etc / 'group'
groups = [row.split(':') for row in group.read_text().splitlines()]
video = next(row for row in groups if row[0] == 'video')
video[3] = ','.join(filter(None, [video[3], 'graphics']))
group.write_text(''.join(':'.join(row) + '\n' for row in groups) + 'graphics:x:1000:\n')
init = root / 'sbin/tb-init'
script = init.read_text()
load = '        sh /etc/tb-modules > /run/modules.log 2>&1\n'
if script.count(load) != 1:
    raise SystemExit(f'{init}: expected the TB375FC module-loading block')
desktop = '        /usr/libexec/tb375fc/desktop > /run/graphics.log 2>&1 &\n'
init.write_text(script.replace(load, load + desktop))
PY
