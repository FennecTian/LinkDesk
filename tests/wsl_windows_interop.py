"""在 WSL2 验证 Linux 与已发布 Windows 程序的配对、设备图标、双向附件和断点恢复。"""
import argparse
from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path
import secrets
import subprocess
import tempfile

from windows_e2e import Node, eventually, free_port


def wslpath(mode, path):
    return subprocess.check_output(["wslpath", mode, str(path)], text=True).rstrip("\n")


class WindowsNode(Node):
    def native_path(self, path):
        return wslpath("-w", path)


def check_file(sender, receiver, message, original):
    ack = sender.delivered(message, receiver, timeout=60)
    assert ack["path"] == [sender.identity, receiver.identity]
    assert ack["confirmedBytes"] == original.stat().st_size
    items = receiver.message(message)["items"]
    assert len(items) == 1 and items[0]["ready"]
    path = items[0]["path"]
    saved = Path(wslpath("-u", path) if isinstance(receiver, WindowsNode) else path)
    expected = hashlib.sha256(original.read_bytes()).hexdigest()
    received = hashlib.sha256(saved.read_bytes()).hexdigest()
    assert received == expected
    state = receiver.state()
    inbox = state["local"]["inbox"]
    inbox = Path(wslpath("-u", inbox) if isinstance(receiver, WindowsNode) else inbox)
    published = [path for path in inbox.rglob("*") if path.is_file()]
    copies = sum(m["id"] == message for m in state["messages"])
    assert copies == 1 and published == [saved], (copies, published)
    return dict(bytes=saved.stat().st_size, sha256=expected, receivedSha256=received,
                confirmedBytes=ack["confirmedBytes"], receipt=ack["code"], publishedFiles=len(published),
                messageCopies=copies)


def programs_version(executable):
    output = subprocess.check_output([executable, "--headless", "--version"], text=True, timeout=30)
    name, version = output.strip().split()
    assert name == "LinkDesk", output
    return version


def resumed_payload(log, start, item, peer, sending):
    # 仅核对本轮重启后的 stderr。消息可以包含多个附件，性能计数以单项编号和对端 UUID 为键。
    phase, field = ("send-window", "bytesSent") if sending else ("receive-checkpoints", "bytes")
    with log.open("rb") as stream:
        stream.seek(start)
        rows = [json.loads(line.removeprefix(b"LINKDESK_PERF ")) for line in stream
                if line.startswith(b"LINKDESK_PERF ")]
    samples = [r[field] for r in rows if r.get("phase") == phase and r.get("item") == item
               and r.get("peer") == peer]
    assert len(samples) == 1, (phase, item, peer, samples)
    return {"phase": phase, "item": item, "peer": peer, "payloadBytes": samples[0]}


def pair_by_address(windows, linux, single_address=False):
    args = {"address": f"{linux.bind}:{linux.port}"} if single_address else {"host": linux.bind, "port": linux.port}
    windows.command("pairAddress", **args)
    request = eventually("Linux 收到按地址配对申请", lambda: linux.state()["pairRequests"])[0]
    assert request["method"] == "address" and request["peerId"] == windows.identity
    assert request["fingerprint"] == windows.state()["local"]["fingerprint"]
    linux.command("answerPair", id=request["id"], allow=True)
    eventually("Windows 发起的跨系统 TLS", lambda: windows.online(linux) and linux.online(windows))
    return dict(method=request["method"], approvedFingerprint=True,
                linux=linux.state()["local"]["pairStatus"], windows=windows.state()["local"]["pairStatus"])


def row(state, device_id, section):
    return next((d for d in state[section] if d["id"] == device_id), {})


