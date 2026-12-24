# Linux 无头文件传输服务器

一台服务器可以接收文件、主动发送文件，或者按方向为已授权的邻居中继。服务通过 TCP 与其他 LinkDesk 设备通信。管理员在本机或 SSH 会话中使用 `linkdesk --command` 操作同一台正在运行的服务器。配对、收件审批和最终回执都沿用桌面协议。

旧版 Linux 集群可使用 [HPC x86-64 兼容包](linux-hpc.md)。与旧版设备互传或使用中继时，请保持各节点的 UTC 时间一致。

## 在 systemd 下运行

安装 Arch 包后，以准备持有收件和设备身份的普通用户执行以下命令。首次部署创建随机解锁口令，已有口令应继续使用。请将口令与服务器资料分别备份。重启、升级和重装时都需要原来的口令才能打开原身份。

```sh
install -d -m 700 "$HOME/.config/linkdesk"
(umask 077; set -C; openssl rand -hex 32 > "$HOME/.config/linkdesk/server.passphrase")
systemctl --user daemon-reload
systemctl --user enable --now linkdesk.service
systemctl --user status linkdesk.service
linkdesk --command state
```

系统将 `~/.config/linkdesk/server.passphrase` 通过 `LoadCredential` 交给服务。服务的 profile 位于 `~/.local/share/linkdesk-server`，初始收件目录为该目录的 `Inbox`。管理套接字位于 `$XDG_RUNTIME_DIR/linkdesk/control.sock`，仅服务所属用户可以访问。新建的服务默认监听 `0.0.0.0:48320`，可以按需要在防火墙中放行目标网络的 TCP 入站。服务与同机桌面使用独立资料。同时运行两个监听实例时，请给它们分配不同端口。[systemd 凭据与运行目录](https://www.freedesktop.org/software/systemd/man/latest/systemd.exec.html)

如需在主机启动时运行服务并在 SSH 注销后继续接收，管理员可执行 `loginctl enable-linger 用户名`。之后可用 `loginctl show-user 用户名 -p Linger` 核对。查看日志用 `journalctl --user -u linkdesk.service`，停用服务用 `systemctl --user disable --now linkdesk.service`。[loginctl 用户驻留](https://www.freedesktop.org/software/systemd/man/latest/loginctl.html)

### 通过 AppImage 启动同一个服务

将 AppImage 保存在 `~/Applications/LinkDesk.AppImage`，并执行 `chmod +x ~/Applications/LinkDesk.AppImage`。按上节创建口令文件，然后将镜像一次性解包到独立的版本目录。服务与多条并发管理命令可同时从这里加载库和插件。没有 FUSE 时也按此方式部署。使用 `APPIMAGE_EXTRACT_AND_RUN=1` 时，只向临时启动器发送退出信号可能会留下服务进程。直接运行解包目录中的 `AppRun` 可让 systemd 管理实际服务。精简系统需要先安装程序加载时使用的共享库，Ubuntu Base 的依赖命令见[运行环境说明](linux-packaging.md#运行环境)。

```sh
versiondir="$HOME/Applications/LinkDesk-1.2.8"
mkdir -p "$versiondir"
(cd "$versiondir" && "$HOME/Applications/LinkDesk.AppImage" --appimage-extract)
install -Dm644 "$versiondir/squashfs-root/usr/lib/systemd/user/linkdesk.service" "$HOME/.config/systemd/user/linkdesk.service"
systemctl --user daemon-reload
systemctl --user edit linkdesk.service
```

将以下配置写入覆盖文件，然后运行 `systemctl --user enable --now linkdesk.service`。管理命令里的 `linkdesk` 换为 `~/Applications/LinkDesk-1.2.8/squashfs-root/AppRun`。升级时解包至新版本目录，更新服务路径后重启。

```ini
[Service]
ExecStart=
ExecStart=%h/Applications/LinkDesk-1.2.8/squashfs-root/AppRun --headless --profile %h/.local/share/linkdesk-server --socket %t/linkdesk/control.sock
```

## 配对、自动收件和发送

在 1.1.0 中可以用一个地址配对。桌面客户端填写服务器可达的 IP 地址及 TCP 端口发起申请，也可以从另一台无头实例执行以下命令。仅填写 IP 时使用默认端口 48320，指定 IPv6 端口时使用 `[地址]:端口`。

```sh
linkdesk --command pairAddress --args '{"address":"192.168.1.20:48320"}'
```

服务器管理员运行 `linkdesk --command state | jq '.result.pairRequests'`，通过可信渠道核对申请方指纹后，用下文的 `answerPair` 批准。若需让对端通过 NAT 映射回拨，可设置 `saveLocal` 的 `networkHost` 与 `networkPort`。它们与本机实际监听的地址和端口分别保存。

下例中的 `192.168.1.20` 是客户端可以连到的服务器地址。在 VPN、多网卡或 DNS 环境，换为客户端实际可访问的 IP 或主机名。创建邀请时的 `host` 只改变本次邀请里公布的地址。

```sh
linkdesk --command createInvite --args '{"host":"192.168.1.20"}' | jq -er .result
linkdesk --command state | jq '.result.pairRequests'
```

将第一条命令输出的邀请通过可信渠道交给客户端，在客户端粘贴邀请并核对服务器指纹。申请后，第二条命令会列出待批对象。核对申请方指纹，再用申请的 `id` 批准。若希望服务器自动接收这台设备今后发送的附件，使用同一条记录中的 `peerId` 单独授权。把示例中的占位文字替换为实际 ID。示例用到的 `jq` 可用 `pacman -S jq` 安装。

```sh
linkdesk --command answerPair --args '{"id":"申请的 id","allow":true}'
linkdesk --command setAutoAccept --args '{"id":"设备的 peerId","allow":true}'
linkdesk --command saveLocal --args '{"inbox":"/home/username/LinkDesk-Inbox","quotaMiB":8192}'
linkdesk --command sendDraft --args '{"recipients":["对方设备 UUID"],"text":"文件已准备好","files":["/home/username/report.pdf"]}'
linkdesk --command state | jq '.result.messages[] | {id, deliveries}'
```

按需将 `allow` 设为 `false` 可拒绝配对或撤销自动收件。手动审批附件时，运行 `linkdesk --command state | jq '.result.requests'`，再执行 `linkdesk --command accept --args '{"id":"附件 id","peer":"发送方 peer","allow":true}'`。发送方的 `deliveries[].code` 到达 `delivered` 时表示已获得最终回执。大文件的暂存配额和通道限额均可独立设置。

从 1.2.3 起，新收件直接写入所选目录，重名时在扩展名前加 `(1)`、`(2)`。原名、实际路径和 SHA-256 可在本机资料的 `transfer.sqlite` 的 `inbox_files` 视图核对。1.2.8 与 1.2.3 使用相同数据库结构。从更早版本升级前，请停止服务并备份资料。

若服务器收件在 100% 后提示“无法提交收件文件”，请将接收端升级到 1.2.7 或更高版本。部分 FUSE、9p 挂载不支持禁止覆盖的改名操作。程序会独占创建目标，后台复制并重新核对 SHA-256。在收到最终回执前，文件管理器可能已能看到尚未写完的文件。暂存件和目标同时存在时需要额外一份文件的可用空间。空间不足时可先用 `saveLocal` 指定新的可写收件目录，再在发送端重试原消息。已成功的收件不会移动，断线续传保留原来的目录。[修复与验收](release-1.2.7.md)

如果发送端的 M4A 录音传完后显示“文件扩展名、文件头与声明类型不符”，请升级接收端的程序或更新服务的 `ExecStart` 路径，执行 `systemctl --user daemon-reload` 和 `systemctl --user restart linkdesk.service`。确认服务已重新上线，再在发送端重试原消息。已遭拒收的附件需要重新传输。

```sh
linkdesk --command saveLocal --args '{"inboxScanSeconds":10,"topologyRefreshSeconds":0,"statusRefreshMs":200}'
linkdesk --command scanInbox
linkdesk --command state | jq '.result.messages[] | select(.outgoing == false) | .items[] | {name, originalName, state, path}'
```

`scanInbox` 异步检查收件，查询状态时请给大文件留出校验时间。将 `inboxScanSeconds` 或 `topologyRefreshSeconds` 设为 0 可关闭相应周期任务。需要整理旧文件时，执行一次 `linkdesk --command flattenInbox`。该命令将旧版 UUID 子目录内校验通过的收件移至各自原来的收件目录，已有外部引用需要同步修改。

所有命令都返回一行包含 `result` 和 `error` 的 JSON。命令失败时退出码非零。使用 `--args -` 可以通过标准输入提供 JSON 参数，例如从受保护文件读取含邀请的请求。将管理套接字放在当前用户所有且仅该用户可写的目录。服务端的 `--socket` 和管理命令的 `--socket` 可以指定同一条绝对路径来管理其他实例。

### 切换拨号方向与测速

按地址配对未能反向连接时，可以在原通道上设置新的对方地址。先用下面的命令查出设备和通道编号。在后续命令中替换两个 UUID、示例 IP 和端口，按需选择配置。

```sh
linkdesk --command state | jq '.result.channels[] | {id, name, paths}'
```

让服务器只接受对方连入时，用同一条路径的编号执行以下命令。服务器需要启用监听。对方的来源 IP 可变，仍需通过配对身份、范围和访问规则检查。

```sh
linkdesk --command saveChannelPath --args '{"id":"设备 UUID","channelId":"通道 UUID","incomingOnly":true}'
```

要让服务器主动拨号，可以指定对方现在的 IP 与监听端口。原通道已保存过对方地址时，只传两个编号和 `incomingOnly=false` 即可恢复上次的地址和拨号方向。首次修改自动识别的仅连入通道时，请像下例一样在同一次请求中填好对端信息。

```sh
linkdesk --command saveChannelPath --args '{"id":"设备 UUID","channelId":"通道 UUID","incomingOnly":false,"remoteHost":"192.168.1.20","remotePort":48320,"policy":{"dial":true,"acceptDial":true}}'
```

`selectChannelPath` 可以按两个编号选用一条路径。`testChannelSpeed` 测试单条通道，`testAllChannelSpeeds` 比较这台设备的可用通道并优选。仅连入通道需要等对方连入，`canMeasure` 为真时可以复用连接测速。批量测速跳过离线的仅连入通道。下面两种测速命令任选一条，等待本轮结束后再发起下一次测试。

```sh
linkdesk --command testChannelSpeed --args '{"id":"设备 UUID","channelId":"通道 UUID"}'
linkdesk --command testAllChannelSpeeds --args '{"id":"设备 UUID"}'
linkdesk --command state | jq '.result.channels[].paths[] | {channelId,selected,incomingOnly,online,canMeasure,speedStatus,speedBps,measuredAt}'
```

管理员可以用 `forceDeleteMessage` 指定从 `state.messages` 取得的 `id` 与 `sender` 来移除一条消息，或用 `forceClearHistory` 清空当前范围。这些命令会终止未完成的传输，并保留已保存的收件文件。

### 按通道配置系统代理

先查出目标设备和通道编号。使用 `saveChannelPath` 时，把 `useSystemProxy` 放在参数顶层，传布尔值 `true` 或 `false`。旧通道和新建通道都默认关闭。启用后，已有的本机出站连接会在当前任务结束后按新配置重连。仅连入通道的开关只在恢复出拨后生效。

```sh
linkdesk --command state | jq '.result.channels[] | {id,name,paths:[.paths[] | {channelId,name,selected,remoteHost,remotePort,useSystemProxy}]}'
linkdesk --command saveChannelPath --args '{"id":"设备 UUID","channelId":"通道 UUID","useSystemProxy":true}'
linkdesk --command state | jq '.result.channels[].paths[] | {channelId,online,connectionMode,proxyHost,proxyPort,pendingReconnect,canMeasure,speedError}'
```

服务进程使用自己的系统代理环境。通过 SSH 执行管理命令时，当前终端的环境变量不会传给已经运行的服务。使用 systemd 用户服务时，可以运行 `systemctl --user edit linkdesk.service`，按需填写以下内容，再用 `systemctl --user restart linkdesk.service` 重启服务。示例的代理地址与绕过目标请换成实际地址。

```ini
[Service]
Environment="http_proxy=http://127.0.0.1:7890"
Environment="no_proxy=127.0.0.1,192.168.1.20"
```

AppImage 与 Arch 包均已验证小写 `http_proxy`，也可使用 `socks5://127.0.0.1:1080`。两种包所用的 Qt 代理后端不同，建议对 `no_proxy` 使用明确的目标 IP，并查看在线状态的 `connectionMode`。其中 `http` 和 `socks5` 表示实际使用的隧道，`direct` 表示直连，`incoming` 表示对方连入。首次配对仍直连。

系统为目标选出代理后，若指定了本机 IP 或源端口，拨号会失败。把该通道的 `localHost` 设为 `""`、`localPort` 设为 `0` 可恢复自动绑定。若需保留绑定，关闭该通道的代理，或确认系统对目标返回直连。代理不可达时不会自动尝试直连。

### 通过中继交换终端身份卡

两端和沿途的直接邻居均使用 1.2.1 或支持相同交换协议的版本时，管理员可在发件服务器运行以下命令。设备 UUID 和申请编号来自不同字段，分别代入对应命令。

```sh
linkdesk --command probe
linkdesk --command state | jq '.result.devices[] | {id,name,trusted,direct,canRequestIndirectTrust}'
linkdesk --command requestIndirectTrust --args '{"id":"收件设备 UUID"}'
```

对端管理员查看申请人的 UUID 和指纹，通过可信联系方式核对后批准。批准会保存终端身份，原来等待核验的投递会继续使用已有中继。对方发来附件时，单独使用 `accept` 回复收件询问。

```sh
linkdesk --command state | jq '.result.indirectTrustRequests[] | {requestId,peerId,name,fingerprint}'
linkdesk --command answerIndirectTrust --args '{"id":"上一步的 requestId","allow":true}'
```

无人值守时，可按需独立设置 `saveLocal` 的 `allowIndirectTrust`（被申请时自动提供本机卡）与 `trustAllIndirect`（自动信任通过核验的卡，也向允许回卡的成员主动索卡）。两项都是 JSON 布尔值，默认均为 `false`。白名单、封禁和本机转发规则仍按当前范围执行。

## 前台启动与排查

没有 systemd 用户管理器时，可以直接运行服务。示例沿用 systemd 的 profile、口令和管理地址。先停止占用该资料的实例，然后运行以下命令。

```sh
install -d -m 700 "$XDG_RUNTIME_DIR/linkdesk"
LINKDESK_PASSPHRASE_FILE="$HOME/.config/linkdesk/server.passphrase" \
  linkdesk --headless --profile "$HOME/.local/share/linkdesk-server" \
    --socket "$XDG_RUNTIME_DIR/linkdesk/control.sock"
```

若环境没有设置 `XDG_RUNTIME_DIR`，也可创建属于该用户的私有目录，并在启动和管理命令中用 `--socket` 指向其中一个套接字。后台服务无需显示服务器、输入管道或已解锁的桌面密钥环。`SIGTERM` 与 Ctrl+C 会结束事件循环并释放数据库、套接字和资料锁。由其他进程通过管道控制的实例仍可使用 `--headless --stdio`，标准输入结束或收到 `quit` 时正常退出。

监听端口占用、凭据无效或同一范围的资料已被打开时，无头启动会返回非零。用 `journalctl --user -u linkdesk.service -n 50` 查看原因。若需修正无法绑定的已有地址，可停服，在前台命令末尾加 `--bind 新的本机IP --port 新端口`，成功启动后按 Ctrl+C，再启动用户单元。
