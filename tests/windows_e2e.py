"""Windows 首版多进程验收。所有身份、证书、数据库和文件均位于新建的临时目录。"""
import argparse
import hashlib
import json
from pathlib import Path
import queue
import socket
import subprocess
import tempfile
import threading
import time


def eventually(label, predicate, timeout=35):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(0.15)
    raise AssertionError(f"{label} within {timeout}s")


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Node:
    def native_path(self, path):
        return str(path)

    def __init__(self, exe, root, name, *, bind="127.0.0.1", port=None, profile=None):
        self.exe, self.root, self.name = exe, profile if profile is not None else root / name, name
        self.bind = bind
        self.port = free_port() if port is None else port
        self.process = None
        self.sequence = 0
        self.identity = self.card = None
        self.start()

    def start(self):
        self.responses = queue.Queue()
        self.errlog = open(self.root.parent / (self.name + ".log"), "ab")
        self.process = subprocess.Popen(
            [self.exe, "--headless", "--stdio", "--profile", self.native_path(self.root), "--bind", self.bind,
             "--port", str(self.port), "--name", self.name],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.errlog,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        responses, pipe = self.responses, self.process.stdout

        def read():
            try:
                for line in pipe:
                    responses.put(line)
            finally:
                responses.put(None)

        threading.Thread(target=read, daemon=True).start()
        local = self.state()["local"]
        expected_port = self.port if local["listen"] else 0
        assert local["actualPort"] == expected_port, local["listenStatus"]
        assert self.identity in (None, local["id"]), "identity changed on restart"
        self.identity, self.card = local["id"], local["identityCard"]

    def command(self, action, *, expect_error=False, **args):
        self.sequence += 1
        request = dict(id=self.sequence, action=action, args=args)
        self.process.stdin.write(json.dumps(request, ensure_ascii=True).encode() + b"\n")
        self.process.stdin.flush()
        try:
            line = self.responses.get(timeout=25)
        except queue.Empty as exc:
            raise AssertionError(f"{self.name}.{action} did not respond") from exc
        if line is None:
            log = (self.root.parent / (self.name + ".log")).read_bytes().decode("utf-8", errors="replace")
            raise RuntimeError(f"{self.name} exited during {action}, code={self.process.poll()}, stderr={log[-1400:]}")
        row = json.loads(line)
        assert row["id"] == self.sequence, row
        if expect_error:
            assert row.get("error"), f"{action} accepted an invalid request"
            return row["error"]
        assert not row.get("error"), f"{self.name}.{action}: {row.get('error')}"
        return row.get("result")

    def state(self):
        return self.command("state")

    def stop(self, crash=False):
        p = self.process
        if not p:
            return
        try:
            if p.poll() is None:
                if crash:
                    p.kill()
                else:
                    p.stdin.write(b'{"id":0,"action":"quit","args":{}}\n')
                    p.stdin.flush()
                p.wait(timeout=5)
        except (OSError,subprocess.TimeoutExpired):
            pass
        finally:
            if p.poll() is None:
                p.kill()
                p.wait()
            try:
                p.stdin.close()
            except OSError:
                pass
            p.stdout.close()
            self.errlog.close()
            self.process = None

    def send(self, peers, text="", files=()):
        before = {m["id"] for m in self.state()["messages"]}
        self.command("sendDraft", recipients=[p.identity for p in peers], text=text, files=list(map(self.native_path, files)))
        return next(m["id"] for m in self.state()["messages"] if m["id"] not in before and m["outgoing"])

    def message(self, msg):
        return next((m for m in self.state()["messages"] if m["id"] == msg), {})

    def delivery(self, msg, peer):
        return next((r for r in self.message(msg).get("deliveries", []) if r["peer"] == peer.identity), {})

    def delivered(self, msg, peer, timeout=35):
        def get():
            row = self.delivery(msg, peer)
            if row.get("code") == "failed":
                raise AssertionError(f"{self.name}->{peer.name}: {row}")
            return row if row.get("code") == "delivered" else None
        return eventually(f"{self.name}->{peer.name} final receipt", get, timeout)

    def configure(self, peer, **policy):
        self.command("saveChannel", id=peer.identity, policy=policy)

    def online(self, peer):
        return any(c["id"] == peer.identity and c["online"] for c in self.state()["channels"])


def pair(a, b, direct=True):
    for local, remote in ((a, b), (b, a)):
        local.command("addChannel", card=remote.card, direct=direct, host="127.0.0.1", port=remote.port)
    if direct:
        a.command("connectChannel", id=b.identity)
        eventually(f"{a.name}<->{b.name} TLS channel", lambda: a.online(b) and b.online(a))


def receipt_file(receiver, msg, source):
    item = receiver.message(msg)["items"][0]
    assert item["ready"] and item["size"] == source.stat().st_size
    sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
    actual = Path(item["path"])
    assert actual.is_file() and sha(actual) == sha(source)
    return sha(actual)


def acceptance(exe, root, record, nodes):
    def node(name):
        n = Node(exe, root, name)
        nodes.append(n)
        return n

    def probe(n, members):
        n.command("probe")
        text = f"{members} 台已确认"
        status = eventually(f"{n.name} topology of {members}",
                            lambda: (s if text in (s := n.state()["probeStatus"]) else None), 50)
        record("topology", node=n.name, status=status)

    a, b = node("A"), node("B")
    wrong = json.loads(b.card)
    wrong["fingerprint"] = "0" * 64
    why = a.command("addChannel", expect_error=True, card=json.dumps(wrong), direct=True)
    assert not a.state()["channels"]
    record("wrong fingerprint", error=why)

    a.command("pairAddress", host="127.0.0.1", port=b.port)
    request = eventually("first-contact prompt", lambda: b.state()["pairRequests"])[0]
    assert request["peerId"] == a.identity and request["method"] == "address"
    b.command("answerPair", id=request["id"], allow=True)
    eventually("paired by address", lambda: a.online(b) and b.online(a))
    assert all("两个方向" in p.state()["local"]["pairStatus"] for p in (a, b))
    record("address pairing with approved reverse connection", both_directions=True)
    source = root / "direct.bin"
    source.write_bytes(bytes(range(251)) * 1800)
    text = "双向传输 · A → B"
    msg = a.send([b], text, [source])
    req = eventually("attachment approval", lambda: b.state()["requests"])
    b.command("accept", id=req[0]["id"], peer=a.identity, allow=True)
    direct = a.delivered(msg, b)
    assert direct["path"] == [a.identity, b.identity]
    assert b.message(msg)["text"] == text
    back = b.send([a], "B → A")
    b.delivered(back, a)
    assert a.message(back)["text"] == "B → A"
    record("direct", source_sha256=receipt_file(b, msg, source), route=direct["path"], reverse_receipt=True)

    # B 关闭监听并重启，A 禁止日常拨号。获准的 A → B 内容沿 B 拨入的连接反向送达。
    a.configure(b, dial=False)
    b.command("saveLocal", listen=False)
    b.stop()
    b.start()
    b.command("connectChannel", id=a.identity)
    eventually("B dialed A after restart", lambda: b.online(a) and a.online(b))
    a.configure(b, allowSend=False)
    denied = a.send([b], "方向控制")
    eventually("direction restriction", lambda: "方向" in a.delivery(denied, b).get("detail", ""), 20)
    assert not b.message(denied)
    a.configure(b, allowSend=True)
    a.delivered(denied, b)
    b.command("saveLocal", listen=True)
    a.configure(b, dial=True)
    record("direction and reverse session", pending_then_delivered=True)

    # 将方向速率调小以便在已确认前缀处终止两个进程。
    b.command("setAutoAccept", id=a.identity, allow=True)
    a.configure(b, sendRateKiB=512)
    big = root / "resume.bin"
    big.write_bytes(bytes(range(251)) * 17000)
    b.configure(a, receiveLimitByKindMiB={"file": 1})
    msg = a.send([b], files=[big])
    eventually("per-file receiving limit",lambda: "上限" in a.delivery(msg,b).get("detail",""))
    assert a.delivery(msg,b)["confirmedBytes"] == 0 and not b.message(msg)
    record("size conflict", accepted_bytes=0, rejected_size=big.stat().st_size, limit_mib=1)
    b.configure(a, receiveLimitByKindMiB={})
    offset = eventually("nonzero durable prefix", lambda: a.delivery(msg,b).get("confirmedBytes", 0))
    assert offset < big.stat().st_size
    b.stop(crash=True)
    a.stop(crash=True)
    a.start()
    b.start()
    a.configure(b, sendRateKiB=0)
    a.delivered(msg,b,50)
    assert sum(m["id"] == msg for m in b.state()["messages"]) == 1
    record("restart during transfer", message=msg, prefix=offset, size=big.stat().st_size,
           source_sha256=receipt_file(b,msg,big))

    c = node("C")
    pair(b,c)
    probe(a,3)
    assert not any(p["id"] == c.identity for p in a.state()["channels"])
    pair(a,c,direct=False)
    grants = [{"from": a.identity,"to": c.identity}, {"from": c.identity,"to": a.identity}]
    b.command("saveLocal", relay=True, forwardAllow=grants)
    c.command("setAutoAccept", id=a.identity, allow=True)
    probe(a,3)
    msg = a.send([c], files=[source])
    via = a.delivered(msg,c)
    assert via["path"] == [a.identity,b.identity,c.identity]
    assert not b.message(msg)
    record("online relay", route=via["path"], source_sha256=receipt_file(c,msg,source))

    # A、C 仅在有业务时向 B 拨号。C 错过一次整轮探测后，仍可沿原通道给 B 送件。
    for spoke in (a,c):
        spoke.configure(b, strategy="demand", dial=True)
        b.configure(spoke, strategy="demand", dial=False)
    c.command("saveLocal", listen=False)
    c.stop()
    probe(a,2)
    b.command("setAutoAccept", id=c.identity, allow=True)
    c.start()
    late = c.send([b], files=[source])
    late_ack = c.delivered(late,b)
    assert late_ack["path"] == [c.identity,b.identity]
    record("demand dial after missed map", route=late_ack["path"], source_sha256=receipt_file(b,late,source))
    c.command("saveLocal", listen=True)
    for spoke in (a,c):
        spoke.configure(b, strategy="keep")
        b.configure(spoke, strategy="keep", dial=True)
    probe(a,3)

    d = node("D")
    pair(a,d)
    pair(d,c)
    d.command("saveLocal",relay=True,forwardAllow=grants)
    a.command("saveRoute", id=c.identity, preferred=[[b.identity],[d.identity]], required=[])
    probe(a,4)
    preferred=a.send([c],"首选路径")
    assert a.delivered(preferred,c)["path"] == [a.identity,b.identity,c.identity]
    b.stop(crash=True)
    probe(a,3)
    group=a.send([b,c],"群发与备用路径")
    alternate=a.delivered(group,c)
    assert alternate["path"] == [a.identity,d.identity,c.identity]
    assert a.delivery(group,b)["code"] != "delivered"
    b.start()
    a.delivered(group,b,60)
    assert len(a.message(group)["deliveries"]) == 2
    assert all(n.message(group)["text"]=="群发与备用路径" for n in (b,c))
    record("group and fallback", route=alternate["path"], delivered_after_restart=True)

    # 删除通道后重启，保留历史与对端已固定身份。
    a.command("removeChannel",id=b.identity)
    a.stop()
    a.start()
    assert not any(p["id"]==b.identity for p in a.state()["channels"])
    assert a.delivery(group,b)["code"]=="delivered"
    record("remove and restart", old_receipt_preserved=True)

    # 两个独立进程中模拟没有入站端口映射的客户端。回复和文件均须沿客户端重建的连接送达。
    private, public = node("Private"), node("Public")
    private.command("saveLocal", networkHost="127.0.0.1", networkPort=free_port())
    public.command("saveLocal", pairMode="auto")
    private.command("pairAddress", host="127.0.0.1", port=public.port)
    eventually("pair using the initiator after a failed callback", lambda: private.online(public) and public.online(private))
    assert all("通过发起方" in p.state()["local"]["pairStatus"] for p in (private, public))
    private.command("setAutoAccept", id=public.identity, allow=True)
    msg = public.send([private], files=[source])
    public.delivered(msg, private)
    reply = private.send([public], "反向不可达时的回执")
    private.delivered(reply, public)
    record("address pairing without an inbound port mapping", reply_received=True, sha256=receipt_file(private, msg, source))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    exe = args.executable.resolve(strict=True)
    results, nodes = [], []

    def record(scenario, **metrics):
        row = dict(scenario=scenario, **metrics)
        results.append(row)
        print(json.dumps(row, ensure_ascii=False), flush=True)

    with tempfile.TemporaryDirectory(prefix="sync-phase1-") as folder:
        try:
            acceptance(str(exe), Path(folder), record, nodes)
        except Exception:
            for n in nodes:
                if n.process and n.process.poll() is None:
                    s=n.state()
                    peers=[(p["name"],p["online"],p.get("status","")) for p in s["channels"]]
                    last=[(m["id"],[(d["code"],d["detail"]) for d in m["deliveries"]]) for m in s["messages"][-3:]]
                    print(n.name, s["probeStatus"], peers, last, flush=True)
            raise
        finally:
            for n in nodes:
                n.stop()
    if args.report:
        args.report.write_text(json.dumps(results, ensure_ascii=False, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
