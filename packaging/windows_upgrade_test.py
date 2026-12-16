"""在一次性 Windows Sandbox 中用真实 IFW 旧包验收新安装器。宿主需启用 Windows Sandbox。"""
import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
from xml.etree import ElementTree as ET


@contextmanager
def sandbox_workspace():
    directory = tempfile.TemporaryDirectory(prefix="linkdesk-upgrade-")
    try:
        yield Path(directory.name)
    finally:
        # 来宾写完报告后开始关机，映射目录的宿主句柄还会存在几秒钟。
        deadline = time.monotonic() + 40
        while True:
            try:
                directory.cleanup()
                break
            except PermissionError:
                if time.monotonic() >= deadline:
                    print(f"Windows Sandbox 仍在释放临时目录 {directory.name}", file=sys.stderr)
                    break
                time.sleep(1)


def sandbox_config(inputs, output):
    config = ET.Element("Configuration")
    for setting in ("Networking", "vGPU", "ClipboardRedirection", "PrinterRedirection"):
        ET.SubElement(config, setting).text = "Disable"
    mappings = ET.SubElement(config, "MappedFolders")
    for source, guest, readonly in ((inputs, r"C:\UpgradeInput", True), (output, r"C:\UpgradeResult", False)):
        mapping = ET.SubElement(mappings, "MappedFolder")
        ET.SubElement(mapping, "HostFolder").text = str(source)
        ET.SubElement(mapping, "SandboxFolder").text = guest
        ET.SubElement(mapping, "ReadOnly").text = str(readonly).lower()
    command = ET.SubElement(config, "LogonCommand")
    ET.SubElement(command, "Command").text = (
        r"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File C:\UpgradeInput\windows_upgrade_guest.ps1")
    return ET.tostring(config, encoding="utf-8", xml_declaration=True)


def verify(legacy, setup, portable, timeout):
    sandbox = Path(os.environ["SystemRoot"], "System32", "WindowsSandbox.exe")
    if not sandbox.is_file():
        raise RuntimeError("此 Windows 环境未安装 Windows Sandbox")
    local = Path(__file__).resolve().parent
    with sandbox_workspace() as root:
        inputs, output = root / "input", root / "output"
        inputs.mkdir()
        output.mkdir()
        shutil.copyfile(legacy, inputs / "legacy.exe")
        shutil.copyfile(setup, inputs / "setup.exe")
        shutil.copyfile(local.parent / "ui/assets/LinkDesk.ico", inputs / "LinkDesk.ico")
        # Windows PowerShell 5.1 在无 BOM 时按系统代码页读取脚本。
        for script in ("windows_upgrade_guest.ps1", "check_shortcut.ps1"):
            (inputs / script).write_text((local / script).read_text(encoding="utf-8-sig"), encoding="utf-8-sig")
        with portable.open("rb") as app:
            expected = hashlib.file_digest(app, "sha256").hexdigest()
        (inputs / "expected.txt").write_text(expected, encoding="ascii")
        config = root / "upgrade.wsb"
        config.write_bytes(sandbox_config(inputs, output))
        startup = subprocess.STARTUPINFO()
        startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = subprocess.SW_HIDE
        proc = subprocess.Popen([sandbox, config], startupinfo=startup)
        deadline = time.monotonic() + timeout
        report = output / "result.json"
        progress = output / "stage.txt"
        last_stage = ""
        while not report.exists():
            if progress.is_file():
                stage = progress.read_text(encoding="utf-8-sig").strip()
                if stage and stage != last_stage:
                    print(stage, file=sys.stderr, flush=True)
                    last_stage = stage
            if time.monotonic() >= deadline:
                raise RuntimeError(f"Windows Sandbox 未返回报告，上一步 {last_stage!r}，启动器退出码 {proc.poll()}")
            time.sleep(1)
        result = json.loads(report.read_text(encoding="utf-8-sig"))
        if not result.get("ok"):
            raise RuntimeError(json.dumps(result, ensure_ascii=False, indent=2))
        return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("legacy", type=Path, help="真实旧版 IFW 安装包")
    parser.add_argument("setup", type=Path, help="待测的新版 Windows 安装包")
    parser.add_argument("portable", type=Path, help="同版便携目录中的 LinkDesk.exe，用于核对安装后的 SHA-256")
    parser.add_argument("--timeout", type=int, default=600, help="等待一次性环境与验收的总秒数")
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    result = verify(*(arg.resolve(strict=True) for arg in (args.legacy, args.setup, args.portable)), args.timeout)
    data = json.dumps(result, ensure_ascii=False, indent=2)
    print(data)
    if args.report:
        args.report.write_text(data + "\n", encoding="utf-8")
