<img src="ui/assets/LinkDesk.svg" width="68" alt="LinkDesk">

# LinkDesk 文件互传

在 Windows、Linux 和 Android 设备之间发送文件、图片和文字。两台设备可以直接配对，也可以通过双方信任的第三台设备转发。Linux 服务器无需桌面环境即可收发文件或充当中继。

[下载 1.2.8](https://github.com/FennecTian/LinkDesk/releases/tag/v1.2.8) · [用户指南](docs/user-guide.md) · [开发者手册](docs/developer_guide.md) · [Linux 无头服务](docs/linux-server.md)

## 安装

| 平台 | 下载 | 使用方法 |
| --- | --- | --- |
| Windows x64 | [离线安装包](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/LinkDesk-1.2.8-windows-x64-setup.exe) · [便携版 ZIP](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/LinkDesk-1.2.8-windows-x64-portable.zip) | 运行安装包，或完整解压便携版后启动 `LinkDesk.exe`。 |
| Android 9 及以上 | [ARM64 APK](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/LinkDesk-1.2.8-android-arm64-v8a.apk) · [x86_64 APK](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/LinkDesk-1.2.8-android-x86_64.apk) | 手机和平板通常选 ARM64。x86_64 适用于对应架构的模拟器和设备。 |
| Linux x86-64 | [AppImage](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/LinkDesk-1.2.8-linux-x86_64.AppImage) | 在下载目录执行下方命令。 |
| Arch Linux x86-64 | [原生包](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/linkdesk-1.2.8-1-x86_64.pkg.tar.zst) | 在下载目录执行 `sudo pacman -U ./linkdesk-1.2.8-1-x86_64.pkg.tar.zst`。 |
| HPC 集群 x86-64 | [CentOS 7 兼容包](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/LinkDesk-1.2.8-hpc-x86_64.tar.gz) | 解压后在图形桌面运行 `LinkDesk/start.sh`，无需管理员权限或挂载镜像。[安装与校时](docs/linux-hpc.md) |

```sh
chmod +x LinkDesk-1.2.8-linux-x86_64.AppImage
./LinkDesk-1.2.8-linux-x86_64.AppImage
```

[SHA-256 校验清单](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/SHA256SUMS) · [各平台验收记录](docs/release-1.2.8.md) · [Linux 运行环境](docs/linux-packaging.md#运行环境)

**1.2.8 修复了两端系统时间相差较大时，通道测速正常、发送却停在“等待连接”的问题。** 请将直连两端都升级到 1.2.8。若集群需要与旧版互传，或路径经过中继，请查看[传输校时说明](docs/linux-hpc.md#时钟偏差与等待连接)。

## 第一次发送文件

1. 在接收端打开“设置 → 本机设置”，启用 TCP 监听，记下局域网 IP 和端口。主范围的默认端口为 `48320`。
2. 在发送端打开“设置 → 设备与通道 → 添加设备”，按网络地址配对。双方核对指纹后，由接收端批准请求。
3. 在会话中选择收件设备，拖入文件或点击附件按钮发送。在 Android 上也可从相册或文件管理器选择“分享 → LinkDesk”。
4. 接收端确认收件后，发送端显示“已送达”。点附件旁的文件夹图标即可打开所在目录。

[设置收件目录](docs/user-guide.md#设置收件目录) · [通道与转发](docs/user-guide.md#连接与转发如何工作) · [按通道使用系统代理](docs/user-guide.md#按通道使用系统代理) · [离线时取消投递](docs/user-guide.md#离线时取消或删除消息)

## 从源码构建

```sh
git clone https://github.com/FennecTian/LinkDesk.git
cd LinkDesk
```

桌面版需要 CMake 3.24+、C++17、Qt 6.5+ 和 OpenSSL 3。Android 需要 Qt 6.11+、JDK、Android SDK 和 NDK。请先按[构建与本地调试](docs/developer_guide.md#构建与本地调试)准备平台依赖。

- Windows 在 PowerShell 7 中运行 `pwsh -File scripts/build.ps1 -Test`。
- Linux 使用 [CMake 和 Ninja](docs/developer_guide.md#linux-x86-64) 构建，可另行制作 [AppImage 和 Arch 包](docs/linux-packaging.md)以及 [HPC 兼容包](docs/linux-hpc.md#构建与校验)。
- Android 可在 Windows 上按 [Android 构建说明](docs/developer_guide.md#android-手机和平板)准备对应架构的 OpenSSL 和自己的签名密钥。

## 许可证

LinkDesk 采用 [MIT 许可证](LICENSE)。随包分发的组件沿用各自的许可证，详见 [Windows 组件说明](packaging/ThirdParty.txt)、[Android 许可文件](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/LinkDesk-1.2.8-android-licenses.zip)和 [Linux 打包说明](docs/linux-packaging.md)。
