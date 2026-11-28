# TB375FC 的持久 BlueZ 补丁包

Alpine 3.23 的 `bluez-5.85-r0` 在双模设备断开 BR/EDR 时会清除 `ServicesResolved`，即使 LE 仍处于服务已发现状态。补丁为两个 bearer 分别维护该状态，并在最后一个已发现服务的 bearer 断开后才清除公开属性。原版和 RAM 候选已在同一 Windows 配对上对照，候选在 60 秒 RTC 待机后通过加密 GATT、BR/EDR 断开及板载音频复测。[实机对照和回退记录](/home/halo/.local/state/perpetua/tb375fc/wireless-resume/device/RESULTS.md)

`build-daemon.sh` 校验 BlueZ 5.85 源码和 Alpine 的七个下游补丁，生成 AArch64 musl 版 `bluetoothd`。复用无线线程的 Alpine sysroot 和图形构建的 Bootlin stable 2025.08-1 工具链。`make-apk.sh` 核对 daemon 的实测摘要以及原版 APK 的摘要和 Alpine 签名，从原版 APK 保留工具和配置，替换 daemon，并声明新增的 `libintl.so.8` 依赖。打包用 Linux 用户命名空间复现原版文件所有者，固定文件和构建时间。包版本 `5.85_p1-r0` 用于本机离线安装，随后对整个启动镜像签名。

从工作树根目录运行，`work` 指向本线程新建的目录。

```sh
state=/home/halo/.local/state/perpetua
wireless=$state/tb375fc/wireless-resume
graphics=$state/tb375fc-persistent-graphics
userspace=/home/halo/gitRepo/denial/tb375fc-bringup/stage4/bt-audio-I4Ppl7/userspace
export APK=$userspace/tools/apk.static

# keys 指向从构建基线提取的 etc/apk/keys。
devices/tb375fc/bluez/build-daemon.sh "$wireless" "$graphics/toolchain" \
    "$wireless/alpine-sysroot" "$work/build"
devices/tb375fc/bluez/make-apk.sh "$userspace/packages/bluez-5.85-r0.apk" \
    "$keys" "$work/build/bluetoothd" "$work/bluez-5.85_p1-r0.apk"
```

预期 daemon SHA-256 为 `9dbcabfffad05b0fb981cfa308f004514bfd5dba5287d935db2facaddf47e3de`。用 `apk-tools` 3.0.9 两次独立打包得到同一 APK SHA-256 `3ba4cf63aa95918fac5a5d12b1340f70a80d4da9881e6782e9c51748aba49ec2`。
