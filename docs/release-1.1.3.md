# LinkDesk 1.1.3 发布与验收

在桌面端打开“设置 → 关于”，即可查看正在运行的 LinkDesk 版本和 MIT 许可证。入口位于“主题”下方。许可证支持选择和一键复制，在窄窗口中自动换行。

根目录的 [LICENSE](../LICENSE) 同时作为页面和安装包的许可证文本。Windows 在程序目录附带 `LICENSE`，Linux 将其安装到 `/usr/share/licenses/linkdesk/LICENSE`，Arch 包声明 `license = MIT`。页面版本与命令行 `--version` 共同读取 CMake 构建版本。

Windows 通过 8/8 组 CTest。用正式安装包在独立 Windows 账户内从 1.1.2 原地升级并重复安装，保留一个卸载项。实际点击“主题”下方的“关于”，页面显示“版本 1.1.3”，复制按钮写入剪贴板的完整文本与随包的 `LICENSE` 一致。

Linux 在 WSL 中通过 9/9 组 CTest。用 AppImage 和 Arch 原生程序分别在独立 KDE Wayland 会话中打开“关于”，两者均显示 1.1.3。点击复制后，剪贴板字节与根目录的 `LICENSE` 相同。两种发布包的无头配对、收件和异常退出恢复测试通过。

| 发布文件 | 字节数 | SHA-256 |
| --- | ---: | --- |
| Windows x64 离线安装包（`LinkDesk-1.1.3-windows-x64-setup.exe`） | 26,201,659 | `ef282e842b9132ba79106e66438569a429e54b7d860375433ed6ac3dcc38b69e` |
| Windows 便携目录内的程序（`LinkDesk.exe`） | 1,920,946 | `a64016adc4d9364bacd002f444dd95a4bb25f016f722d4b2d0c24456083b7b61` |
| Linux x86-64 AppImage（`LinkDesk-1.1.3-linux-x86_64.AppImage`） | 50,596,344 | `01f46f0da4d9e92561cc5d1cb852287a3acb0d04e3848e046d348981bb4e5eb4` |
| Arch x86-64 makepkg 包（`linkdesk-1.1.3-1-x86_64.pkg.tar.zst`） | 660,858 | `b9394865acbc0c5c8af0269a8e4ebed1a7c004147b2414e2c5bd3225b3ac0b93` |
