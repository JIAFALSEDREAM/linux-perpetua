# TB375FC video playback

The image contains the GStreamer 1.28.9 media runtime in `/opt/tb-vdec`. The launcher selects a hardware decoder by name. Supported fixed-size 8-bit streams are H.264 Constrained Baseline/Main/High and HEVC Main in MP4, plus VP9 Profile 0 and AV1 Main in WebM. The 4K30 realtime result applies to HEVC Main in direct KMS mode. In Sway, playback uses the existing Wayland session.

## Build and stage

From the kernel checkout, on the build host:

```sh
export APK=/home/halo/gitRepo/denial/tb375fc-bringup/stage4/bt-audio-I4Ppl7/userspace/tools/apk.static
out=/home/halo/gitRepo/denial/build-tb375fc-daily-20261202
devices/tb375fc/daily/playback/build.sh "$out/playback"
cp -a "$out/playback/overlay/." "$out/rootfs/"
```

The build takes a **new output directory**. It verifies the input manifest, Alpine package signatures and fixture hashes, then builds the video library, V4L2 plugin and player in a fresh SDK. Sources and cached distro archives are resolved relative to `PLAYBACK_INPUTS` (default `~/.local/state/perpetua`). Cross tools default to the Bootlin 2025.08-1 stable AArch64 musl toolchain under `tb375fc-persistent-graphics/toolchain`. Overrides are `CROSS_COMPILE`, `APK_KEYS` and `QEMU_AARCH64`. The toolchain's published archive hash is `defba831ffa1175236f137069333e21ed46d4d19feb5080a90cf248b6fc2cb08`. Meson 1.7.0 and Ninja 1.12.1 come from pinned Debian archives.

Only copy `overlay/.` into the root. The build stores tablet test assets in `acceptance.tar.gz` outside the overlay. The kernel/rootfs integration supplies the LK VCP reservation, firmware, media modules and their load order, `tb-vdec-load`, BusyBox mount/unshare/chroot, the Sway runtime directory and writable `/run`. For the initial module load, enable the native DSI output.

## Offline checks

`build.sh` runs ARM64 QEMU and publishes the overlay after the checks pass. To repeat them, run `verify.sh OVERLAY NEW_LOG_DIR`. It verifies the rebuilt library and V4L2 plugin against their reference SHA-256 digests, the signed distribution's conversion plugin, all six fixed-format parsers (24 frames each), the player's ten converter symbols, KMS/Wayland plugin loading and one archived 4K NV12 frame through the four-thread fused conversion. The output BGRx frame is 2944×1840 with SHA-256 `31d95c50f1218282e2925e8b02d3607aaa8998cc76326084c4946aa24a45fe32`.

## Tablet acceptance

1. As root with DSI active, run `tb-vdec-load`. Mount debugfs at `/sys/kernel/debug` if needed. Run `tb-vdec-accept /opt/tb-vdec boot`. Expect six PASS records, per-case firmware frame counts of 24, V4L2 capture dequeues and matching I420 hashes. Boot and resume controls save separate results under `/run/tb-vdec`.
2. In Sway, use `tb-vdec-play wayland hevc /usr/share/tb-vdec/hevc-main.mp4`. For the six-case protocol test run the following shell commands within a private mount namespace. This captures compositor commits and EOS for each format.

   ```sh
   unshare -m --propagation private sh -ec '
       session=/run/tb375fc-graphics/session
       mount --bind "$session" /opt/tb-vdec/session
       export XDG_RUNTIME_DIR=/session
       for socket in "$session"/wayland-*; do
           [ -S "$socket" ] || continue
           export WAYLAND_DISPLAY=${socket##*/}
           break
       done
       exec tb-vdec-accept /opt/tb-vdec wayland'
   ```

3. From ACM release the compositor's DRM master and select the verified 120 Hz DSI mode. The KMS entry point is `tb-vdec-play kms hevc FILE.mp4`. It sets mmap capture/output, a three-frame queue, four-thread nearest-neighbour `videoconvertscale`, 2944×1840 BGRx, synchronized KMS and 25 ms maximum lateness. The video file is bind-mounted at a fixed name in a private namespace. The player reports `S` and final EOS `E` records containing elapsed milliseconds, decoded frames, rendered frames and drops.
4. Transfer `acceptance.tar.gz` to device RAM, extract it under `/run`, and run `sh /run/acceptance/test-4k30`. The runner uses the archived 12-second and 16-minute clips and the original temperature, memory, stall, current and charge-reserve checks. It expects ACM configured with the 500 mA limit used in the reference test. Two consecutive 360-frame pilots must pass before the 28,800-frame soak starts. It checks elapsed time, ≥29.4 fps, ≤1% drops and the original 30-second window thresholds. The previous board reference delivered all 28,800 frames with zero drops. Save the printed results directory and verify the active 120 Hz DSI mode and XR24 plane, pitch 11776, during playback. After EOS the runner checks VCP has zero users and both VDE domains are off.
5. Restore the desktop session and run the coordinated 60-second RTC test after the player exits. Run `tb-vdec-accept /opt/tb-vdec resume` after waking and retain all six results. Mid-stream size changes and playback across active suspend are outside the verified format set.
