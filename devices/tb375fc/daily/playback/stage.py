"""Copy the selected executables and their ELF dependencies from the fresh SDK."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

sdk, root = map(Path, sys.argv[1:])
queue = [Path(p) for p in (
    'lib/ld-musl-aarch64.so.1', 'usr/bin/tb-player', 'usr/bin/gst-inspect-1.0',
    'usr/bin/gst-launch-1.0', 'usr/bin/v4l2-ctl', 'usr/bin/strace',
    'usr/libexec/gstreamer-1.0/gst-plugin-scanner',
)]
for name in ('coreelements', 'isomp4', 'matroska', 'video4linux2', 'videoparsersbad',
             'kms', 'videoconvertscale', 'waylandsink', 'videotestsrc'):
    queue.append(Path(f'usr/lib/gstreamer-1.0/libgst{name}.so'))

while queue:
    path = queue.pop()
    source = sdk / path
    dest = root / path
    if os.path.lexists(dest):
        continue
    dest.parent.mkdir(parents=True, exist_ok=True)
    if source.is_symlink():
        link = source.readlink()
        target = link.relative_to('/') if link.is_absolute() else path.parent / link
        target = Path(os.path.normpath(target))
        dest.symlink_to(os.path.relpath(target, path.parent))
        queue.append(target)
        continue
    shutil.copy2(source, dest)
    headers = subprocess.check_output(['readelf', '-d', source], text=True)
    for name in re.findall(r'\(NEEDED\).*\[(.+?)\]', headers):
        lib = next((p / name for p in map(Path, ('usr/lib', 'lib'))
                    if os.path.lexists(sdk / p / name)), None)
        if lib is None:
            raise RuntimeError(f'{path}: missing {name}')
        queue.append(lib)
