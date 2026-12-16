# LinkDesk 1.0.10 Linux 验收记录

2026-11-23。Linux 发布标签为 `v1.0.10-linux`，移植基线为 `v1.0.10-windows`（`46d3e6e`）。跨系统测试使用原版 Windows 可执行文件，SHA-256 为 `3486027cbf916b31f56e7aa745a60c05a473d2e78f0583bd3b53562c44970b3b`。测试在独立资料目录中创建身份，核对两端程序报告的版本均为 1.0.10。

## 发布文件

在 `dist/linux` 下运行 `sha256sum -c LinkDesk-1.0.10-linux-SHA256SUMS` 可校验以下两个文件。

| 文件 | 字节数 | SHA-256 |
| --- | ---: | --- |
| AppImage（`LinkDesk-1.0.10-linux-x86_64.AppImage`） | 50,510,328 | `2805ac392136fb377289981330bcd47afe6a3b33fb8ddcbb16effd4bcb17ce9e` |
| Arch makepkg 包（`linkdesk-1.0.10-1-x86_64.pkg.tar.zst`） | 574,483 | `b9bfe996dc90a34be38ceff045ff079ed19a80ab53fc0a10ad42c1e58da657ea` |

## Windows 双向互传与断点恢复

每个方向都在发送端看到非零的已确认前缀后强制终止 Linux 进程，再用原资料重启。Linux 发件时中断发送端，Windows 发件时中断接收端。每次均由原任务完成，最终回执为 `delivered`，接收端文件与源文件的 SHA-256 相同。

| 发送方 → 接收方 | 文件字节数 | 中断前已确认字节 | 收件 SHA-256 |
| --- | ---: | ---: | --- |
| WSL Linux → Windows | 2,008,000 | 262,144 | `3c178fd18b914186df5a4cf945e147766e8e3b8fd8860af80b6d8ec0a8d1d39e` |
| Windows → WSL Linux | 5,566,000 | 262,144 | `0350d44c538ef6bd4c77fd24f6c7b8c60a9348aec410d26678907f5e7629f4ae` |
| 远程 Arch AppImage → Windows | 3,790,100 | 262,144 | `ebbc823d76b28dfc27b2e27138f7a74b87966d0fe83d83b6c4480490ac7349be` |
| Windows → 远程 Arch AppImage | 3,438,700 | 262,144 | `4440057f1b406953335bf9752c589663109058b0209be9855cf746ffa5505fb6` |

前两行分别使用原生构建、最终 AppImage 和 Arch 包内程序各跑一次。每次重启后按附件和对端标识核对传输日志。Linux 发送端实际发送 1,745,856 字节，Linux 接收端实际写入 5,303,856 字节，两者都恰好等于文件总长减去已确认的 262,144 字节。每轮收到的消息和落盘的文件均只有一份。

Windows 按 WSL 网卡地址发起配对，Linux 核对申请方指纹并批准。两端均读到对方签署的平台标识。本机自定义图标在设备与通道列表中一致，重启后仍保留。后两行使用远程 KDE 主机上的最终 AppImage，以无头模式运行。Windows 按地址配对，面向远程主机的 LinkDesk TLS 连接经过 SSH 端口转发。

在 WSL 的 Windows 磁盘检出目录中，可用以下命令复测前两行。网卡按实际情况替换。

```sh
python3 tests/wsl_windows_interop.py \
  dist/linux/LinkDesk-1.0.10-linux-x86_64.AppImage \
  dist/windows/LinkDesk-1.0.10/LinkDesk.exe --expect-version 1.0.10 \
  --linux-address "$(ip -4 -o addr show dev eth0 | awk '{print $4}' | cut -d/ -f1)" \
  --windows-work "$PWD/build"
```

## 桌面和无头服务

| 环境 | 实测结果 |
| --- | --- |
| 远程 Arch KDE Plasma 6.8.3 | 验证了 Arch 包的菜单入口、托盘、通过地址与端口发起配对、批准收件及最终回执。AppImage 通过桌面门户选择附件、收件目录和设备图标。另验证了自定义图标重置、KWallet 重启后重载身份，以及通过 XWayland 拖入文件。 |
| 16:9 拓扑图 | 远程 KDE Wayland 会话中的 7 项拓扑图 QML 检查通过，覆盖视口比例、节点边距、窄窗口、大字号与图标显示。 |
| Arch WSL2、systemd 用户服务 | 两个发布包均通过凭据加载、就绪通知、显式重启、强制终止后自动恢复与正常停止测试。8 个管理客户端累计查询 32 次，结果一致。停止后释放套接字与资料锁。测试使用临时单元。 |
| 构建与打包 | Linux CTest 8/8，Windows CTest 7/7。WSL 验证了 `makepkg -si` 安装、desktop entry 和图标，以及 `pacman -R linkdesk` 卸载。AppImage 通过隔离的 Ubuntu 22.04 无头测试，另通过多节点传输与路由验收。 |

部署方法见[无头服务器指南](linux-server.md)，构建基线与运行库见[打包说明](linux-packaging.md)。此前发布的测试证据保留在 [1.0.6 验收记录](linux-1.0.6-acceptance.md)。
