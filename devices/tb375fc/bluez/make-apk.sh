#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# make-apk.sh STOCK_APK ALPINE_KEYS TESTED_DAEMON OUTPUT_APK
set -euo pipefail
umask 022
apk=${APK:-apk.static}
stock=$1
keys=$2
daemon=$3
out=$(realpath -m "$4")
test ! -e "$out"
printf '%s  %s\n' 35e65ab799775ddef5a38bbc7e5dd4093e0b96a8e14b5f2546331f922615875d "$stock" \
    9dbcabfffad05b0fb981cfa308f004514bfd5dba5287d935db2facaddf47e3de "$daemon" | sha256sum -c -
"$apk" verify --keys-dir "$keys" "$stock"

work=$(mktemp -d "$(dirname "$out")/.bluez.XXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir "$work/files"
tar --ignore-zeros --warning=no-unknown-keyword -xOzf "$stock" .PKGINFO > "$work/pkginfo"
tar --ignore-zeros --warning=no-unknown-keyword --no-same-owner --same-permissions \
    --exclude=.PKGINFO --exclude='.SIGN.*' -xzf "$stock" -C "$work/files"
install -m755 "$daemon" "$work/files/usr/lib/bluetooth/bluetoothd"
find "$work/files" -exec touch -h -d '@1794952800' {} +

python3 - "$apk" "$work" <<'PY'
from pathlib import Path
import subprocess
import sys

apk, directory = sys.argv[1:]
work = Path(directory)
fields = {}
for line in (work / 'pkginfo').read_text().splitlines():
    if line and not line.startswith('#'):
        key, value = line.split(' = ', 1)
        fields.setdefault(key, []).append(value)
assert fields['pkgname'] == ['bluez'] and fields['pkgver'] == ['5.85-r0']
assert fields['arch'] == ['aarch64']

info = {
    'name': 'bluez',
    'version': '5.85_p1-r0',
    'description': 'Alpine BlueZ 5.85 with TB375FC per-bearer ServicesResolved',
    'build-time': '1794952800',
    'depends': ' '.join([*fields['depend'], 'so:libintl.so.8']),
    'provides': ' '.join(fields['provides']),
    'replaces': ' '.join(fields['replaces']),
}
for key in ('arch', 'origin', 'url', 'license'):
    info[key], = fields[key]

# Map the staging owner's IDs to root while apk records the stock ACLs.
command = ['unshare', '--map-root-user', '--', apk, 'mkpkg', '--files',
           str(work / 'files'), '--output', str(work / 'bluez.apk')]
for key, value in info.items():
    command.extend(('-I', f'{key}:{value}'))
subprocess.run(command, check=True)
PY
mv "$work/bluez.apk" "$out"
sha256sum "$out"