def check_path_selection_and_offline_delete(windows, linux):
    def paths():
        return row(windows.state(), linux.identity, "channels")["paths"]

    good, = paths()
    good_id = good["channelId"]
    windows.command("saveChannelPath", id=linux.identity, channelId=good_id, policy={"sendRateKiB": 1})
    windows.command("addChannelPath", id=linux.identity, name="offline",
                    remoteHost=linux.bind, remotePort=free_port())
    bad = next(p for p in paths() if p["name"] == "offline")
    windows.command("selectChannelPath", id=linux.identity, channelId=bad["channelId"])
    assert next(p for p in paths() if p["selected"])["channelId"] == bad["channelId"]
    windows.command("testAllChannelSpeeds", id=linux.identity)

    def winner():
        rows = paths()
        live = next(p for p in rows if p["channelId"] == good_id)
        dead = next(p for p in rows if p["channelId"] == bad["channelId"])
        return live if live["selected"] and live["speedStatus"] == "success" and dead["speedStatus"] == "failed" else None

    measured = eventually("实测可用通道优于离线通道", winner, 60)
    assert measured["speedBps"] > 1024 and measured["policy"]["sendRateKiB"] == 1, measured
    windows.configure(linux, sendRateKiB=0)
    eventually("选中通道恢复 TLS", lambda: windows.online(linux))
    linux.stop()
    eventually("对端离线", lambda: not windows.online(linux))
    deleted = windows.send([linux], text="cancelled while offline")
    windows.command("cancel", id=deleted, peer=linux.identity)
    windows.command("forceDeleteMessage", id=deleted, sender=windows.identity)
    assert not any(m["id"] == deleted for m in windows.state()["messages"])
    retained = {m["id"] for m in windows.state()["messages"]}
    assert retained
    linux.start()
    windows.command("connectChannel", id=linux.identity)
    marker = windows.send([linux], text="selected path works after reconnect")
    windows.delivered(marker, linux)
    assert not any(m["id"] == deleted for m in linux.state()["messages"])
    received = [Path(i["path"]) for m in linux.state()["messages"] if not m["outgoing"]
                for i in m["items"] if i.get("path")]
    assert received and all(p.is_file() for p in received)
    linux.command("forceClearHistory")
    linux.stop()
    linux.start()
    assert not linux.state()["messages"] and all(p.is_file() for p in received)
    return dict(measuredBps=measured["speedBps"], configuredKiBps=1,
                offlinePathFailed=True, deliveredAfterSwitch=True, forceDeletedId=deleted,
                clearSurvivedRestart=True, receivedFilesRetained=len(received))


