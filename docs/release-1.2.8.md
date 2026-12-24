# LinkDesk 1.2.8 发布与验收

2026 年 12 月 24 日发布。[下载 1.2.8](https://github.com/FennecTian/LinkDesk/releases/tag/v1.2.8) · [按平台选择安装包](../README.md#安装) · [集群安装与校时](linux-hpc.md)

## 通道测速正常，发送却停在「等待连接」

在系统时钟相差较大的两台设备上，通道配对、测速都可能成功，但接收端会把建连请求判为已过期或超出有效时间范围。请先将直连的两端升级到 1.2.8。此次升级沿用 1.2.7 的数据库结构，保留原配对、通道和消息队列。

两个新版端点在已认证的连接上交换单调时钟读数和本次连接的随机编号，发送端按接收端的时间计算截止值。直连限速时也适用。建连声明仍需签名，有效期为 60 秒。接收端检查时钟编号、截止值和重复会话，重连后使用新编号。建连过期或长时间没有应答时，程序会提示检查设备时间。

与旧版互传、经中继转发、使用配对邀请或交换间接信任时仍需共同的 UTC 基准。集群端可用包内的 `scripts/calibrate-linkdesk-clock.py`，从时钟准确的电脑经 SSH 建立应用专用的时间记录。更换节点、节点重启或记录超过 7 天后需要重新校时。脚本拒绝超过 12 小时的偏差。TLS 证书有效期仍按系统时间检查。

## HPC 集群兼容包

在运行 CentOS 7、内核 3.10、系统 glibc 2.17 的 x86-64 集群上验证。兼容包自带加载器、glibc 2.35 和 Qt 运行库，不需要管理员权限、FUSE 或修改系统库。图形界面使用 X11 和软件渲染。其他集群的内核、桌面环境和运行权限可能不同。

首次安装时，将压缩包放在 `~/work` 下，确认尚无同名 `LinkDesk` 目录，再从集群图形桌面的终端执行以下命令。

```sh
cd ~/work
tar -xzf LinkDesk-1.2.8-hpc-x86_64.tar.gz
cd LinkDesk
sha256sum -c --quiet files.sha256 && ./start.sh
```

以后运行 `~/work/LinkDesk/start.sh` 即可。已有用户应先退出旧程序，保留 `LinkDesk/profile` 和 `~/.config/linkdesk-hpc/device.passphrase`，按[升级说明](linux-hpc.md#启动与更新)在独立目录解包。

## 跨设备实测

Windows 与集群系统时钟相差约 3,153 秒。每轮测试使用独立的临时资料，按网络地址配对，通过 LinkDesk 直连传输随机文件。表中数值是发送端最终确认的字节数。

| Windows | 集群 | 时间处理 | 集群 → Windows | Windows → 集群 |
| --- | --- | --- | ---: | ---: |
| 1.2.6 | 1.2.7 | 系统时间 | 0，等待连接 | 0，等待连接 |
| 1.2.8 | 1.2.8 | 直连自动处理，未提供校时记录 | 262,147 | 393,241 |
| 1.2.6 | 1.2.8 | 集群读取 SSH 校时记录 | 262,147 | 393,241 |

后两轮均验证了收件目录中的实际文件、双方 SHA-256、确认字节数和最终送达回执。另在 WSL 与 Windows 间进行双向传输及中断恢复测试，两个方向均只生成一份收件文件和一条消息。

## 各平台验收

- Windows x64 通过 8 项 CTest 和端到端、按需连接、路由及间接信任测试。便携 ZIP 解压后逐一核对 1,471 个文件，使用解压后的程序完成跨机验证。已生成离线安装包，未在本机执行安装器。
- Linux 通过 9 项 CTest。AppImage 和 HPC 兼容包通过无头服务及间接信任测试。集群上校验了 HPC 包内清单的 1,672 个文件，并运行正式包完成上述传输。
- Arch Linux 原生包使用发行版 Qt 6.12 和 OpenSSL 4 构建。解包后通过版本、动态库、离屏窗口、无头服务和间接信任检查。未在宿主系统安装。运行需要匹配的 `libssl.so.4` 和 `libcrypto.so.4`。
- Android 两种架构均为 `org.linkdesk.app`，版本号 1.2.8，版本代码 10208。验证了签名与上一版一致、ABI 和 16 KiB 对齐。Android 16 x86_64 模拟器从 1.2.7 覆盖升级后冷启动成功。未在 ARM64 真机上运行。

## 下载与校验

下载 [SHA256SUMS](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/SHA256SUMS) 和所需安装包后，可在 Linux 下载目录运行 `sha256sum -c --ignore-missing SHA256SUMS`，或在 PowerShell 中使用 `Get-FileHash -Algorithm SHA256` 核对下载文件。

| 文件 | 字节 | SHA-256 |
| --- | ---: | --- |
| [LinkDesk-1.2.8-android-arm64-v8a.apk](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/LinkDesk-1.2.8-android-arm64-v8a.apk) | 75,254,050 | `e58af1a3d7d8389bdaef3b2234a6793c6e2004691be049ddb196edc63c78c6f0` |
| [LinkDesk-1.2.8-android-licenses.zip](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/LinkDesk-1.2.8-android-licenses.zip) | 334,537 | `e687a9f965612bee60a335497ef16d7b6e83f0ac96d631df733236bf0f22dce6` |
| [LinkDesk-1.2.8-android-x86_64.apk](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/LinkDesk-1.2.8-android-x86_64.apk) | 77,117,205 | `5cb569232e7ba4ef70b77f7ee22776ced979e1ed7c05d646b4795128166cb5ba` |
| [LinkDesk-1.2.8-hpc-x86_64.tar.gz](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/LinkDesk-1.2.8-hpc-x86_64.tar.gz) | 62,374,467 | `80def80f386c63f55f30f60e613c9111e8b778e1fb2b7424b57653604493de29` |
| [LinkDesk-1.2.8-linux-x86_64.AppImage](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/LinkDesk-1.2.8-linux-x86_64.AppImage) | 50,751,992 | `7c42c6c588e94d2211ed90a01b450d7b8ff8f92e7340eb41346a9c170ef5066c` |
| [LinkDesk-1.2.8-windows-x64-portable.zip](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/LinkDesk-1.2.8-windows-x64-portable.zip) | 36,809,307 | `97756b3e2759fada63f219dbdb249038edc09231a7462caac7617e76c5b8f803` |
| [LinkDesk-1.2.8-windows-x64-setup.exe](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/LinkDesk-1.2.8-windows-x64-setup.exe) | 26,318,865 | `3cd32d28f4425ab3bec3ef2a85b32d5cb033fd2dd03149bc5bc1118afa19a05d` |
| [linkdesk-1.2.8-1-x86_64.pkg.tar.zst](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/linkdesk-1.2.8-1-x86_64.pkg.tar.zst) | 808,683 | `94665c2719beafee31986750b4860e2df5c73df773bb3e720c9c86fdf92faf3e` |
