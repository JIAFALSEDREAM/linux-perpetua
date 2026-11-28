# TB375FC 持久图形环境

候选以固定 PD 9 V 镜像为输入。启动头、压缩内核、内置 DTB 和 initramfs 保持字节一致。Alpine 3.23.8 的只读 SquashFS 仍位于 boot_a 的 24 MiB 偏移，整分区仍为 64 MiB。Panthor、GPUEB 邮箱、Mali CSF 固件和面板双模式沿用基线。

Mesa 26.3.1 使用发布源码和 Alpine aarch64 依赖。Panfrost 提供 GBM/EGL/GLES，PanVK 通过系统 Vulkan loader 自动发现。在 x86_64 主机上用 LLVM 为 Mesa 构建内部着色器工具。AArch64 运行库只包含 Panfrost、PanVK 和 Softpipe，桌面启动指定 GLES2，验收要求 Sway 日志和渲染回读均识别 Mali-G615。Sway 和 foot 使用 Alpine 3.23 软件包。桌面会话由 seatd 和 eudev 管理 DRM 与输入资源，以 graphics 用户在 tty2 启动。USB ACM 仍可进入原有 shell。

Mesa 26.3.1 将 Mali-G615 的 arch11 PanVK 标为实验支持。验收脚本为 Vulkan 测试进程设置上游要求的 `PAN_I_WANT_A_BROKEN_VULKAN_DRIVER=1`。运行其他 Vulkan 应用时也需显式设置该变量。

## 构建

主机需要 Bash、Python 3、GNU tar、curl、Meson 1.5 或更新版本、Ninja、GCC/G++、LLVM 19、Clang 19 开发库、与 LLVM 匹配的 SPIRV-LLVM-Translator 开发库、SPIRV-Tools（含开发库）、glibc 版 libdrm 开发库、zlib 开发库、pkg-config、Bison、Flex、Python Mako 和 PyYAML、glslangValidator、SquashFS 工具、lz4、avbtool 和 unpack_bootimg。Wayland scanner 用 1.24.0，或设置 `QEMU_AARCH64` 指向 qemu-aarch64 以运行已锁定的 aarch64 scanner。若主机开发库解在独立目录，可用 `MESA_NATIVE_FILE` 指向配置该目录的 Meson native file。

以下命令从本工作树根目录执行。工作目录使用本线程专用路径。签名私钥沿用本机已验证的 boot_a 测试密钥。镜像含本机校准数据，应在本机保存。

```sh
graphics=$PWD/devices/tb375fc/graphics
bringup=/home/halo/gitRepo/denial/tb375fc-bringup
work=/home/halo/.local/state/perpetua/tb375fc-persistent-graphics
base=$bringup/stage4/charging/pd9-image/boot.img
base_sha=228583201c052caebfd5254ac28fa55f6057aff01e1fcfb26829e268774320cc
key=/home/halo/.local/state/perpetua/tb375fc/dev-signing.pem
export APK=$bringup/stage4/bt-audio-I4Ppl7/userspace/tools/apk.static

install -d -m700 "$work"
printf '%s  %s\n' "$base_sha" "$base" | sha256sum -c -
avbtool verify_image --image "$base" --key "$key"
unsquashfs -offset 25165824 -d "$work/base-root" "$base"
"$graphics/prepare.sh" "$work" "$work/base-root"
"$graphics/build-mesa.sh" "$work"
"$graphics/build-checks.sh" "$work" "$bringup"
"$graphics/make-image.sh" "$work" "$bringup" "$base" "$base_sha" "$key" "$work/image"
(cd "$work/image" && sha256sum -c SHA256SUMS)
```

`prepare.sh` 校验 Mesa 和工具链的固定摘要，逐个校验软件包摘要及 Alpine 签名。已有完整缓存时可离线执行。Edge 软件包只用于编译头文件和协议 XML。签名和打包通过 bringup 已验证的 pack.sh 完成。待复用到相机候选时，传入相机线程自己的同布局 boot.img 及其已核对摘要。打包会从该输入提取 rootfs 与内核，并检查候选前 24 MiB 仍与该输入一致。两项工作的 rootfs 合计需落在同一个 64 MiB 分区内。

## 一个实机窗口

1. 由协调线程交接平板。保持电脑 USB 数据线连接，用当前已验证的 boot_a 整分区摘要作为写入前保护值。复用已实测的 ACM 写入流程，先备份并回读当前整分区，切换只读 loop 的后端后写入候选，写后回读 SHA-256。确认摘要成功才执行一次普通重启。
2. 等待 USB ACM 和内屏 Sway。观察屏幕是否显示 foot，操作触屏时确认画面正常。通过 ACM 执行以下命令，保持数据线连接。RTC 测试会临时解绑 ACM，同一脚本负责在每次唤醒后恢复。

   ```sh
   setsid tb-graphics-check --suspend </dev/null >/run/graphics-accept.txt 2>&1 &
   ```

3. 待脚本结束后收集 `/run/graphics-accept.txt`、`/run/tb375fc-graphics/sway.log` 和 `/run/modules.log`。逐次核对 Sway 的 Mali-G615 renderer、2944×1840 的 120→144→120 Hz 实测 vblank、两套 API 的 RGBA 像素 `000000ff ff0000ff 00ff00ff ffff00ff`，以及 15 秒和 60 秒待机均保持启动 ID 和原 Sway 会话，RTC 中断增加、挂起成功计数加一、失败计数保持原值。最后一行应为 `GRAPHICS_PASS`。硬件验证失败时保留相同日志，可用交接时已备份的 boot_a 回退。
