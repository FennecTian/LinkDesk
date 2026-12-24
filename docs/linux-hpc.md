# LinkDesk 1.2.8 集群兼容包

## 启动与更新

首次安装时，将 [HPC x86-64 兼容包](https://github.com/FennecTian/LinkDesk/releases/download/v1.2.8/LinkDesk-1.2.8-hpc-x86_64.tar.gz) 放入集群的 `~/work`。在集群图形桌面打开终端执行下面的命令。若已有 `LinkDesk` 目录，先退出程序并备份资料，另在空目录解包。

```sh
cd ~/work
tar -xzf LinkDesk-1.2.8-hpc-x86_64.tar.gz
cd LinkDesk
sha256sum -c --quiet files.sha256 && ./start.sh
```

以后在集群图形桌面中运行 `~/work/LinkDesk/start.sh`。普通 SSH 终端可用 `~/work/LinkDesk/start.sh --version` 核实版本。加载器、glibc 2.35 和 Qt 仅用于该程序，集群无需安装 FUSE 或更换系统库。

兼容包支持两种布局。直接解压时，程序和资料在同一个 LinkDesk 目录下。按版本更新时，程序放在 `LinkDesk/releases/1.2.8/`，顶层 `start.sh` 是指向该目录启动器的软链接。两种布局都保留 `LinkDesk/profile` 和 `~/.config/linkdesk-hpc/device.passphrase`。新旧程序不能同时打开同一份资料。请通过窗口的「关闭程序」退出后再启动新版。

## 时钟偏差与等待连接

两个 1.2.8 端点直连时，在已认证的连接上交换各自的单调时钟读数和本次连接的时钟编号。发送端按接收端的时间计算建连请求的截止值。心跳应答带回采样时间，往返不超过 5 秒时刷新估算。直连限速同样适用。每次重连都会更换编号。

发送端继续对建连声明签名，截止值为参考时间加 60 秒。接收端核对编号并要求截止值位于当前时间到未来 120 秒内。已接受的会话编号由本机单调时钟保留两分钟。新建连接时，旧连接的时间编号失效。

1.2.6 和 1.2.7 没有这些握手字段。和旧端通信、经中继建路、使用配对邀请或交换间接信任时，仍需共同的 UTC 基准。若集群系统时间有误，请从时间准确、已配置 SSH 别名的电脑上执行下列命令。把 `cluster` 换成实际的 SSH 别名，必要时加 `--bind-address` 和本机出站网卡地址。

```sh
python scripts/calibrate-linkdesk-clock.py --ssh-host cluster --directory work/LinkDesk --dry-run
python scripts/calibrate-linkdesk-clock.py --ssh-host cluster --directory work/LinkDesk
```

校时工具在 SSH 握手后采样 7 次，用往返最快的 3 次检查抖动。只在目标节点的私有目录写入当前开机编号对应的时间记录。应用用该节点的开机计时推算 UTC，约 30 秒内自动重读。节点重启、更换节点或记录超过 7 天后需要重新校时。记录无效时回到系统时间。程序不会更改系统时间、文件时间戳或 TLS 证书有效期检查。偏差过大导致证书失效时，需由管理员校正系统时间。

## 构建与校验

先按[通用构建说明](linux-packaging.md)在 Ubuntu 22.04 构建同版本 AppImage。在 x86-64 Linux 上准备安装了构建依赖的 Ubuntu 22.04 根目录，以及 `objcopy`、`localedef` 和中英文区域定义。下例从已验证的镜像制作独立运行包。

```bash
bash scripts/package-hpc.sh dist/linux/LinkDesk-1.2.8-linux-x86_64.AppImage /path/to/jammy
cd dist/linux/hpc
sha256sum -c LinkDesk-1.2.8-hpc-x86_64.tar.gz.sha256
```

先在空目录解包，再进入解出的 `LinkDesk` 执行 `sha256sum -c files.sha256` 和 `./start.sh --version`。每个版本都应在目标内核上验证主窗口和双向文件收发。仅移除 Qt Core 副本上的内核版本标记无法保证所有 Linux 内核都能运行。
