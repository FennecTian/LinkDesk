"""无显示环境下启动、管理、配对、收件、重启和回收 Unix 套接字。"""
import argparse
import json
import os
from pathlib import Path
import secrets
import signal
import socket
import stat
import subprocess
import tempfile
import time

from windows_e2e import Node, eventually, free_port


def check(exe, root):
    for key in ("DISPLAY", "WAYLAND_DISPLAY", "DBUS_SESSION_BUS_ADDRESS", "QT_QPA_PLATFORM",
                "LINKDESK_PASSPHRASE_FILE", "CREDENTIALS_DIRECTORY"):
        os.environ.pop(key, None)
    # 忽略宿主显示插件、密钥环及个人资料，模拟 systemd 交付的凭据。
    os.environ["QT_QPA_PLATFORM"] = "nonexistent"
    credential = root / "linkdesk-passphrase"
    credential.touch(mode=0o600)
    credential.write_text(secrets.token_hex(32) + "\n")
    os.environ["CREDENTIALS_DIRECTORY"] = str(root)
    runtime = root / "runtime"
    runtime.mkdir(mode=0o700)
    os.environ["XDG_RUNTIME_DIR"] = str(runtime)
    control_dir = runtime / "linkdesk"
    control_dir.mkdir(mode=0o700)
    control = control_dir / "control.sock"
    profile = root / "server"
    start_args = [exe, "--headless", "--profile", profile, "--socket", control,
                  "--bind", "127.0.0.1", "--port", "0"]

    def run(*args, **kwargs):
        return subprocess.run([exe, *args], capture_output=True, timeout=30, **kwargs)

    def command(action, **args):
        p = run("--command", action, "--args", "-", input=json.dumps(args).encode())
        assert p.returncode == 0, (p.stderr, p.stdout)
        return json.loads(p.stdout)["result"]

    def start():
        p = subprocess.Popen(start_args, stdin=subprocess.DEVNULL)
        try:
            def ready():
                assert p.poll() is None, f"server exited {p.returncode}"
                return control.exists() and run("--command", "state").returncode == 0
            eventually("control socket", ready, 15)
        except BaseException:
            if p.poll() is None:
                p.kill()
            p.wait()
            raise
        return p

    assert run("--help").returncode == run("--version").returncode == 0
    server = start()
    client = None
    try:
        local = command("state")["local"]
        assert local["actualPort"] and local["id"]
        assert not stat.S_IMODE(control.stat().st_mode) & 0o077
        assert not stat.S_IMODE(profile.stat().st_mode) & 0o077
        assert run("--command", "undefined").returncode != 0
        assert run("--command", "state", "--args", "[]").returncode != 0
        # 真实管道可能分段写入 JSON。第一段到达时，客户端必须继续等到 EOF。
        split = subprocess.Popen([exe, "--command", "state", "--args", "-"],
                                stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        try:
            split.stdin.write(b'{"note":"')
            split.stdin.flush()
            time.sleep(0.1)
            output, _ = split.communicate(b'x' * 8192 + b'"}', timeout=10)
            assert split.returncode == 0 and json.loads(output)["result"]["local"]["id"] == local["id"]
        finally:
            if split.poll() is None:
                split.kill()
                split.wait()
        with socket.socket(socket.AF_UNIX) as raw:
            raw.settimeout(3)
            raw.connect(str(control))
            raw.sendall(b"INVALID\n")
            assert json.loads(raw.makefile("rb").readline())["error"]
        # 另一个服务不能抢走当前的资料锁。端口配置错误必须通过退出码反馈。
        failed = run("--headless", "--profile", profile, "--port", "0")
        assert failed.returncode != 0 and command("state")["local"]["id"] == local["id"]
        for bind, port in (("127.0.0.1", str(local["actualPort"])), ("invalid", "0"), ("127.0.0.1", "65536")):
            failed = run("--headless", "--profile", root / "other", "--bind", bind, "--port", port)
            assert failed.returncode != 0 and failed.stderr
        # 以标准输入客户端使用一次性邀请，服务的管理员仅放行这一个已核对的 UUID。
        client = Node(exe, root, "client", port=free_port())
        invite = command("createInvite", host="localhost")
        assert json.loads(invite)["host"] == "localhost"
        client.command("requestPair", card=invite)
        pending = eventually("pending pair", lambda: command("state")["pairRequests"])[0]
        assert pending["peerId"] == client.identity
        command("answerPair", id=pending["id"], allow=True)
        eventually("paired", lambda: command("state")["channels"])
        command("setAutoAccept", id=client.identity, allow=True)
        inbox = root / "custom-inbox"
        command("saveLocal", inbox=str(inbox), quotaMiB=64)
        source = root / "测试.bin"
        source.write_bytes(bytes(range(251)) * 4000)
        client.command("sendDraft", recipients=[local["id"]], files=[str(source)])
        def delivered():
            messages = client.state()["messages"]
            return messages and messages[0]["deliveries"][0]["code"] == "delivered"
        eventually("final receipt", delivered)
        received = Path(command("state")["messages"][0]["items"][0]["path"])
        assert received.is_relative_to(inbox) and received.read_bytes() == source.read_bytes()
        client.stop()
        for stop_signal in (signal.SIGTERM, signal.SIGKILL, signal.SIGINT):
            server.send_signal(stop_signal)
            code = server.wait(timeout=8)
            if stop_signal != signal.SIGKILL:
                assert code == 0 and not control.exists()
            server = start()
            state = command("state")
            assert state["local"]["id"] == local["id"] and state["channels"][0]["autoAccept"]
            assert state["local"]["quotaMiB"] == 64 and state["local"]["inbox"] == str(inbox)
            assert Path(state["messages"][0]["items"][0]["path"]) == received
    finally:
        if client is not None:
            client.stop()
        if server.poll() is None:
            server.terminate()
            try:
                server.wait(timeout=8)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait()
    print("PASS headless control, pairing, file receipt, signals and crash recovery")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("executable", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="linkdesk-") as root:
        check(args.executable.resolve(), Path(root))
