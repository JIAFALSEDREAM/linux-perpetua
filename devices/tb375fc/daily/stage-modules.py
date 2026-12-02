#!/usr/bin/env python3
"""Install the built module closure in board startup and optional load order."""
import subprocess
import sys
from pathlib import Path

build, root = map(Path, sys.argv[1:])
modules = {}
for entry in (build / "modules.order").read_text().splitlines():
    path = (build / entry).with_suffix(".ko")
    modules.setdefault(path.stem.replace("-", "_"), []).append(path)

dest = root / "lib/tb-modules"
dest.mkdir(parents=True, exist_ok=True)

def stage(names, skip):
    paths = []
    seen = set(skip)

    def add(name):
        name = name.replace("-", "_")
        if name in seen:
            return
        source, = modules[name]
        deps = subprocess.check_output(["modinfo", "-F", "depends", source], text=True)
        for dependency in filter(None, deps.strip().split(",")):
            add(dependency)
        target = dest / source.name
        subprocess.run(["llvm-strip-19", "--strip-debug", source, "-o", target], check=True)
        target.chmod(0o644)
        paths.append("/lib/tb-modules/" + source.name)
        seen.add(name)

    for name in names.split():
        add(name)
    return paths, seen

startup, loaded = stage("""
mt6359-auxadc thermal-generic-adc nu2115_charger mtk-pmic-keys mt6779-keypad mm8013
leds-sgm37604a led_bl tps65132-regulator phy-mtk-mipi-dsi-drv panel-novatek-nt36532
mediatek-dpu nt36536_ts mt6363-regulator mt7921e snd-soc-mt6368 snd-soc-aw88395
snd-soc-mt6897-afe mt6897-mt6368 uhid uinput rfcomm bnep btmtkbeif mediatek-cpufreq-hw
lvts_thermal panthor tcpci_mt6375 mt6375-charger
""", ())
startup.remove("/lib/tb-modules/btmtkbeif.ko")
(root / "etc/tb-modules").write_text("".join(f"insmod {p}\n" for p in startup))
for group, names in {
    "vdec": "mtk-smi mtk_iommu mtk-dvfsrc mt6897-vcp mt6897-vdec",
    "uac": "snd-usb-audio",
}.items():
    paths, _ = stage(names, loaded)
    (root / f"etc/tb-{group}-module-list").write_text("".join(p + "\n" for p in paths))
    print(f"{group}: {len(paths)} optional modules")
print(f"startup: {len(startup)} modules")
