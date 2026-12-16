"""验证两台仅出站的 Windows 实例分别按需拨入同一工作站。所有文件都在临时目录。"""
import argparse
import json
import tempfile
import time
from pathlib import Path

from windows_e2e import Node, eventually, pair


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="LinkDesk-demand-") as folder:
        root = Path(folder)
        nodes = []
        try:
            for name in ("A", "B", "C"):
                nodes.append(Node(str(args.executable.resolve()), root, name))
            a, b, c = nodes
            pair(a, b)
            pair(c, b)
            for leaf in (a, c):
                leaf.command("saveLocal", listen=False)
                leaf.configure(b, strategy="demand", dial=True)
                b.configure(leaf, strategy="demand", dial=False)
            # 重开资料让两条旧 TCP 都结束。B 无法独立拨入任何叶节点。
            for peer in (c, a, b):
                peer.stop()
            b.start()
            a.start()
            assert not a.online(b)
            a.command("probe")
            eventually("A/B confirmed", lambda: "2 台已确认" in a.state()["probeStatus"])
            eventually("probe released", lambda: not a.online(b) and not b.online(a), 30)
            a.stop()
            c.start()
            blob = root / "on-demand.bin"
            blob.write_bytes(bytes(range(256)) * 2048)
            b.command("setAutoAccept", id=c.identity, allow=True)
            msg = c.send([b], files=[blob])
            receipt = c.delivered(msg, b)
            assert b.message(msg)["items"][0]["ready"]
            target = Path(b.message(msg)["items"][0]["path"])
            assert target.read_bytes() == blob.read_bytes()
            def current_round():
                state=b.state()
                online={d["id"] for d in state["devices"] if d["online"]}
                return online=={b.identity,c.identity} and "2 台已确认" in state["probeStatus"]
            eventually("B/C confirmed", current_round, 30)
            eventually("business released", lambda: not c.online(b) and not b.online(c), 35)
            # 正常空闲释放之后不应自动启动下一轮探测。
            time.sleep(2.0)
            assert not c.online(b)
            b.command("blockChannel", id=c.identity, blocked=True)
            rejected = c.send([b], "封禁后的来件")
            time.sleep(4)
            assert not b.message(rejected)
            evidence = dict(round_a=[a.identity, b.identity], round_b=[b.identity, c.identity],
                            final_receipt=receipt["code"], path=receipt["path"], message_id=msg,
                            idle_released=True, blocked_delivery=False)
            print(json.dumps(evidence, ensure_ascii=False))
            if args.report:
                args.report.write_text(json.dumps(evidence, indent=2), encoding="utf-8")
        finally:
            for n in reversed(nodes):
                n.stop()


if __name__ == "__main__":
    main()
