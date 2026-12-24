"""用本机 UTC 为 SSH 对端的 LinkDesk 校时。先确认本机时间正确，无需更改系统时钟。"""

import argparse
import ipaddress
import json
import re
import shlex
import subprocess
import threading
import time


SAMPLES = 7
MAX_RTT_MS = 1000
MAX_JITTER_MS = 200
MAX_OFFSET_MS = 12 * 3600 * 1000

# 远端只依赖 Linux 与 Python 3.6。逐层打开目录，拒绝通过符号链接离开家目录。
REMOTE = r"""
import json, os, stat, sys, time, uuid

fd = os.open(os.path.expanduser('~'), os.O_RDONLY | os.O_DIRECTORY)
for part in sys.argv[1].split('/'):
    if part in ('', '.', '..'):
        sys.exit('Invalid relative directory')
    child = os.open(part, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=fd)
    os.close(fd)
    fd = child
info = os.fstat(fd)
if info.st_uid != os.geteuid() or stat.S_IMODE(info.st_mode) != 0o700:
    sys.exit('Expected a private directory owned by the current user (0700)')
with open('/proc/sys/kernel/random/boot_id') as source:
    boot_id = str(uuid.UUID(source.read().strip()))
clock = getattr(time, 'CLOCK_BOOTTIME', 7)  # Linux, including Python 3.6
samples = []
print('ready', flush=True)
for line in sys.stdin:
    if line.strip() == 'ping':
        boot = round(time.clock_gettime(clock) * 1000)
        wall = round(time.time() * 1000)
        samples.append(boot)
        print(boot, wall, flush=True)
        continue
    if line.strip() == 'quit':
        break
    index, utc = map(int, line.split())
    record = dict(bootId=boot_id, bootMs=samples[index], utcMs=utc)
    tmp = '.clock-' + uuid.uuid4().hex
    out = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600, dir_fd=fd)
    try:
        with os.fdopen(out, 'w') as f:
            os.fchmod(f.fileno(), 0o600)
            json.dump(record, f)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, 'clock-' + boot_id + '.json', src_dir_fd=fd, dst_dir_fd=fd)
    finally:
        try:
            os.unlink(tmp, dir_fd=fd)
        except FileNotFoundError:
            pass
    print('saved', flush=True)
    break
"""


def select_sample(process):
    if process.stdout.readline().strip() != b"ready":
        raise RuntimeError("远端时间采样器未就绪，请检查 SSH、Python 3 和私有目录权限")
    samples = []
    for index in range(SAMPLES):
        start = time.monotonic()
        before = time.time()
        process.stdin.write(b"ping\n")
        process.stdin.flush()
        reply = process.stdout.readline()
        after = time.time()
        rtt = (time.monotonic() - start) * 1000
        if abs((after - before) * 1000 - rtt) > MAX_JITTER_MS:
            raise RuntimeError("采样时本机时钟发生跳变")
        boot, wall = map(int, reply.split())
        utc = round((before + after) * 500)
        if rtt <= MAX_RTT_MS:
            samples.append((rtt, index, utc, utc - boot, utc - wall))
    # 用最快的三次交叉验证 UTC 锚点及系统偏差。选最短 RTT，降低非对称延迟的影响。
    best = sorted(samples)[:3]
    if len(best) < 3:
        raise RuntimeError("往返时间过长，无法可靠校准")
    for values in zip(*[row[3:] for row in best]):
        if max(values) - min(values) > MAX_JITTER_MS:
            raise RuntimeError("时间样本抖动过大")
    rtt, index, utc, _, offset = best[0]
    print(f"UTC - remote clock = {offset:+d} ms, RTT = {rtt:.1f} ms")
    if abs(offset) > MAX_OFFSET_MS:
        raise RuntimeError("时间偏差超过 12 小时，拒绝校准")
    return index, utc


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ssh-host", required=True, help="本机 OpenSSH 配置中的主机别名")
    parser.add_argument("--bind-address", type=ipaddress.ip_address)
    parser.add_argument("--directory", default="work/LinkDesk", help="远端家目录下的私有目录")
    parser.add_argument("--dry-run", action="store_true", help="只测量，不写入")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_][A-Za-z0-9_.-]*", args.ssh_host):
        parser.error("主机别名无效")
    if not all(re.fullmatch(r"[A-Za-z0-9_.-]+", p) and p not in (".", "..")
               for p in args.directory.split("/")):
        parser.error("目录必须为家目录下的相对路径，不能使用 .、.. 或空路径段")
    cmd = ["ssh", "-T", "-a", "-x", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=yes",
           "-o", "UpdateHostKeys=no", "-o", "ClearAllForwardings=yes", "-o", "ControlPath=none",
           "-o", "PermitLocalCommand=no", "-o", "ConnectTimeout=10", "-o", "ConnectionAttempts=1"]
    if args.bind_address:
        cmd.extend(["-" + str(args.bind_address.version), "-b", str(args.bind_address)])
    cmd.extend([args.ssh_host, "python3 -u -c " + shlex.quote(REMOTE) + " " + args.directory])
    with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL) as process:
        timer = threading.Timer(35, process.kill)
        timer.start()
        try:
            index, utc = select_sample(process)
            request = "quit" if args.dry_run else f"{index} {utc}"
            reply, _ = process.communicate((request + "\n").encode("ascii"))
            if process.returncode or (not args.dry_run and reply.strip() != b"saved"):
                raise RuntimeError("SSH 会话异常结束或写入未确认")
        finally:
            timer.cancel()
            if process.poll() is None:
                process.kill()
    print("Dry run, no changes." if args.dry_run else "LinkDesk clock anchor saved.")


if __name__ == "__main__":
    try:
        main()
    except RuntimeError as error:
        raise SystemExit(str(error))
    except (OSError, ValueError):
        raise SystemExit("SSH 不可用或远端返回了无效采样")
