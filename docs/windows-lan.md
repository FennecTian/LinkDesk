# 两台 Windows 电脑验收

在两台电脑安装同一个 LinkDesk 安装包，连接有线千兆局域网，选择本机 SSD 作为测试盘。两端需要 Python 3.11 或以上版本。以下命令在 PowerShell 中执行，示例以甲发送、乙接收。请替换两台电脑的实际网卡地址、资料目录和工作目录。

## 准备身份

两端先进入安装目录内的 `validation` 文件夹，在该目录执行脚本。使用源码时可进入项目的 `tests` 文件夹。以下示例采用默认安装位置。

~~~powershell
$exe = "$env:LOCALAPPDATA\Programs\LinkDesk\LinkDesk.exe"
Set-Location "$env:LOCALAPPDATA\Programs\LinkDesk\validation"
~~~

甲创建验收资料。

~~~powershell
python windows_lan.py prepare --exe "$exe" --profile D:\LinkDeskQA\profile-A --work D:\LinkDeskQA\A --bind 192.168.1.21 --port 48321
~~~

乙创建验收资料。

~~~powershell
python windows_lan.py prepare --exe "$exe" --profile D:\LinkDeskQA\profile-B --work D:\LinkDeskQA\B --bind 192.168.1.22 --port 48322
~~~

两端各生成 `lan-card.json`，屏幕上显示本机完整公钥指纹。用 U 盘或可信渠道交换这一个公开文件，分别保存为甲工作目录的 `B-card.json` 和乙工作目录的 `A-card.json`。核对收到文件的 `card.fingerprint` 与对端屏幕上的完整指纹。设备资料目录与 `lan-local.json` 留在各自电脑上。脚本会比较双方执行文件的 SHA-256。两端在准备命令加上 `--setup "原安装包路径"` 可将安装包摘要也写入并核对。

## 跑三轮对照

乙先执行接收命令。

~~~powershell
python windows_lan.py receive --work D:\LinkDeskQA\B --peer-card D:\LinkDeskQA\B\A-card.json --raw-port 48329
~~~

乙显示“等待 TCP 基线”后，甲执行发送命令。

~~~powershell
python windows_lan.py send --work D:\LinkDeskQA\A --peer-card D:\LinkDeskQA\A\B-card.json --raw-port 48329
~~~

默认每轮使用同一份 2 GiB 文件，连续测三轮。甲保留源文件，乙保留三份经 SHA-256 核验的应用收件。甲工作盘预留至少 2 GiB 加 64 MiB，乙预留至少 6 GiB 加 64 MiB。更换方向时互换角色命令，并在新的接收端开放指定的基线端口。两端可同时指定 `--size-mib 16 --runs 1` 进行快速检查。

Windows 的专用网络策略需要允许对端访问两台设备的应用 TCP 端口，乙还需允许甲访问接收脚本的 TCP 48329。端口已占用时，调整对应参数。脚本保持系统防火墙配置不变。

## 读取结果

每次启动角色命令都会生成独立的 `run-*` 目录，并在终端打印其路径。两端各保留一份 `report.json`。甲报告每轮的消息编号、实际直连路径、最终回执、文件摘要、吞吐和两端工作集。乙报告实际收件路径、长度及独立计算的 SHA-256。核对两端相同消息编号的摘要，记录两台机器的 CPU、网卡协商速率、SSD、Windows 版本及缓存条件。

- `medianAppMiBps` 是三轮应用吞吐中位数。应用计时从提交发送开始，到发送端取得接收方的最终回执为止。
- `medianRawMiBps` 是同一份源文件走相同网卡、写入同一接收盘的 TCP 吞吐中位数。基线在目标文件刷盘后结束计时。每轮先跑基线，再跑应用，两者均使用系统文件缓存。
- `fractionOfRaw` 是上述两个中位数之比，方案目标为 0.60。每轮 `originMemory.extraMiB`、`receiverMemory.extraMiB` 按 50 ms 间隔采样，用本轮峰值工作集减去发送前的空闲工作集，目标各为 64 MiB 以内。
- `complete` 为 `true` 表示整组运行结束。运行中断时，已完成轮次的 JSON 和收件保留在本轮目录。下一次角色命令使用新目录。