def icons(local, peer, platform):
    def announced():
        state = local.state()
        return all(row(state, peer.identity, name).get("platform") == platform for name in ("devices", "channels"))
    eventually("签名的平台信息出现在设备和通道列表中", announced)
    # 自定义图是本地备注。两个页面采用同一份图标，对端没有本机为它选的图片。
    source = Path(__file__).resolve().parents[1] / "ui/assets/LinkDesk.ico"
    local.command("setDeviceIcon", id=peer.identity, source=local.native_path(source))
    state = local.state()
    icon = row(state, peer.identity, "devices")["customIcon"]
    assert icon.startswith("file:///") and icon.endswith(".png")
    assert row(state, peer.identity, "channels")["customIcon"] == icon
    assert not row(peer.state(), peer.identity, "devices")["customIcon"]
    return icon


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("linux", type=Path)
    parser.add_argument("windows", type=Path)
    parser.add_argument("--linux-address", required=True, help="Windows 可达的 WSL 网卡 IP")
    parser.add_argument("--windows-work", required=True, type=Path, help="Windows 磁盘在 WSL 中的挂载目录")
    parser.add_argument("--expect-version", help="指定时，两端程序的实际版本都必须与此版本一致")
    args = parser.parse_args()
    for name in ("DISPLAY", "WAYLAND_DISPLAY", "DBUS_SESSION_BUS_ADDRESS", "QT_QPA_PLATFORM"):
        os.environ.pop(name, None)
    versions = {name: programs_version(path.resolve(strict=True))
                for name, path in (("linux", args.linux), ("windows", args.windows))}
    if args.expect_version:
        assert all(version == args.expect_version for version in versions.values()), versions
    common_version = min(tuple(map(int, v.split("."))) for v in versions.values())
    with ExitStack() as cleanup:
        linux_dir = Path(cleanup.enter_context(tempfile.TemporaryDirectory(prefix="linkdesk-linux-")))
        win_dir = Path(cleanup.enter_context(tempfile.TemporaryDirectory(dir=args.windows_work.resolve())))
        credential = linux_dir / "passphrase"
        credential.write_bytes(secrets.token_bytes(32).hex().encode())
        credential.chmod(0o600)
        os.environ["LINKDESK_PASSPHRASE_FILE"] = str(credential)
        os.environ["LINKDESK_PERF_TRACE"] = "1"
        linux = Node(str(args.linux.resolve(strict=True)), linux_dir, "Linux", bind=args.linux_address)
        cleanup.callback(linux.stop)
        windows = WindowsNode(str(args.windows.resolve(strict=True)), win_dir, "Windows")
        cleanup.callback(windows.stop)
        # NAT 环境由 Windows 拨入 WSL。两个方向的文件都通过这条已配对的 TLS 会话。
        report = {"versions": versions}
        if common_version >= (1, 0, 7):
            report["pairing"] = pair_by_address(windows, linux, common_version >= (1, 1, 0))
        else:
            linux.command("addChannel", card=windows.card, direct=True, host="127.0.0.1", port=windows.port)
            windows.command("addChannel", card=linux.card, direct=True, host=args.linux_address, port=linux.port)
            windows.command("connectChannel", id=linux.identity)
            eventually("跨系统 TLS", lambda: windows.online(linux) and linux.online(windows))
        linux.configure(windows, dial=False)
        if common_version >= (1, 0, 9):
            linux_icon = icons(linux, windows, "windows")
            icons(windows, linux, "linux")
            report["icons"] = {"platformsObserved": ["linux", "windows"],
                               "privateOverridesConsistentInDevicesAndChannels": True}
        for a, b in ((windows, linux), (linux, windows)):
            a.command("setAutoAccept", id=b.identity, allow=True)
        source = linux_dir / "Linux 文件 #1.bin"
        source.write_bytes(bytes(range(251)) * 8000)
        payload = win_dir / "Windows 文件 %2.bin"
        payload.write_bytes(bytes(range(253)) * 22000)
        # 同一 Linux 进程先作为发送方、再作为接收方。每次等到对端确认初段后强行终止，
        # 然后打开原有资料，核对同一笔消息的最终回执和唯一落盘副本。
        for direction, sender, receiver, file in (
            ("linuxToWindows", linux, windows, source), ("windowsToLinux", windows, linux, payload)
        ):
            sender.configure(receiver, sendRateKiB=512)
            msg = sender.send([receiver], files=[file])
            prefix = eventually("已收到非零前缀回执", lambda: sender.delivery(msg, receiver).get("confirmedBytes", 0))
            assert 0 < prefix < file.stat().st_size
            item = sender.message(msg)["items"][0]["id"]
            log = Path(linux.errlog.name)
            linux.stop(crash=True)
            trace_start = log.stat().st_size
            linux.start()
            sender.configure(receiver, sendRateKiB=0)
            windows.command("connectChannel", id=linux.identity)
            result = check_file(sender, receiver, msg, file)
            trace = resumed_payload(log, trace_start, item, windows.identity, sender is linux)
            # 终止前可能再提交一批。剩余发送或写盘字节必须落在已确认前缀之后。
            assert 0 < trace["payloadBytes"] <= result["bytes"] - prefix, (result, prefix, trace)
            report[direction] = dict(result, prefixBeforeRestart=prefix, resumedLinuxProcess=trace)
        if common_version >= (1, 0, 9):
            state = linux.state()
            assert all(row(state, windows.identity, name)["customIcon"] == linux_icon for name in ("devices", "channels"))
            report["icons"]["linuxOverrideSurvivedRestart"] = True
        if common_version >= (1, 1, 0):
            report["channelSelectionAndDeletion"] = check_path_selection_and_offline_delete(windows, linux)
        print(json.dumps(report, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
