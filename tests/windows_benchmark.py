"""在独立 Windows 资料目录测量真实收件与回环 TCP 对照，可选择 2 GiB/超 4 GiB 文件。"""
import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import platform
import socket
import statistics
import tempfile
import threading
import time
from ctypes import wintypes

from windows_e2e import Node, pair

MIB = 1024 * 1024


class ProcessMemory(ctypes.Structure):
    _fields_ = [("cb", wintypes.DWORD), ("PageFaultCount", wintypes.DWORD)] + [
        (name, ctypes.c_size_t) for name in
        ("PeakWorkingSetSize", "WorkingSetSize", "QuotaPeakPagedPoolUsage", "QuotaPagedPoolUsage",
         "QuotaPeakNonPagedPoolUsage", "QuotaNonPagedPoolUsage", "PagefileUsage", "PeakPagefileUsage")]


def working_set(process):
    data = ProcessMemory()
    data.cb = ctypes.sizeof(data)
    handle = wintypes.HANDLE(int(process._handle))
    if not ctypes.windll.psapi.GetProcessMemoryInfo(handle, ctypes.byref(data), data.cb):
        raise ctypes.WinError()
    return data.WorkingSetSize


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def write_source(path, size):
    # 预分块生成不可压缩内容，以同一源文件测裸 TCP 与应用。读写均以固定缓冲区流式执行。
    block = hashlib.shake_256(b"LinkDesk Windows acceptance").digest(MIB)
    with path.open("wb") as sink:
        for _ in range(size // len(block)):
            sink.write(block)
        sink.write(block[:size % len(block)])


def baseline(source, dest):
    finished = []
    size = source.stat().st_size
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        listener.listen(1)

        def receive():
            received = 0
            with listener.accept()[0] as conn, dest.open("wb") as out:
                while data := conn.recv(MIB):
                    out.write(data)
                    received += len(data)
                out.flush()
                os.fsync(out.fileno())
            finished.append(received)

        thread = threading.Thread(target=receive)
        thread.start()
        start = time.perf_counter()
        with socket.create_connection(listener.getsockname()) as tx, source.open("rb") as src:
            while data := src.read(MIB):
                tx.sendall(data)
        thread.join()
        seconds = time.perf_counter() - start
    assert finished == [size] and sha256(dest) == sha256(source)
    dest.unlink()
    return size / MIB / seconds


def unique_output(inbox, before, out):
    # 每轮同名收件应新增一个文件。覆盖旧件、残留暂存文件和额外目录都算失败。
    return (out.parent == inbox and out.is_file() and out not in before
            and set(inbox.iterdir()) == before | {out})


def application(a, b, source, expected_hash, timeout):
    inbox = Path(b.state()["local"]["inbox"])
    before = set(inbox.iterdir()) if inbox.exists() else set()
    processes = [a.process, b.process]
    idle = list(map(working_set, processes))
    peak = idle.copy()
    stop = threading.Event()

    def sample_memory():
        while not stop.wait(.05):
            for i, p in enumerate(processes):
                peak[i] = max(peak[i], working_set(p))

    sampler = threading.Thread(target=sample_memory)
    sampler.start()
    try:
        start = time.perf_counter()
        msg = a.send([b], files=[source])
        ack = a.delivered(msg, b, timeout=timeout)
        seconds = time.perf_counter() - start
    finally:
        stop.set()
        sampler.join()
    items = b.message(msg)["items"]
    assert len(items) == 1 and items[0]["ready"] and items[0]["size"] == source.stat().st_size
    out = Path(items[0]["path"])
    received_hash = sha256(out)
    assert out.stat().st_size == source.stat().st_size and received_hash == expected_hash
    assert sum(x["id"] == msg for x in b.state()["messages"]) == 1
    assert unique_output(inbox, before, out) and ack["confirmedBytes"] == source.stat().st_size
    return dict(seconds=round(seconds, 3), MiB_s=round(source.stat().st_size/MIB/seconds,3),
                idle_working_set_MiB=[round(v/MIB,2) for v in idle],
                extra_working_set_MiB=[round((p-i)/MIB,2) for p,i in zip(peak,idle)],
                message_id=msg, route=ack["path"], received_bytes=out.stat().st_size,
                received_sha256=received_hash, unique_output=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--size-mib", type=int, default=128)
    parser.add_argument("--runs", type=int, default=1)
    parser.add_argument("--timeout", type=int, default=3600)
    parser.add_argument("--parent", type=Path, help="临时测试目录的父目录")
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    if not 0 < args.size_mib or not 0 < args.runs:
        parser.error("size-mib and runs must be positive")
    exe = str(args.executable.resolve(strict=True))
    results = dict(network="Windows TCP loopback 127.0.0.1, warm OS cache, same host and volume",
                   system=platform.platform(), size_mib=args.size_mib, runs=[], executable_sha256=sha256(Path(exe)))
    with tempfile.TemporaryDirectory(prefix="sync-benchmark-", dir=args.parent) as folder:
        root = Path(folder)
        source = root / "payload.bin"
        write_source(source, args.size_mib * MIB)
        results["source_sha256"] = sha256(source)
        a, b = Node(exe, root, "A"), Node(exe, root, "B")
        try:
            pair(a, b)
            b.command("setAutoAccept", id=a.identity, allow=True)
            b.command("saveLocal", quotaMiB=args.size_mib+32)
            warmup = a.send([b], "测量预热")
            a.delivered(warmup,b)
            for run in range(args.runs):
                raw = baseline(source,root / "baseline.bin")
                record = application(a,b,source,results["source_sha256"],args.timeout)
                record.update(run=run+1, raw_tcp_MiB_s=round(raw,3),
                              fraction_of_raw=round(record["MiB_s"]/raw,4))
                results["runs"].append(record)
                print(json.dumps(record),flush=True)
                if args.report:
                    args.report.write_text(json.dumps(results,ensure_ascii=False,indent=2),encoding="utf-8")
        finally:
            a.stop()
            b.stop()
    results["median_app_MiB_s"]=statistics.median(r["MiB_s"] for r in results["runs"])
    results["median_tcp_MiB_s"]=statistics.median(r["raw_tcp_MiB_s"] for r in results["runs"])
    print(json.dumps(results,ensure_ascii=False),flush=True)
    if args.report:
        args.report.write_text(json.dumps(results,ensure_ascii=False,indent=2),encoding="utf-8")


if __name__ == "__main__":
    main()
