# TB375FC 日用镜像

目标硬件为国行 082、Novatek 天马内屏、LK 普通启动的 TB375FC。本配方构建带 UFS initramfs 的内核、模块、四种 FC DTB、Alpine 3.23.8 根及签名的 64 MiB `boot_a`。原厂 082 提供启动头、板上固件及本机校准数据。蓝牙通过原有状态卷找回配对，Wi-Fi 测试凭据仅存在于测试期间。

后续兼容工作的起点、历史专题恢复命令和推送目标见[续做说明](CONTINUE.md)。

## 构建

在本仓库根运行。选择新目录；`ARCHIVES` 可指向以往保存的原始 Alpine 包，目录布局见 [rootfs 配方](rootfs/README.md)。签名密钥取自本机签名环境。以下路径对应本机已有主机工具和输入。

```bash
set -eu
bringup=/home/halo/gitRepo/denial/tb375fc-bringup
state=$HOME/.local/state/perpetua
host=/home/halo/gitRepo/denial/build-tb375fc-pps/host-tools/usr
qemu=$state/tb375fc-persistent-graphics/host/usr
out=$(mktemp -d /home/halo/gitRepo/denial/build-tb375fc-daily.XXXXXX)
mkdir "$out/logs"
recipe=devices/tb375fc/daily
"$recipe/rootfs/build" "$out"
"$recipe/build-kernel" "$out" "$out/userland/base.tgz" "$bringup"
export APK=$bringup/stage4/bt-audio-I4Ppl7/userspace/tools/apk.static
"$recipe/playback/build.sh" "$out/playback"
export PATH="$host/bin:$qemu/bin:/usr/sbin:$PATH"
export LD_LIBRARY_PATH="$host/lib/x86_64-linux-gnu:$qemu/lib/x86_64-linux-gnu"
key=$state/tb375fc/dev-signing.pem
"$recipe/pack" "$out" "$bringup" "$key"
"$recipe/rootfs/verify" "$out/rootfs" "$out/package/root.squashfs"
"$recipe/verify" "$out" "$bringup" "$key"
cat "$out/package/SHA256SUMS"
```

配方将独立 GStreamer 1.28.9 运行库放在只读根的 `/opt/tb-vdec`。以 root 运行 `tb-vdec-play wayland hevc FILE` 可在 Sway 下播放。直接 KMS 的 HEVC Main 4K30 入口为 `tb-vdec-play kms hevc FILE`，使用时先让桌面释放 KMS。详细支持格式及验证方法见[播放说明](playback/README.md)。

## 产品范围

| 项目 | 日用设置与既有验证范围 |
| --- | --- |
| 内屏、触控、亮度、GPU | 默认启动 Sway/foot、Mali GLES/PanVK、Novatek 触控与手势节点。DSI 提供 30/60/120/144 Hz，首选 120 Hz。已保留笔和 SW_LID 输入。笔压、盖键盘及开盖唤醒需配件。 |
| 关屏、RTC 和热控 | 默认闲置 300 秒关屏，桌面创建共享内存。手势武装时保电，s2idle 释放供电。保留已验证的 CPU 调频、热区与散热设备；RTC 测试沿用软件解绑/重绑 UDC。实体键、双击及拔线长待机沿用各自既有证据。 |
| 无线、板载音频 | LK 提供对应保留区时，启用双频 Wi-Fi、BlueZ bearer 修复和持久配对。四扬声器、双麦克风、统一音量、混音和蓝牙协议端点均保留。模式 8 依原有 handoff 禁用缺少固件区的无线。 |
| 充电 | 保留 5 V/9 V 固定 PD、受监督 PPS、NTC 与限流保护。日用联机测电脑 USB 500 mA 和泵关闭；换充电头、实际热保护和拔线要分别记录。 |
| 视频 | 内屏 DSI 启用后加载媒体模块，再启动 HCI，使 SPM 的消费者自然绑定。VCP 使用 LK 原有保留区。支持固定尺寸 8-bit H.264/HEVC/VP9/AV1；实时 4K30 的范围为 HEVC Main、直接 KMS。活动解码器有文件描述符时保留既有待机限制。 |
| microSD | 已合入四线 MSDC1、时钟、VMCH EINT/VMC、GPIO33 和 exFAT。构建时选 `-microsd` DTB；默认 DTB 关闭控制器。既有原厂 DT 对照、模拟读写及只读回读，实体卡与 UHS 档位待测。 |
| USB 2.0 OTG | 已合入角色图、xHCI、5 V/500 mA 源供电和与 PPS 的互锁。构建时选 `-usb2-otg` DTB，保留 sink 优先。实体 VBUS 与换向仍待配件。 |
| USB 3.x | 已合入 XS-PHY、方向选择器和 PS5170。构建时选 `-usb3-device` DTB，仅启用 SuperSpeed 受电设备配置。USB3 主机组合保留原拓扑与虚拟协议证据。日用 DTB 为高速 USB2 peripheral。 |
| USB 数字音频 | 镜像随附同构建的 ALSA UAC 模块。OTG 主机模式下按需加载 `/etc/tb-uac-module-list` 中尚未装入的模块。实体录放、桌面路由仍待配件。 |
| 模拟耳机、DP | 模拟 jack 的 codec/ADC/FSA4480 主机验证成果与 DP 分段实现保存在归档专题 `tb375fc-typec-super-speed-dp-audio`。日用板级未接出被动模拟音频或外接 DP。 |
| 相机、旋转/照度、指纹 | 双摄 RAW、重开及 RTC 取帧保存在归档专题 `tb375fc-camera`，实景校色延期。SCP/SensorProxy、Goodix/TEE 的已有验证分别保存在 `tb375fc-scp-sensors`、`tb375fc-goodix-fingerprint`，未作为日用硬件服务启用。 |
| 延期 | 无线晚阶段中止诊断、动态分辨率、真实传感器握手、指纹录入、DP 首帧和进一步相机校色。保留已验收启动参数 `clk_ignore_unused pd_ignore_unused`。 |

三个可选 DTB 均独立继承默认 FC 树。选择时在另一个构建目录配置 `CONFIG_BUILTIN_DTB_NAME="mediatek/mt6897-lenovo-tb375fc-<后缀>"`，执行 `olddefconfig` 并重新构建、签名。默认签名镜像内嵌普通 FC 树。原有 VDEC 与 microSD 共用 TOPCKGEN/APMIXEDSYS，整合后保留两组 mux/PLL，USB3 使用同一 UNIVPLL 分频；OTG 与 USB3 保持独立板级配置。
