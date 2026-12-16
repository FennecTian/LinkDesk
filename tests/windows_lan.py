"""用两台 Windows 的已安装 LinkDesk 与同路径的原始 TCP 传输测量吞吐和工作集。"""
import argparse
import contextlib
import ipaddress
import json
import os
from pathlib import Path
import platform
import shutil
import socket
import statistics
import struct
import threading
import time
from types import SimpleNamespace
import uuid

from windows_benchmark import MIB, sha256, unique_output, working_set, write_source
from windows_e2e import Node, eventually


def require(test, detail):
    if not test:
        raise ValueError(detail)


def save(path, record):
    temp = path.with_suffix(".tmp")
    temp.write_text(json.dumps(record, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    temp.replace(path)


def load(path):
    return json.loads(path.read_text(encoding="utf-8"))


@contextlib.contextmanager
def local_node(config):
    profile = Path(config["profile"])
    profile.parent.mkdir(parents=True, exist_ok=True)
    node = Node(config["exe"], profile.parent, config["name"], bind=config["bind"],
                port=config["port"], profile=profile)
    try:
        yield node
    finally:
        node.stop()


def prepare(args):
    address = ipaddress.ip_address(args.bind)
    require(not address.is_unspecified and not address.is_multicast, "请填本机网卡的具体 IP")
    require(0 < args.port <= 65535, "应用端口超出范围")
    args.work.mkdir(parents=True, exist_ok=True)
    require(not (args.work / "lan-local.json").exists(), "此工作目录已完成 prepare，可直接运行 send 或 receive")
    require(not args.profile.exists() or not any(args.profile.iterdir()), "请指定新的验收资料目录，以隔离日常通道和历史")
    exe = args.exe.resolve(strict=True)
    config = dict(bind=str(address), port=args.port, exe=str(exe), exeSha256=sha256(exe),
                  installerSha256=sha256(args.setup) if args.setup else None,
                  name="LAN-" + uuid.uuid4().hex[:8], profile=str(args.profile.resolve()))
    with local_node(config) as node:
        card = json.loads(node.card)
        config["id"] = node.identity
        save(args.work / "lan-card.json", {"card": card, "exeSha256": config["exeSha256"],
                                         "installerSha256": config["installerSha256"]})
        save(args.work / "lan-local.json", config)
        print("身份卡", (args.work / "lan-card.json").resolve(), "\n完整指纹", card["fingerprint"])


def receive_exact(connection, size):
    data = bytearray()
    while len(data) < size:
        part = connection.recv(size - len(data))
        if not part:
            raise ConnectionError("基线连接提前关闭")
        data.extend(part)
    return bytes(data)


def send_record(connection, record):
    data = json.dumps(record, ensure_ascii=True).encode()
    require(len(data) <= 8192, "测试记录过长")
    connection.sendall(struct.pack("!I", len(data)) + data)


def read_record(connection):
    size, = struct.unpack("!I", receive_exact(connection, 4))
    require(0 < size <= 8192, "无效的测试记录长度")
    return json.loads(receive_exact(connection, size))


@contextlib.contextmanager
def sample(process):
    idle = working_set(process)
    peak = [idle]
    stopped = threading.Event()

    def measure():
        while not stopped.wait(.05):
            peak[0] = max(peak[0], working_set(process))

    task = threading.Thread(target=measure)
    result = {"idleMiB": round(idle / MIB, 2)}
    task.start()
    try:
        yield result
    finally:
        stopped.set()
        task.join()
        result["extraMiB"] = round((peak[0] - idle) / MIB, 2)


def send_runs(conn, node, peer, args, directory, report):
    source = directory / "payload.bin"
    size = args.size_mib * MIB
    write_source(source, size)
    digest = sha256(source)
    ticket = uuid.uuid4().hex
    warm = node.send([peer], "LinkDesk LAN " + ticket)
    node.delivered(warm, peer, timeout=args.timeout)
    # 用已经签收的 TLS 文本把基线会话和双方核对过的 LinkDesk 身份关联起来。
    send_record(conn, dict(warm=warm, ticket=ticket, size=size, runs=args.runs, sha256=digest))
    require(read_record(conn) == {"ready": True}, "接收端未准备好")
    for number in range(1, args.runs + 1):
        start = time.perf_counter()
        with source.open("rb") as src:
            while block := src.read(MIB):
                conn.sendall(block)
        require(read_record(conn) == {"saved": number}, "原始 TCP 落盘确认不匹配")
        raw_seconds = time.perf_counter() - start
        require(read_record(conn) == {"rawSha256": digest}, "原始 TCP 摘要不一致")
        with sample(node.process) as origin_memory:
            start = time.perf_counter()
            msg = node.send([peer], files=[source])
            ack = node.delivered(msg, peer, timeout=args.timeout)
            seconds = time.perf_counter() - start
        require(ack["path"] == [node.identity, peer.identity] and ack["confirmedBytes"] == size,
                "实际路径或最终回执长度不匹配")
        send_record(conn, {"message": msg})
        target = read_record(conn)
        require(target["sha256"] == digest and target["size"] == size, "安装版实际收件摘要或长度不一致")
        row = dict(run=number, fileBytes=size, sha256=digest, message=msg, path=ack["path"], receipt=ack["code"],
                   appSeconds=round(seconds, 4), appMiBps=round(args.size_mib/seconds, 3),
                   rawSeconds=round(raw_seconds, 4), rawMiBps=round(args.size_mib/raw_seconds, 3),
                   originMemory=origin_memory, receiverMemory=target["memory"])
        report["runs"].append(row)
        save(directory / "report.json", report)
        print(json.dumps(row), flush=True)
    report["medianAppMiBps"] = statistics.median(r["appMiBps"] for r in report["runs"])
    report["medianRawMiBps"] = statistics.median(r["rawMiBps"] for r in report["runs"])
    report["fractionOfRaw"] = round(report["medianAppMiBps"] / report["medianRawMiBps"], 4)
    send_record(conn, {"finish": True})


def receive_runs(conn, node, peer, args, directory, report):
    setup = read_record(conn)
    inbox = directory / "inbox"
    size = args.size_mib * MIB
    require(setup.get("size") == size and setup.get("runs") == args.runs, "双方测试尺寸或轮次不同")
    warm = node.message(setup["warm"])
    require(warm.get("sender") == peer.identity and warm.get("text") == "LinkDesk LAN " + setup["ticket"],
            "未找到已配对端点发来的本轮预热文本")
    send_record(conn, {"ready": True})
    for number in range(1, args.runs + 1):
        raw = directory / "baseline.bin"
        remaining = size
        with raw.open("xb") as sink:
            while remaining:
                block = conn.recv(min(remaining, MIB))
                if not block:
                    raise ConnectionError("原始 TCP 文件未收齐")
                sink.write(block)
                remaining -= len(block)
            sink.flush()
            os.fsync(sink.fileno())
        send_record(conn, {"saved": number})
        digest = sha256(raw)
        require(digest == setup["sha256"], "原始 TCP 收件摘要不一致")
        raw.unlink()
        before = set(inbox.iterdir())
        with sample(node.process) as memory:
            send_record(conn, {"rawSha256": digest})
            msg = read_record(conn)["message"]
        message = node.message(msg)
        require(message.get("sender") == peer.identity and len(message["items"]) == 1,
                "实际收件人历史未找到唯一附件")
        item = message["items"][0]
        out = Path(item["path"])
        require(item["ready"] and unique_output(inbox, before, out) and out.stat().st_size == size,
                "收件未完成、重名或落盘位置错误")
        result = dict(size=size, sha256=sha256(out), memory=memory)
        require(result["sha256"] == digest, "TLS 实际收件文件和 TCP 基线摘要不一致")
        report["runs"].append(dict(run=number, message=msg, file=str(out), **result))
        save(directory / "report.json", report)
        send_record(conn, result)
    require(read_record(conn) == {"finish": True}, "未收到测试结束记录")


def measure(args):
    cfg = load(args.work / "lan-local.json")
    other = load(args.peer_card)
    card = other["card"]
    local_ip, remote_ip = ipaddress.ip_address(cfg["bind"]), ipaddress.ip_address(card["host"])
    require(local_ip.version == remote_ip.version, "双端地址需使用同一 IP 协议")
    require(cfg["exeSha256"] == other["exeSha256"] == sha256(Path(cfg["exe"])), "两端实际程序版本摘要不同，请重新 prepare")
    require(cfg.get("installerSha256") == other.get("installerSha256"), "两端记录的安装包摘要不一致")
    require(card["id"] != cfg["id"] and 0 < card["port"] <= 65535, "请提供另一设备的有效身份卡")
    require(1 <= args.size_mib and 1 <= args.runs <= 30 and args.timeout >= 1 and 0 < args.raw_port <= 65535,
            "测试尺寸、轮次、超时或端口无效")
    directory = args.work.resolve() / ("run-" + uuid.uuid4().hex[:12])
    directory.mkdir()
    print("验收目录", directory, flush=True)
    is_sender = args.role == "send"
    require(shutil.disk_usage(directory).free > (args.size_mib * (1 if is_sender else args.runs) + 64) * MIB,
            "验收盘可用空间不足")
    report = dict(role=args.role, system=platform.platform(), processor=platform.processor(), local=str(local_ip),
                  peer=str(remote_ip), loopback=local_ip.is_loopback, exeSha256=cfg["exeSha256"],
                  sizeMiB=args.size_mib, rawPort=args.raw_port, installerSha256=cfg.get("installerSha256"),
                  runs=[])
    with local_node(cfg) as node:
        require(node.identity == cfg["id"], "本机身份与准备阶段不同")
        node.command("addChannel", card=json.dumps(card), direct=True, host=card["host"], port=card["port"])
        peer = SimpleNamespace(identity=card["id"], name=card["name"])
        family = socket.AF_INET if local_ip.version == 4 else socket.AF_INET6
        if is_sender:
            eventually("已配对的 TLS 邻居", lambda: node.online(peer), args.timeout)
            with socket.socket(family) as conn:
                conn.settimeout(args.timeout)
                conn.bind((str(local_ip), 0))
                conn.connect((str(remote_ip), args.raw_port))
                send_runs(conn, node, peer, args, directory, report)
        else:
            node.command("setAutoAccept", id=peer.identity, allow=True)
            node.command("saveLocal", inbox=str(directory / "inbox"), quotaMiB=args.size_mib + 64)
            with socket.socket(family) as listener:
                listener.settimeout(args.timeout)
                listener.bind((str(local_ip), args.raw_port))
                listener.listen(1)
                print("等待 TCP 基线", str(local_ip), args.raw_port, flush=True)
                conn, address = listener.accept()
                with conn:
                    require(ipaddress.ip_address(address[0]) == remote_ip, "原始连接来自其他地址")
                    conn.settimeout(args.timeout)
                    receive_runs(conn, node, peer, args, directory, report)
        channel = next(ch for ch in node.state()["channels"] if ch["id"] == peer.identity)
        report["authenticatedChannel"] = {k: channel.get(k) for k in ("id", "fingerprint", "inbound", "outbound")}
    report["complete"] = True
    save(directory / "report.json", report)
    print("验收记录", directory / "report.json", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="role", required=True)
    prep = commands.add_parser("prepare")
    prep.add_argument("--exe", type=Path, required=True)
    prep.add_argument("--setup", type=Path, help="原安装包；双方提供时另核对安装包 SHA-256")
    prep.add_argument("--profile", type=Path, required=True)
    prep.add_argument("--work", type=Path, required=True)
    prep.add_argument("--bind", required=True)
    prep.add_argument("--port", type=int, required=True)
    for role in ("receive", "send"):
        sub = commands.add_parser(role)
        sub.add_argument("--work", type=Path, required=True)
        sub.add_argument("--peer-card", type=Path, required=True)
        sub.add_argument("--raw-port", type=int, default=48329)
        sub.add_argument("--size-mib", type=int, default=2048)
        sub.add_argument("--runs", type=int, default=3)
        sub.add_argument("--timeout", type=int, default=3600)
    args = parser.parse_args()
    prepare(args) if args.role == "prepare" else measure(args)


if __name__ == "__main__":
    main()
