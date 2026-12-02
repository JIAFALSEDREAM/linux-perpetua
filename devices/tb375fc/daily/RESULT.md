# TB375FC 日用系统板测记录 · 2026-12-02

成品目录为 `/home/halo/gitRepo/denial/build-tb375fc-daily-20261202`，以下证据路径均相对此目录。产品实现提交为 `fc3bc4740`，构建步骤及各选配的默认值见同目录源码 [README](README.md)。

| 交付物 | SHA-256 |
| --- | --- |
| `package/boot.img`，64 MiB | `5b7a026a717b1cccd296bdb25d1455c1efc13be8b6e7d7cf7935b894ad531006` |
| `package/root.squashfs`，39,895,040 字节 | `fd07575fa362ea4a9f0772f9b64708be4f360a546106388e35dbdd7adfc329ba` |
| `device-kit/runs/ordered/boot-a-before.img`，原 02 的整槽实读 | `62623036c756a395d4faa7ea1ee6721e45447d78bfb7e11f41d4561fefe82d3d` |

日用内核、模块、设备树和用户空间均为新构建。AVB、原厂 082 handoff、QEMU 从签名镜像挂载根、桌面和 VDEC 验证通过。构建清单在 `build-manifest.txt`。同一批产物重打包逐字节一致。跨目录独立重建采用相同版本的 137 包，6,203 条路径相同；7 个 Mesa 库、2 个 APK 元数据文件及 APK 日志有差异。两件签名镜像的前 24 MiB 相同，根目录 inode 均为 root:root 0775，启动后根只读。详见 `verify/reproduce/compare/results`。

## 成品实机

板测启动 ID 为 `a2297db0-4fce-4613-8729-d1d1381dd0d1`。逐项日志保存在 `device-kit/runs/ordered/`。

| 项目 | 本轮证据 |
| --- | --- |
| 显示与桌面 | Sway/foot、真实 GLES/PanVK 像素通过。30/60/120/144 Hz 对应 vblank 实测约 29.83/59.68/119.33/143.82 Hz；60 Hz 和 30 Hz 经 s2idle/RTC 唤醒后可再切档。Novatek 300 秒闲置关屏、供电与 RTC IRQ、同启动同桌面恢复通过。验收脚本兼容未配置的 pm_test 调试节点，仍校验真实唤醒。 |
| 无线 | 2462 与 5745 MHz 各自连接，RTC 前后均完成双向各 1 MiB。BlueZ 使用已有配对完成加密 GATT 读取与经典 L2CAP 回应。首版因 HCI 启动顺序失败，已从整槽备份恢复 02 并验读；修正版等待内屏与媒体消费者就绪后再启动 HCI。 |
| 音频与充电 | 四个扬声器通道分别由双麦拾音，播放与采集全双工通过。电脑线实机 500 mA、直充泵关闭。本轮 PPS 启停、温度阈值及故障退回验证使用实际驱动的主机夹具，见 `verify/thermal-final/results.log`；实物 PPS 充电沿用既有板测。 |
| VDEC | H.264 三个 profile、HEVC Main、VP9 Profile 0、AV1 Main 各 24 帧，硬件解码、Wayland 输出及停流后 60 秒 RTC 恢复重开均通过。活动解码器的待机限制沿用既有行为，板上断点续播仍待验证。 |
| HEVC Main 4K30 | 直接 KMS，内屏 2944×1840、120 Hz。两次短播各 360/360 帧、12.001 秒；长播 960.000 秒，解码和显示各 28,800 帧，零丢帧，31 个窗口中最低 29.985 fps。详见 `media.log` 和 `media-evidence.tgz`。 |
| 外设选配 | microSD、USB2 OTG、USB3 peripheral 均合入独立 opt-in DTB；默认 SD 关闭、USB2 peripheral。UAC 模块随根交付、主机按需加载。成品内核与根在 QEMU 验证 SD/exFAT 8 MiB、xHCI 5 Gb/s 枚举及 FAT 2 MiB 回读、UAC 双声道播放与拔插恢复。原厂接线对照及证据见 `verify/peripherals/REPORT.md`。实卡、USB3 电气换向、OTG 供电和实体 UAC 录放待配件。 |

补充实测结果见 `supplement-results.tgz`。三个 CPU 簇负载频率达到 2.20/3.20/3.35 GHz，热区、散热设备及 PSCI idle 计数检查通过。两路播放和双麦采集跨 15 秒 RTC 后完成，实测 75% 音量相对满量程衰减 12.80/13.05 dB，原始音量已恢复。

盖开关唤醒、笔与触屏的内核输入节点均已注册。KMS 长播切回桌面后首次 Sway 输入清单为空，在一个未接触触点上注入轴事件后，触屏及其余四个 Sway 输入设备恢复枚举，DSI-1 映射通过。笔仅验到内核 ABS 节点，libinput 报该笔缺少分辨率。实际笔压与首个手指事件的端到端效果仍待人工验证。

无人值守期间未操作实体触控、按键、笔、霍尔盖、充电头或线缆。相机实景校色、传感器握手、指纹、外屏 DP、无线晚阶段诊断与动态分辨率延期。

## 软件回退

需要恢复时在成品目录执行 `device-kit/daily restore "$PWD/device-kit/runs/ordered"`。工具按设备身份、LK 模式和 PARTNAME 重新识别 boot_a，并校验全槽回读；仅在已知 bootloader 枚举时使用 `fastboot-restore`。实机首版回退记录在 `logs/restore-first.log`。私有状态卷与配对数据保留在设备上。

## 交付启动与蓝牙重启复核

第一次普通重启后，系统、120 Hz 桌面、触屏和持久配对正常，但此启动多次扫描都未发现 Windows 测试对端，未完成加密重连。保留了失败记录 `logs/postboot.log`。现场重新回写 02 验读，同条件加密 GATT 通过；再次整槽备份 02、重装相同摘要的日用镜像，同一对端加密 GATT 与经典 L2CAP 通过。随后再做普通软件重启，仍用原配对完成加密读取、回复与经典 L2CAP，未重配对。首次失败的原因尚未确定，不能据此保证每次重启均能首次发现对端。

最终保留日用镜像，LK0，启动 ID `4a1bb876-db2c-4448-b92d-5d9818487463`。boot_a 整槽回读与成品一致。最终复核覆盖 Sway/foot、120 Hz 内屏、触屏、VDEC、SPM 同步、HCI 和 BlueALSA、声卡、电脑线限流及泵关闭；交付时无线局域网处于 down，RTC 闹钟已清。证据为 `logs/bond-02-control.log`、`logs/return-backup.log`、`logs/bond-daily-return.log`、`logs/repeat-boot.log` 和 `logs/release-state.log`。
