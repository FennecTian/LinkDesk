"""在空白 Windows 测试账户验证安装、独立运行时、双向收发和卸载。"""
import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
import mmap
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import uuid
import winreg

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tests"))
from windows_e2e import Node, eventually, pair, receipt_file


def window_title(pid, name):
    found = []
    api = ctypes.windll.user32
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

    def inspect(window, _):
        process = wintypes.DWORD()
        api.GetWindowThreadProcessId(window, ctypes.byref(process))
        if process.value == pid:
            title = ctypes.create_unicode_buffer(500)
            api.GetWindowTextW(window, title, len(title))
            if title.value:
                found.append(title.value)
        return True

    api.EnumWindows(callback_type(inspect), 0)
    return next((t for t in found if name in t and "文件互传" in t), None)


def check_gui(executable, profile):
    # 为 QML 窗口创建真实 Windows 句柄，跟踪本次启动的 PID。
    startup = subprocess.STARTUPINFO()
    startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = subprocess.SW_HIDE
    with subprocess.Popen([executable, "--profile", profile, "--name", profile.name,
                           "--bind", "127.0.0.1", "--port", "0"],
                          startupinfo=startup, stderr=subprocess.PIPE) as proc:
        try:
            def title():
                if proc.poll() is not None:
                    raise RuntimeError(proc.stderr.read().decode("utf-8", "replace"))
                return window_title(proc.pid, profile.name)
            return eventually("native QML window", title, 15)
        finally:
            proc.terminate()
            proc.wait(timeout=5)


def require_clean_account():
    # Inno 的 AppId 固定。即使指定临时 /DIR，也会更新当前账户的卸载登记。
    uninstall = r"Software\Microsoft\Windows\CurrentVersion\Uninstall"
    occupied = []
    for hive in (winreg.HKEY_CURRENT_USER, winreg.HKEY_LOCAL_MACHINE):
        for view in (winreg.KEY_WOW64_64KEY, winreg.KEY_WOW64_32KEY):
            try:
                parent = winreg.OpenKey(hive, uninstall, 0, winreg.KEY_READ | view)
            except FileNotFoundError:
                continue
            with parent:
                for index in range(winreg.QueryInfoKey(parent)[0]):
                    name = winreg.EnumKey(parent, index)
                    with winreg.OpenKey(parent, name, 0, winreg.KEY_READ | view) as entry:
                        try:
                            display = winreg.QueryValueEx(entry, "DisplayName")[0]
                        except FileNotFoundError:
                            display = ""
                    if name.casefold() == "linkdesk_is1" or str(display).casefold().startswith("linkdesk"):
                        occupied.append(name)
    default_dir = Path(os.environ["LOCALAPPDATA"], "Programs", "LinkDesk")
    if occupied or default_dir.exists():
        raise RuntimeError("当前账户已有 LinkDesk 安装目录或卸载登记。请在空白测试账户运行 smoke.py，"
                           "或在本机使用 packaging/windows_upgrade_test.py 进行 Windows Sandbox 升级验收。")


def run_setup(program, *args):
    result = subprocess.run([program, *args], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            timeout=120, creationflags=subprocess.CREATE_NO_WINDOW)
    if result.returncode:
        raise RuntimeError(f"{program.name} 退出码 {result.returncode}\n"
                           + result.stdout.decode("utf-8", errors="replace")[-4000:])


def verify(setup, portable):
    require_clean_account()
    tag = "LinkDesk-QA-" + uuid.uuid4().hex
    start_menu = Path(os.environ["APPDATA"]) / "Microsoft/Windows/Start Menu/Programs" / tag
    windows = Path(os.environ["SystemRoot"])
    os.environ["PATH"] = os.pathsep.join(map(str, [windows / "System32", windows]))
    for name in list(os.environ):
        if name.startswith(("QT_", "QML_", "QML2_")):
            del os.environ[name]
    with setup.open("rb") as package:
        evidence = {"installerSha256": hashlib.file_digest(package, "sha256").hexdigest()}
        with mmap.mmap(package.fileno(), 0, access=mmap.ACCESS_READ) as contents:
            inno = contents.find(b"Inno Setup Setup Data") >= 0
    with tempfile.TemporaryDirectory(prefix="linkdesk-release-") as temp:
        root = Path(temp)
        install = root / "installed"
        installed = install / "LinkDesk.exe"
        quiet = ("/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART")
        if inno:
            run_setup(setup, *quiet, f"/DIR={install}", "/GROUP=" + tag)
        else:
            run_setup(setup, "--root", install, "--cache-path", root / "cache", "--confirm-command",
                      "--accept-licenses", "--default-answer", "install", "StartMenuDir=" + tag)
        nodes = []
        try:
            shortcut = start_menu / "LinkDesk.lnk"
            assert shortcut.is_file()
            # 从 Shell 读取已安装的快捷方式并比对品牌像素，同时验证安装器与主程序。
            packaging = Path(__file__).resolve().parent
            powershell = windows / "System32/WindowsPowerShell/v1.0/powershell.exe"
            icon = subprocess.run([powershell, "-NoProfile", "-NonInteractive", "-File",
                                   packaging / "check_shortcut.ps1", "-Shortcut", shortcut,
                                   "-Application", installed, "-Setup", setup,
                                   "-BrandIcon", packaging.parent / "ui/assets/LinkDesk.ico"],
                                  capture_output=True, encoding="oem", errors="replace",
                                  timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
            if icon.returncode:
                raise RuntimeError(icon.stderr or icon.stdout)
            evidence["startMenuBrandPixelsSha256"] = icon.stdout.strip()
            evidence["installedExecutableMatches"] = installed.read_bytes() == portable.read_bytes()
            assert evidence["installedExecutableMatches"]
            evidence["portableWindow"] = check_gui(portable, root / "gui-p")
            evidence["installedWindow"] = check_gui(installed, root / "gui-i")
            a = Node(str(portable), root, "Portable")
            nodes.append(a)
            b = Node(str(installed), root, "Installed")
            nodes.append(b)
            pair(a, b)
            source = root / "安装验证.bin"
            source.write_bytes(bytes(range(251)) * 3001)
            msg = a.send([b], "便携版发送，安装版接收", [source])
            req = eventually("attachment approval", lambda: b.state()["requests"])[0]
            b.command("accept", id=req["id"], peer=a.identity, allow=True)
            sent = a.delivered(msg, b)
            evidence.update(fileBytes=source.stat().st_size, receivedSha256=receipt_file(b, msg, source),
                            forwardReceipt=sent["code"], path=sent["path"])
            reply = b.send([a], "安装版回传")
            evidence["reverseTextReceipt"] = b.delivered(reply, a)["code"]
        finally:
            for node in nodes:
                node.stop()
            if inno:
                uninstaller, = install.glob("unins*.exe")
                run_setup(uninstaller, *quiet)
            else:
                run_setup(install / "LinkDeskMaintenance.exe", "--confirm-command", "--default-answer", "purge")
        assert not installed.exists() and not (start_menu / "LinkDesk.lnk").exists()
        evidence["uninstalled"] = True
    return evidence


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("setup", type=Path)
    cli.add_argument("portable", type=Path)
    cli.add_argument("--report", type=Path)
    args = cli.parse_args()
    report = json.dumps(verify(args.setup.resolve(strict=True), args.portable.resolve(strict=True)),
                        ensure_ascii=False, indent=2)
    print(report)
    if args.report:
        args.report.write_text(report + "\n", encoding="utf-8")
