# Linux 发布包的构建与兼容性

需要在 CentOS 7 上运行时，见[集群兼容包和传输校时](linux-hpc.md)。以下为通用 AppImage 的构建说明。

本次 x86-64 AppImage 在 Ubuntu 22.04 的 glibc 2.35 环境中构建，使用 GCC 11.4、CMake 3.31.10、Qt 官方 6.8.3 套件和 Ubuntu 的 OpenSSL 3。Arch 包通过 `makepkg` 从同一份项目源码编译，使用发行版提供的 Qt 和 OpenSSL。桌面安装及卸载见[项目首页](../README.md)，服务配置见[无头服务器指南](linux-server.md)。

## 在 Ubuntu 22.04 复现 AppImage

在 x86-64 Ubuntu 22.04 环境中安装构建工具、Qt 使用的系统库和密钥环客户端。以下命令在项目根目录执行。

```bash
sudo apt-get update
sudo apt-get install -y --no-install-recommends \
  build-essential ninja-build pkg-config python3-pip curl ca-certificates \
  squashfs-tools desktop-file-utils patchelf file libsecret-tools libssl-dev \
  libgl1-mesa-dev libegl1-mesa-dev libfontconfig1-dev libdbus-1-3 \
  libxkbcommon-x11-0 libx11-xcb1 libxcb-cursor0 libxcb-icccm4 \
  libxcb-image0 libxcb-keysyms1 libxcb-render-util0 libxcb-randr0 \
  libxcb-shape0 libxcb-xinerama0 libxcb-xinput0 libxcb-xkb1 \
  libwayland-client0 libwayland-cursor0 libwayland-egl1 libwayland-server0
python3 -m pip install --user 'aqtinstall==3.3.0' 'cmake==3.31.10'
export PATH="$HOME/.local/bin:$PATH"
aqt install-qt linux desktop 6.8.3 linux_gcc_64 -O "$HOME/Qt" \
  --archives icu qtbase qtdeclarative qtsvg qttranslations qtwayland
QMAKE="$HOME/Qt/6.8.3/gcc_64/bin/qmake" bash scripts/package-appimage.sh
```

脚本从 `ui/qml` 解析导入，收集 XCB、Wayland、桌面门户、SQLite、TLS 和图片插件。产物自带 OpenSSL 与 `secret-tool`。打包工具及 AppImage 启动器按固定版本下载并校验 SHA-256，缓存于 `${XDG_CACHE_HOME:-~/.cache}/linkdesk-packaging/`。构建目录与产物目录可分别作为脚本的第一、第二个参数传入。默认产物为 `dist/linux/LinkDesk-1.2.8-linux-x86_64.AppImage`。在更新的发行版上重新构建会改变运行库要求。

## 在 Arch Linux 构建原生包

安装 `base-devel` 后，以普通用户在项目根目录执行下列命令。`makepkg -si` 会安装构建依赖并调用 pacman 安装生成的包。只需构建时用 `makepkg -s`。

```bash
cd packaging/arch
makepkg -si
```

默认产物在 `dist/linux/archlinux/linkdesk-1.2.8-1-x86_64.pkg.tar.zst`。从已有包安装可运行 `sudo pacman -U ./dist/linux/archlinux/linkdesk-1.2.8-1-x86_64.pkg.tar.zst`，卸载使用 `sudo pacman -R linkdesk`。可通过 makepkg 的 `PKGDEST` 选择其他输出目录。

## 验证将要分发的两个程序

从发布提交的同一份源码为两种包分别建立空构建目录。复制归档或切换源码树时，文件时间戳可能比已有目标文件早。可从项目根目录直接对生成的 AppImage 和解出的 Arch 程序执行下列验收。脚本为每个节点建立独立资料，运行结束后清理。

```bash
APPIMAGE_EXTRACT_AND_RUN=1 python3 tests/indirect_trust.py dist/linux/LinkDesk-1.2.8-linux-x86_64.AppImage
pkg_root=$(mktemp -d)
bsdtar -xf dist/linux/archlinux/linkdesk-1.2.8-1-x86_64.pkg.tar.zst -C "$pkg_root"
python3 tests/indirect_trust.py "$pkg_root/usr/bin/linkdesk"
```

## 运行环境

桌面使用所在系统的 Wayland 合成器或 X11 服务、显卡驱动、字体和密钥环。AppImage 使用系统的 glibc 和 `libstdc++.so.6`。本次发布包的 143 个 ELF 文件所引用的最高版本为 `GLIBC_2.34`、`GLIBCXX_3.4.21` 与 `CXXABI_1.3.13`。运行测试覆盖 Ubuntu 22.04 用户空间和 Arch x86-64。

无头模式沿用同一可执行文件，因此动态加载器仍需能找到 OpenGL/EGL 和字体等共享库。在 Ubuntu Base 22.04 amd64 上，下面的命令足以准备服务器运行环境。随后可直接用口令文件运行无头实例。测试在没有 X Server、Wayland 合成器和 Qt 安装的环境中完成。

```bash
sudo apt-get install --no-install-recommends \
  libstdc++6 libgl1 libegl1 libopengl0 libfontconfig1 libcom-err2 \
  libgpg-error0 libpng16-16 libuuid1 zlib1g
```

Linux 打包验收使用 `desktop-file-validate` 检查菜单项，实际运行 AppImage 的 FUSE 挂载与解包入口，在隔离的 Ubuntu 22.04 用户空间检查所有 Qt 插件的动态库解析，并通过 `QT_QPA_PLATFORM=offscreen` 和 Qt Quick 软件后端创建窗口。无显示环境的配对、收件、管理与崩溃恢复由 `tests/linux_server.py` 覆盖。

1.0.10 的 AppImage 与 `makepkg -si` 安装的 Arch 程序按地址互相配对，双方都能识别 Linux 平台，并将多分辨率 ICO 自定义设备图标保存为 256 × 256 PNG。两种包的菜单图标与项目的 `ui/assets/LinkDesk.svg` 完全相同。Arch 卸载通过 `pacman -R` 验证，命令、菜单、图标和服务单元均已移除。
