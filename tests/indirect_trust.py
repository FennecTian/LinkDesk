"""用实际发行程序验证 A—B—C 的身份卡交换、原投递恢复以及新发现设备的自动信任。"""
import argparse
import json
import os
from contextlib import ExitStack
from pathlib import Path
import tempfile

from windows_e2e import Node, eventually, pair, receipt_file


def device(local, peer):
    return next((d for d in local.state()["devices"] if d["id"] == peer.identity), {})


def incoming(local, peer):
    return next((r for r in local.state()["indirectTrustRequests"] if r["peerId"] == peer.identity), {})


def topology(start, members):
    start.command("probe")
    eventually("成员已确认", lambda: f"{members} 台已确认" in start.state()["probeStatus"], 55)


def verify(exe, root):
    if os.name != "nt":
        credential = root / "test.passphrase"
        credential.touch(mode=0o600)
        credential.write_text(os.urandom(32).hex())
        os.environ["LINKDESK_PASSPHRASE_FILE"] = str(credential)
    with ExitStack() as cleanup:
        def start(name):
            node = Node(str(exe), root, name)
            cleanup.callback(node.stop)
            return node

        a, b, c = (start(name) for name in ("A", "B", "C"))
        pair(a, b)
        pair(b, c)
        b.command("saveLocal", relay=True, forwardAny=True)
        topology(a, 3)
        assert device(a, c)["canRequestIndirectTrust"] and not device(a, c)["trusted"]
        assert not c.state()["local"]["allowIndirectTrust"] and not c.state()["local"]["trustAllIndirect"]
        c.command("saveLocal", allowIndirectTrust="yes", expect_error=True)
        payload = root / "via-relay.bin"
        payload.write_bytes(bytes(range(251)) * 8192)
        message = a.send([c], files=[payload])
        eventually("原任务等待身份", lambda: a.delivery(message, c).get("needsIdentityTrust"))

        a.command("requestIndirectTrust", id=c.identity)
        first = eventually("默认逐条询问", lambda: incoming(c, a))
        assert first["fingerprint"] == a.state()["local"]["fingerprint"]
        c.command("answerIndirectTrust", id=first["requestId"], allow="yes", expect_error=True)
        c.command("answerIndirectTrust", id=first["requestId"], allow=False)
        eventually("请求被拒绝", lambda: device(a, c)["indirectTrust"].get("code") == "declined")
        assert not device(c, a)["trusted"] and not device(a, c)["trusted"]

        c.command("saveLocal", allowIndirectTrust=True)
        a.command("requestIndirectTrust", id=c.identity)
        eventually("收到对方授权提供的卡", lambda: device(a, c)["trusted"])
        request = eventually("反向信任仍由用户决定", lambda: incoming(c, a))
        assert not device(c, a)["trusted"]
        c.command("answerIndirectTrust", id=request["requestId"], allow=True)
        eventually("双方固定终端公钥", lambda: device(c, a)["trusted"] and device(a, c)["trusted"])
        offer = eventually("信任后原任务继续，附件仍需审批", lambda: c.state()["requests"])[0]
        c.command("accept", id=offer["id"], peer=a.identity, allow=True)
        ack = a.delivered(message, c)
        assert ack["path"] == [a.identity, b.identity, c.identity] and not b.message(message)
        digest = receipt_file(c, message, payload)
        for local, remote in ((a, c), (c, a)):
            entry = device(local, remote)
            assert not entry["direct"] and not entry["endpoints"]
            assert [r["id"] for r in local.state()["channels"]] == [b.identity]
        c.stop()
        c.start()
        assert device(c, a)["trusted"] and c.state()["local"]["allowIndirectTrust"]
        assert not c.state()["local"]["trustAllIndirect"]
        assert receipt_file(c, message, payload) == digest

        # D 已在图中时开启自动信任，E 在开启后才加入。两者分别签名授权提供自己的卡。
        d = start("D")
        d.command("saveLocal", allowIndirectTrust=True)
        pair(b, d)
        topology(c, 4)
        assert not device(c, d)["trusted"]
        c.command("saveLocal", trustAllIndirect=True)
        eventually("已有设备自动信任", lambda: device(c, d)["trusted"])
        e = start("E")
        e.command("saveLocal", allowIndirectTrust=True)
        pair(b, e)
        topology(c, 5)
        eventually("新发现设备自动信任", lambda: device(c, e)["trusted"])
        assert not device(c, e)["direct"] and not device(c, d)["direct"]
        c.command("removeDevice", id=d.identity)
        c.stop()
        c.start()
        eventually("重新连接中继", lambda: c.online(b))
        topology(c, 5)
        state = c.state()
        assert sum(bool(row["online"]) for row in state["devices"]) == 5
        assert any({edge["from"], edge["to"]} == {b.identity, d.identity} for edge in state["edges"])
        removed = device(c, d)
        assert removed["online"] and removed["forgotten"] and not removed["canRequestIndirectTrust"]
        assert not removed["direct"] and not removed["trusted"] and not removed.get("autoAccept")
        c.command("requestIndirectTrust", id=d.identity, expect_error=True)
        assert not incoming(c, d)
        assert c.state()["local"]["trustAllIndirect"] and device(c, e)["trusted"]
        return {"sha256": digest, "bytes": payload.stat().st_size, "delivery": ack["code"],
                "route": ack["path"], "originalMessage": message, "channelsAtC": len(c.state()["channels"])}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="linkdesk-indirect-") as directory:
        print(json.dumps(verify(args.executable.resolve(), Path(directory)), indent=2))
