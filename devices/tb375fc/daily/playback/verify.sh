#!/bin/bash
set -euo pipefail
root=$(realpath "$1")/opt/tb-vdec
fixtures=$(realpath "$1")/usr/share/tb-vdec
logs=$(realpath -m "$2")
mkdir "$logs"
state=${PLAYBACK_INPUTS:-$HOME/.local/state/perpetua}
qemu=${QEMU_AARCH64:-$state/tb375fc-persistent-graphics/host/usr/bin/qemu-aarch64}
v=$state/tb375fc-mt6897-vdec
unset LD_PRELOAD LD_LIBRARY_PATH GST_PLUGIN_PATH GST_PLUGIN_PATH_1_0
export GST_REGISTRY="$logs/registry.bin" GST_REGISTRY_FORK=no
export GST_PLUGIN_SYSTEM_PATH_1_0="$root/usr/lib/gstreamer-1.0" TB_EXPECT_CONVERTER=stock
run() { local binary=$1; shift; "$qemu" -L "$root" "$root/usr/bin/$binary" "$@"; }
(cd "$root" && sha256sum -c <<'HASHES'
cbad33442a2c320082532316ef8fa878f0df42d93af0af4ef6a3ea322ef2addb  usr/lib/libgstvideo-1.0.so.0
ae4b8a08bcefc49ace435d5e8759a94a14ed1e5714ddc68380bd1f300ecf88a5  usr/lib/gstreamer-1.0/libgstvideo4linux2.so
57999c748bcecaec65c45eef4e267358c693f4abdd40129c432a92aa3a984962  usr/lib/gstreamer-1.0/libgstvideoconvertscale.so
HASHES
)
for plugin in video4linux2 videoconvertscale kmssink waylandsink; do
    run gst-inspect-1.0 "$plugin" > "$logs/$plugin.inspect"
    grep -Fq "$GST_PLUGIN_SYSTEM_PATH_1_0/libgst" "$logs/$plugin.inspect"
done
cd "$fixtures"
sha256sum --quiet -c SHA256SUMS
while IFS=$'\t' read -r name clip profile count bytes digest; do
    case $name in
        h264-*) chain='qtdemux ! h264parse' ;;
        hevc-*) chain='qtdemux ! h265parse' ;;
        vp9-*) chain='matroskademux ! vp9parse' ;;
        av1-*) chain='matroskademux ! av1parse' ;;
        *) exit 1 ;;
    esac
    run tb-player plain "filesrc location=$clip ! $chain name=decoded ! fakesink name=present sync=false" > "$logs/$name.log"
    grep -Eq "^E [0-9]+ $count $count 0$" "$logs/$name.log"
    test "$(grep -c '^CONVERTER .* /usr/lib/libgstvideo-1.0.so.0$' "$logs/$name.log")" -eq 10
done < cases.tsv
cd "$logs"
head -c 12441600 "$v/fusion-4k30/host/full/clip.nv12" > frame.nv12
echo '849da36972d10d6e27bfcf4ff80bb84746001031cf71f57b6890316328077868  frame.nv12' | sha256sum -c -
run gst-launch-1.0 -q filesrc location=frame.nv12 blocksize=12441600 '!' \
    'video/x-raw,format=NV12,width=3840,height=2160,framerate=30/1,colorimetry=bt709,chroma-site=mpeg2,pixel-aspect-ratio=1/1' '!' \
    videoconvertscale method=nearest-neighbour n-threads=4 '!' \
    'video/x-raw,format=BGRx,width=2944,height=1840,pixel-aspect-ratio=1/1' '!' filesink location=frame.bgrx
echo '31d95c50f1218282e2925e8b02d3607aaa8998cc76326084c4946aa24a45fe32  frame.bgrx' | sha256sum -c -
rm frame.nv12 frame.bgrx
echo 'PASS six 24-AU parser cases, conventional converter linkage, fused 4K first-frame pixels'
