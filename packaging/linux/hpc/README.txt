LinkDesk 1.2.8 · HPC 集群兼容包（CentOS 7 x86-64）

启动

首次安装可将整个 LinkDesk 目录解压到 ~/work，保留可执行权限和符号链接。
在集群图形桌面的终端执行 ~/work/LinkDesk/start.sh。通过版本目录安装时也可执行
~/work/LinkDesk/releases/1.2.8/start.sh。普通 SSH 会话可加 --version 检查版本。
程序使用 X11 和 Qt Quick 软件渲染，无需挂载 AppImage、输入管理员密码或更改系统库。

与旧版设备互传

两端都是 1.2.8 时，直连自动处理时钟偏差。与旧版设备互传或使用中继时，
如果节点的系统时间有误，可从时间准确的电脑执行以下命令。脚本在本包的
scripts 目录中。需要 Python 3 和可免交互登录的 SSH 配置。请将 cluster 换成自己的 SSH 别名。

    python scripts/calibrate-linkdesk-clock.py --ssh-host cluster --directory work/LinkDesk

SSH 需要连接到实际运行 LinkDesk 的节点。远端目录 ~/work/LinkDesk 应由本人所有，
权限为 0700。校时结果保存在该目录下的 clock-<boot_id>.json，仅供本程序使用，
不会调整系统时钟。节点重启、更换节点或校时超过 7 天后需在相应节点重新校时。
自定义 LINKDESK_CLOCK_DIR 时，--directory 应填写该目录相对远端家目录的路径。

资料与升级

无参数启动时，设备资料和默认收件目录保存在启动器旁的 profile 下。安装在
LinkDesk/releases/1.2.8 时，程序复用 LinkDesk/profile 和 LinkDesk 下的校时文件。
首次直接启动会生成个人口令文件 ~/.config/linkdesk-hpc/device.passphrase，
用于解锁本机设备身份。请将它和 profile 分开备份。升级前先退出旧程序，保留两者。
如使用自定义口令文件，请继续指定原来的 LINKDESK_PASSPHRASE_FILE。
传入任何命令行参数时，启动器不会自动补充 --profile 或设置口令。打开原资料时
请显式指定这两项，并先关闭使用同一资料的窗口。

本包基于同版 AppImage 主程序制作，仅在包内的 Qt Core 副本上移除标注 Linux 4.11 的
.note.ABI-tag，使用 Ubuntu 22.04 独立加载器、glibc 2.35 和 C++ 运行库。依赖清单、
源镜像校验值和许可文本见 runtime/usr/share/doc/linkdesk。进入含本说明的目录后，
运行 sha256sum -c files.sha256 可以核对程序文件。
