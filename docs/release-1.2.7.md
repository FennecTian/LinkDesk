# LinkDesk 1.2.7 发布与验收

2026 年 12 月 16 日发布。[GitHub Release](https://github.com/FennecTian/LinkDesk/releases/tag/v1.2.7) 提供 Windows、Linux 和 Android 安装包。传输协议与数据库结构沿用 1.2.6，升级保留原有配对、通道和消息记录。[安装包](../README.md#安装) · [使用原消息重试](user-guide.md#传到-100-后提示无法提交收件文件)

## 进度已满，收件仍然失败

看到“无法提交收件文件，请检查目录权限和可用空间”时，请优先升级**接收端**。保留发送端的原文件和消息，重新打开接收端 LinkDesk，再在发送端的“收件详情”里点“重试”。1.2.6 拒收后会清理暂存件，所以失败的附件需要从头传输。已完成的附件不重复传输。

这条旧提示出现在收件端已校验长度、内容类型和 SHA-256，准备把暂存文件移到收件目录时。旧版未区分具体的文件系统错误。下列两种情况都可以触发同一提示，仅凭发送端截图无法区分。

| 情况 | 1.2.7 的处理 |
| --- | --- |
| 共享目录不接受禁止覆盖的改名操作 | 优先尝试原子改名。遇到不支持的文件系统、跨挂载点或改名权限限制时，在收件目录独占创建新文件，后台复制并同步到磁盘，重新核对 SHA-256 后才发出最终回执。 |
| 中文、表情或重名序号使最终文件名超过 255 字节 | 按 UTF-8 字节数缩短文件名主体，保留完整字符，为常见扩展名和 `(1)`、`(2)` 等序号留出空间。实际保存名改变时，会话标为“已重命名”。 |

**空间与恢复。** 兼容复制期间，暂存件与新建文件会同时占用空间。接收 71.7 MiB 的附件时建议在开始前留出超过 143.4 MiB 的可用空间。文件管理器可能提早显示目标文件，请等 LinkDesk 确认收件后再使用。若中途退出，重新打开后程序会核对暂存件、目标文件标识和已有内容，遇到被替换或改动的文件会保留它并另选名称。

**换目录后重试。** 在“设置 → 本机设置”选择另一个可写文件夹，或在 Android 上切回内置目录。重试失败或取消的附件时，接收端使用当前目录重新接单。已收文件和正在断点续传的文件仍使用原路径。收件端会话现在会显示保存失败的原因，手动拒收单独显示为“已拒绝”。

## 发行文件

| 文件 | 字节数 | SHA-256 |
| --- | ---: | --- |
| [Windows x64 离线安装包](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.7/LinkDesk-1.2.7-windows-x64-setup.exe) | 26,319,463 | `c04b2d956933d662fc1f6bd69253036cf5088dd70e9f8475cfe2804084d8077b` |
| [Windows x64 便携版 ZIP](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.7/LinkDesk-1.2.7-windows-x64-portable.zip) | 36,648,627 | `6d59d87c5fd33c82bb5775d765384b0e6ced678f63fd1926742b2ea89c8877bc` |
| [Linux x86-64 AppImage](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.7/LinkDesk-1.2.7-linux-x86_64.AppImage) | 50,747,896 | `051ee3f58c13885a72d2f04f4a8279a95333fbf2f931cb4a76a904d54ab9ff11` |
| [Arch Linux x86-64 原生包](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.7/linkdesk-1.2.7-1-x86_64.pkg.tar.zst) | 801,034 | `3de621c84a51f1a4f3db1d3551e8428557815c533ea5772a29b76990181e0a21` |
| [Android ARM64 APK](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.7/LinkDesk-1.2.7-android-arm64-v8a.apk) | 75,254,050 | `618c5cc0509543e38821324d7939c61ffb8de178151675bcf2f9213ca1b0f3d3` |
| [Android x86_64 APK](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.7/LinkDesk-1.2.7-android-x86_64.apk) | 77,100,821 | `60b1c6763b513ed79d35643621bb28a0f9b439eaf5eaf7d16a64956ed9c98f48` |

便携版请完整解压后运行 `LinkDesk.exe`。主程序 SHA-256 为 `e3d545eeb7701d682e6ebe7827ed921b53ac4c24813114036553e4fa01c8f3d2`。

[全部发行附件的 SHA-256 清单](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.7/SHA256SUMS) · [Android 第三方许可文件](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.7/LinkDesk-1.2.7-android-licenses.zip)

## 验收记录

附件使用合成数据。75,182,899 字节显示为 71.7 MiB，源文件 SHA-256 为 `8299779fb8a298a39708b61fb0e202a8237e526ef03e63afa49bae9c22215fcd`。

| 环境 | 结果 |
| --- | --- |
| Android 14 x86_64 平板模拟器 | 允许管理所有文件，剩余空间 9.1 GiB。1.2.6 接收 `Tablet.bin` 至 `Download/LinkDesk127`，进度 100% 后出现原报错。同目录实测 `renameat2(RENAME_NOREPLACE)` 返回 `EINVAL`，在本地对照目录成功。仅将平板升级为 1.2.7，Windows 1.2.6 重试原消息成功。再发送一份保存为 `Tablet(1).bin`。两份哈希均与源文件一致。 |
| Android 16 x86_64 平板模拟器 | 在 `Download/LinkDesk127` 下，1.2.6 普通短名成功，90 个汉字加 `.bin` 的同内容文件传完后失败。仅升级接收端，原消息重试成功，再次发送自动加 `(1)`。三份 SHA-256 均与源文件一致。切回内置目录后另收一份成功。 |
| Windows | 宿主机 CTest 8/8，收发测试 40 项通过。沙盒模拟收件目录禁止新建目标文件，1.2.6 换目录重试仍失败。仅升级接收端后，旧发送端重试原消息成功，自动编号为 `(2)`，原有两份文件不变。已核对权限提示和手动拒绝的区别、双向附件、安装升级和卸载。 |
| Linux | Arch CTest 9/9，收发测试 44/44。AppImage 和 Arch 包均验证了 FUSE、9p、跨挂载点保存、长文件名、空文件、重名抢占、写满及同步失败后的重试。复制到一半强制结束进程，重启后可继续完成。替换或改写目标时保留外部内容并另选名称。另测了 Arch 升级和卸载、无头服务及 systemd 用户服务。 |

[平板升级后显示旧失败原因](images/1.2.7/tablet-before.png) · [重试成功和同名收件](images/1.2.7/tablet-retry.png)

Android 共享存储的具体行为与系统组件版本有关。可对照 [Android 14 的改名处理](https://android.googlesource.com/platform/packages/providers/MediaProvider/+/android-14.0.0_r1/jni/FuseDaemon.cpp#1304) 和 [Android 16 的处理](https://android.googlesource.com/platform/packages/providers/MediaProvider/+/android-16.0.0_r1/jni/FuseDaemon.cpp#1393)。应用按实际文件操作结果选择保存方式。

两份 APK 均验证了发行签名、16 KiB 对齐、包名 `org.linkdesk.app`、版本号 `10207` 和对应 ABI。本轮 Android 实测使用 x86_64 模拟器，未覆盖 ARM64 真机。

Linux 的异常文件系统测试中，若文件系统同时错误报告硬链接数并拒绝删除，保存失败后可能留下一个空文件，程序不会反复创建。旧版收件的手动整理仍要求文件系统支持安全改名。

Qt Quick 离屏测试仍有旧版网络面板的长文本布局警告。测试用例将附件提示换行检查与所装字体的字宽分开，不影响发行包。复测 Windows 通过，Linux Qt 6.8.3 和 6.12 各 90/90。

[开发者手册](developer_guide.md) · [Linux 无头服务器指南](linux-server.md) · [1.2.6 按通道使用系统代理](release-1.2.6.md)
