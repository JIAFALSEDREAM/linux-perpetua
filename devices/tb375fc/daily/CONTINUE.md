# 从日用版继续 TB375FC 兼容工作

日用分支为 `tb375fc-daily-20261202`。实测镜像的产品代码截至 `fc3bc4740`，实机结果提交为 `cc7d7eec5`。镜像及回退摘要见[发布记录](RESULT.md)，内核、根文件系统、固件和签名输入见[构建说明](README.md)。

## 提交范围

共同基点为 `dad007970499926a780140b3c868af51c7136a28`。用以下命令可以从任意工作树检查这次交付：

```sh
git log --reverse --oneline dad007970..tb375fc-daily-20261202
git diff --stat dad007970..tb375fc-daily-20261202
```

| 提交或范围（含首尾） | 内容 |
| --- | --- |
| `f571280ca` | 带显示、输入、音频、无线与充电的原始 FC bring-up 快照。此提交较大，含 114 个文件。 |
| `ed4d88aaa` 到 `6cd7fec4d` | PPS 策略、Alpine 图形桌面与 BlueZ 修复，形成 02 源码基线。 |
| `3974a7137` 到 `1ba291882` | 固定格式 VDEC、30/60 Hz、关屏时 Novatek 手势保电与桌面恢复。 |
| `280bb8de3` 到 `14d47b63c` | microSD、USB3 peripheral、USB2 OTG 独立配置及供电互锁。 |
| `64fbbffbd` 到 `fc3bc4740` | 日用 rootfs、播放入口、内核与镜像打包、媒体及蓝牙启动顺序。 |
| `0e39ca6e5`、`cc7d7eec5` | 默认配置、选配范围和最终成品实测。 |

## 开新工作树

在包含日用分支的 `linux-perpetua` 仓库内运行。将示例中的 `camera-next` 换成新专题的名字：

```sh
git worktree add -b tb375fc-camera-next ../tb375fc-camera-next tb375fc-daily-20261202
```

历史专题的分支名已归档。本机归档位于 `~/.local/state/perpetua/tb375fc-archive-20261202/`。其中 `branches.tsv` 记录原名和完整提交，`topics.bundle` 保存专题提交并以 `dad007970` 为前提。换机器且需要这些历史时，另行复制归档。日用分支本身包含已集成的产品代码。

只读对照某个旧专题可将其取到单独的 ref，再按需移植。以下例子取回相机专题：

```sh
archive="$HOME/.local/state/perpetua/tb375fc-archive-20261202"
(cd "$archive" && sha256sum -c SHA256SUMS)
git bundle verify "$archive/topics.bundle"
git fetch "$archive/topics.bundle" refs/heads/tb375fc-camera:refs/archive/tb375fc-camera
git log --oneline tb375fc-daily-20261202..refs/archive/tb375fc-camera
```

| 要继续的项目 | 归档分支名 | 专题末次提交 |
| --- | --- | --- |
| 相机 RAW 与校色 | `tb375fc-camera` | `8f0cc1b49` |
| SCP 传感器 | `tb375fc-scp-sensors` | `4b39fa7e4` |
| Goodix 指纹 | `tb375fc-goodix-fingerprint` | `df3301d00` |
| Type-C、DP、模拟音频 | `tb375fc-typec-super-speed-dp-audio` | `daed627eb` |
| 无线待机 | `tb375fc-wireless-resume-stability` | `f571280ca` |
| 硬件解码 | `tb375fc-mt6897-vdec` | `b7a0d80bd` |

无线专题另有一份旧工作树中的未提交实验改动，归档为 `wireless-worktree.patch`，已验证能在 `f571280ca` 上逐字节还原原文件。各阶段的实机证据、延期范围和原厂参照仍由本机 `tb375fc-bringup/plan.md` 索引。旧构建的配置、镜像及实测记录可从原路径访问；重编时创建新的输出目录。

## 推送日用分支

本机的 `origin` 指向上游 `denialwm/linux-perpetua`，`fork` 指向已发布日用分支的 `JIAFALSEDREAM/linux-perpetua`。从这份仓库的任一工作树更新个人 fork：

```sh
git push -u fork refs/heads/tb375fc-daily-20261202:refs/heads/tb375fc-daily-20261202
```

这条命令只推送命名的日用分支。主仓 `perpetua/v7.3` 的在途改动留在原工作树。截至归档时，本地跟踪的上游 `origin/perpetua/v7.3` 为 `f57492c45`，比共同基点多 149 个提交。将来若要合回该上游，应在新的集成分支上处理差异并重新验证。

## 在平板上运行 Denial

当前验收使用 Alpine 3.23.8 AArch64、Sway 和 foot。MT6897 的内屏 KMS、Mali GLES 和 Wayland 应用已在板上运行；Denial 的 Flutter 桌面首帧、触控及关屏恢复尚待实测。各硬件项目的证据等级见[日用范围](README.md)和[板测记录](RESULT.md)。

优先采用官方 Denial Mobile 通用镜像。它基于 Arch Linux ARM，预装 Denial、移动应用与 Droidloom。官方安装手册列出的 `denial-mobile-2026.11.15.zip`（1.8 GB）包含系统 `userdata.img`、通用安装程序 `init_boot.img`、`flash.sh` 和校验清单。机型内核 `boot.img` 单独提供。手册当前列出五款有 boot 包的设备，TB375FC 尚待适配。[官方移动安装手册](https://manual.denialwm.org/docs/install-on-a-phone/)

1. 在主机下载并核对 ZIP 的外部 SHA-256 和包内 `SHA256SUMS`，检查安装程序的启动参数、固件发现方式、根分区和内核模块要求。
2. 用已验证的 FC 内核、DTB 和匹配模块制作 TB375FC 专用 boot 包。现有日用镜像从 `boot_a` 固定偏移挂载 Alpine SquashFS；官方安装程序从 `denial` 或 `userdata` 寻找系统。需核对原厂 082 的 LK 启动头、ramdisk 传递及实际分区布局，验证内核能把控制权交给安装程序。已有 02 整槽备份只覆盖 boot_a。手册说明写入 `userdata` 会清除 Android 用户数据；首次板测前先确认目标与对应回退范围。
3. 接通已有内屏、Mali、输入、无线和板载音频所需的固件及配置。以 Denial 首帧、手指启动应用、120 Hz、关屏和 RTC 唤醒后同会话恢复为首轮验收。Droidloom 的 Android 应用另行实测。[会话与渲染说明](https://github.com/denialwm/denial/blob/main/docs/SESSION_STARTUP.md)

如只需独立调试桌面会话，Debian 13 ARM64 的官方软件包也可用于测试。[桌面安装说明](https://github.com/denialwm/denial/blob/main/docs/INSTALL.md)

## 向 Denial 项目贡献机型支持

内核贡献目标为 `denialwm/linux-perpetua` 的当前发布分支。以最新基线整理 TB375FC 绑定、驱动、板级 DTS 和机型配置，保留同 SoC 的 TB373FU 回归。PR 说明应列出原厂 082 版本、构建与 `devices/check` 输出、原厂 DT 的 handoff 正反例、充电结果以及每项硬件的可用程度。原厂 DT 按贡献指南随 PR 提供。上游内核 PR 范围为内核；镜像打包、用户态软件与桌面会话分别维护。[上游机型贡献指南](https://github.com/denialwm/linux-perpetua/blob/perpetua/v7.3/.github/CONTRIBUTING.md)
