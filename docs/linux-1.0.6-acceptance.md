# LinkDesk 1.0.6 Linux 验收记录

2026-11-23。Linux 端使用 x86-64。原生构建环境为 Arch Linux / WSL2、Qt 6.12 和 OpenSSL 4.1。桌面实测使用另一台运行 KDE Plasma 6.8.3 的 Arch 主机。跨系统对照使用项目中已发布的 Windows 1.0.6 便携版。每项测试均新建设备资料。

| 场景 | 结果 |
| --- | --- |
| Arch 原生构建 | 7 项 CTest 通过，覆盖传输、选路、网络、拓扑、引擎、QML 和 Linux 无头服务。Windows 回归的 6 项 CTest 通过。 |
| KDE 桌面 | 从 desktop entry 启动。Wayland 下使用 KDE 文件选择器将 `附件 #1.txt` 加入草稿，再用目录选择器变更收件目录并核对持久化结果。托盘可恢复窗口和退出。重启后从 KWallet 读回相同的公钥指纹。 |
| AppImage 桌面 | 最终镜像经菜单启动，QtCore、Wayland 插件和桌面门户插件均从镜像内加载。使用 KDE 门户选择含空格和井号的附件，草稿显示正确文件名。选择的中文收件目录写入数据库。 |
| 拖放 | 在同一 Plasma 会话下通过 XWayland/XCB，将外部 Xdnd 的 `text/uri-list` 拖放到目标窗口，带空格、中文和井号的文件名正确出现在附件列表。 |
| 无显示服务 | 清除显示与会话总线环境，指定不存在的 QPA 平台。测试通过本地 Unix 套接字完成配对、审批、按设备自动接收、设置收件目录、收件和回执核对。错误命令、无效监听地址、端口冲突和重复打开同一份资料均返回失败。 |
| systemd 用户单元 | 在 WSL 的实际用户管理器验证凭据交付、就绪通知、正常停止、重启和强制终止后的自动恢复。身份保持一致，停止后锁与套接字均释放。使用临时单元和独立资料。 |
| 落盘出错后的重试 | 在 Linux 测试接收端，对附件改名后的目录同步注入一次 EIO。故障确实触发，随后同一任务重试成功，收到完整内容和最终回执。 |
| 按需连接和中继 | WSL 多进程端到端用例完成直接传输、重启续传、三节点中继、离线后按需连接、四节点备用路径和删除通道后恢复历史。另测方向限制、逐条路由偏好、必经节点和撤销中继授权。 |
| Arch 包 | WSL 和远程 Arch 主机均用 makepkg 从源码构建成功。WSL 使用 pacman 安装、核对文件并卸载。包内附命令、desktop entry、图标和 systemd 用户单元。desktop-file-validate 通过。 |
| AppImage 服务器 | 在 WSL 对一次性解包后的最终镜像执行真实 systemd 启动、停止、重启与崩溃恢复。8 个并发客户端共完成 32 次管理查询，设备身份与监听端口一致。Ubuntu Base 22.04 按[依赖说明](linux-packaging.md)补齐共享库后，无桌面、无系统 Qt 的环境可启动引擎。 |

## 跨系统与跨主机的实际收件

| 发送方 → 接收方 | 文件字节数 | 收件 SHA-256 | 最终回执 |
| --- | ---: | --- | --- |
| WSL Linux → 已发布 Windows 版 | 2,008,000 | `3c178fd18b914186df5a4cf945e147766e8e3b8fd8860af80b6d8ec0a8d1d39e` | delivered |
| 已发布 Windows 版 → WSL Linux | 5,566,000 | `0350d44c538ef6bd4c77fd24f6c7b8c60a9348aec410d26678907f5e7629f4ae` | delivered |
| WSL ↔ 远程 Arch 主机，两向各一次 | 3,012,000 | `f395e7ac91e3f4c724c85a79133c26a7695c960333f239ef9930aab452a7b698` | 两向均为 delivered |

Windows 拨入 WSL 的虚拟网卡，双方使用同一条已认证的 TLS 会话发送文件。Linux 原生构建和发布 AppImage 各执行了一轮。在 Windows → Linux 场景中，发送端确认前 262,144 字节后强制终止 Linux 接收进程。接收端用原资料重启，发送端原任务获得最终回执，接收历史中只有一条记录。远程主机场景将 LinkDesk 的 TCP 连接经 SSH 转发至对方回环地址，两端各自读取实际收件并核对摘要。

在 WSL 项目根目录可以复测 Windows 互通。将网卡地址和 Windows 可写的工作目录换为本机的值。

```sh
python3 tests/wsl_windows_interop.py build-linux/linkdesk dist/windows/LinkDesk-1.0.6/LinkDesk.exe \
  --linux-address "$(ip -4 -o addr show dev eth0 | awk '{print $4}' | cut -d/ -f1)" \
  --windows-work "$PWD/dist"
```

桌面验证覆盖 Plasma Wayland 及该会话中的 XWayland。GNOME、独立 Xorg 会话与 ARM64 未纳入本轮实机测试。测试期间曾重启远程用户的 AT-SPI 无障碍总线服务，结束时已核对注册表可访问、原无障碍开关保持关闭，桌面文档门户挂载正常。临时服务与测试窗口已经关闭，测试用 KWallet 条目已清理。
