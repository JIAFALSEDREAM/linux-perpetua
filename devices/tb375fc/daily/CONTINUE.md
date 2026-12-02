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

发布这一版可直接从任一工作树执行：

```sh
git push -u origin refs/heads/tb375fc-daily-20261202:refs/heads/tb375fc-daily-20261202
```

这条命令只推送命名的日用分支。主仓 `perpetua/v7.3` 的在途改动留在原工作树。截至归档时，本地跟踪的上游 `origin/perpetua/v7.3` 为 `f57492c45`，比共同基点多 149 个提交。将来若要合回该上游，应在新的集成分支上处理差异并重新验证。
