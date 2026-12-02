#!/bin/bash
# Build against the archived Alpine edge aarch64 development packages.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
state=$(realpath "${PLAYBACK_INPUTS:-$HOME/.local/state/perpetua}")
v=$state/tb375fc-mt6897-vdec
graphics=$state/tb375fc-persistent-graphics
wl=$state/tb375fc-unified-image/vdec-candidate/followup/wayland
apk=${APK:-apk.static}
keys=${APK_KEYS:-$here/keys}
prefix=${CROSS_COMPILE:-$graphics/toolchain/bin/aarch64-buildroot-linux-musl-}
out=$(realpath -m "${1:?usage: build.sh NEW_OUTPUT_DIR}")
mkdir -p "$(dirname "$out")"
mkdir "$out"
sdk=$out/sdk
mkdir -p "$sdk" "$out/tools" "$out/unpack"
(cd "$state" && sha256sum --quiet -c "$here/inputs.sha256")
(cd "$v/fixtures" && sha256sum --quiet -c SHA256SUMS)
while read -r digest rel; do
    archive=$state/$rel
    case "$rel" in
        *.apk)
            "$apk" verify --keys-dir "$keys" "$archive"
            # Only libraries, headers and development tools go into the SDK.
            tar --ignore-zeros --warning=no-unknown-keyword -xf "$archive" -C "$sdk" \
                --wildcards --no-anchored --exclude='.SIGN.*' --exclude='.PKGINFO' \
                --exclude='etc' --exclude='var' --exclude='dev'
            ;;
        *.deb) dpkg-deb -x "$archive" "$out/tools" ;;
        *.tar.xz) tar -xf "$archive" -C "$out/unpack" ;;
    esac
done < "$here/inputs.sha256"
headers=$("${prefix}gcc" -print-sysroot)/usr/include
for dir in linux asm asm-generic; do cp -a "$headers/$dir" "$sdk/usr/include/"; done
export PATH="$out/tools/usr/bin:$sdk/usr/bin:$PATH"
export PYTHONPATH="$out/tools/usr/lib/python3/dist-packages"
cat > "$out/cross.ini" <<INI
[binaries]
c = '${prefix}gcc'
cpp = '${prefix}g++'
ar = '${prefix}gcc-ar'
strip = '${prefix}strip'
pkg-config = '/usr/bin/pkg-config'
[built-in options]
c_args = ['--sysroot=$sdk']
cpp_args = ['--sysroot=$sdk']
c_link_args = ['--sysroot=$sdk']
cpp_link_args = ['--sysroot=$sdk']
[properties]
needs_exe_wrapper = true
sys_root = '$sdk'
pkg_config_libdir = ['$sdk/usr/lib/pkgconfig']
[host_machine]
system = 'linux'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'
INI
common=(--cross-file "$out/cross.ini" --prefix=/usr --libdir=lib --wrap-mode=nodownload
        -Doptimization=2 -Ddebug=false -Db_lto=true -Dauto_features=disabled
        '-Dpackage-origin=https://alpinelinux.org')
base=$out/base/src
good=$out/good/source
mkdir "$out/base" "$out/good"
mv "$out/unpack/gst-plugins-base-1.28.9" "$base"
mv "$out/unpack/gst-plugins-good-1.28.9" "$good"
patch -d "$base" -p1 --fuzz=0 < "$here/centered-chroma-cache.patch"
patch -d "$good" -p1 --fuzz=0 < "$here/gst-v4l2-initial-source-change.patch"
meson setup "$out/base/build" "$base" "${common[@]}" -Ddrm=enabled -Dorc=enabled \
    -Dorc-compiler=disabled -Dvideoconvertscale=enabled '-Dpackage-name=GStreamer base plug-ins (Alpine Linux)'
meson compile -C "$out/base/build" -j "${JOBS:-6}"
DESTDIR="$out/install" meson install -C "$out/base/build" --no-rebuild --tags runtime
meson setup "$out/good/build" "$good" "${common[@]}" -Dv4l2=enabled -Dv4l2-probe=true \
    -Dv4l2-gudev=enabled -Dv4l2-libv4l2=disabled '-Dpackage-name=GStreamer Good Plugins (Alpine Linux)'
meson compile -C "$out/good/build" -j "${JOBS:-6}" gstvideo4linux2
lib=libgstvideo-1.0.so.0.2809.0
install -m755 "$out/install/usr/lib/$lib" "$sdk/usr/lib/$lib"
"${prefix}strip" --strip-unneeded "$sdk/usr/lib/$lib"
install -m755 "$out/good/build/sys/v4l2/libgstvideo4linux2.so" "$sdk/usr/lib/gstreamer-1.0/"
CFLAGS=$(PKG_CONFIG_SYSROOT_DIR="$sdk" PKG_CONFIG_LIBDIR="$sdk/usr/lib/pkgconfig" \
    pkg-config --cflags gstreamer-1.0)
"${prefix}gcc" --sysroot="$sdk" -O2 -Wall -Wextra -Werror $CFLAGS \
    "$v/fusion-4k30/ram-power/play.c" -Wl,--no-as-needed -lgstvideo-1.0 -lgstreamer-1.0 \
    -lgobject-2.0 -lglib-2.0 -o "$sdk/usr/bin/tb-player"
"${prefix}strip" "$sdk/usr/bin/tb-player"
overlay=$out/staging
root=$overlay/opt/tb-vdec
python3 "$here/stage.py" "$sdk" "$root"
mkdir -p "$root"/{dev,proc,sys,out,run,tmp,session}
touch "$root/media"
install -Dm755 "$here/tb-vdec-play" "$overlay/usr/bin/tb-vdec-play"
install -Dm755 "$v/tb-vdec-accept" "$overlay/usr/sbin/tb-vdec-accept"
patch "$overlay/usr/sbin/tb-vdec-accept" "$wl/wayland-accept.patch"
install -m644 "$wl/verify-commits.awk" "$overlay/usr/sbin/"
mkdir -p "$overlay/usr/share/tb-vdec"
(cd "$v/fixtures" && cp SHA256SUMS $(awk '{ print $2 }' SHA256SUMS) "$overlay/usr/share/tb-vdec/")
"$here/verify.sh" "$overlay" "$out/verification"
mv "$overlay" "$out/overlay"
mkdir "$out/acceptance"
install -m755 "$here/test-4k30" "$out/acceptance/"
cp "$v/gstvideo-source-fix/ram-install/"{hevc-main-4k30-seed.mp4,hevc-main-4k30-16min.mp4,guard.sh,power.sh,check-play.awk} "$out/acceptance/"
(cd "$out/acceptance" && sha256sum ./* > SHA256SUMS)
tar --sort=name --owner=0 --group=0 --numeric-owner --mtime=@0 -C "$out" \
    -cf - acceptance | gzip -n > "$out/acceptance.tar.gz"
