#!/usr/bin/env bash
# 在 x86-64 Linux 上用已经校验的同版 AppImage 和 Ubuntu 22.04 构建根目录制作集群兼容包。
set -euo pipefail
umask 022
export LC_ALL=C
if [[ $# != 2 && $# != 3 ]]; then
    echo "Usage: bash $0 VERIFIED.AppImage JAMMY_SYSROOT [OUTPUT_DIR]" >&2
    exit 2
fi
root=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
version=$(sed -n 's/^project(LinkDesk VERSION \([0-9.]*\) LANGUAGES CXX).*/\1/p' "$root/CMakeLists.txt")
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Missing LinkDesk version" >&2; exit 1; }
image=$(realpath -e -- "$1")
sys=$(realpath -e -- "$2")
out=$(realpath -m -- "${3:-$root/dist/linux/hpc}")
lib=$sys/usr/lib/x86_64-linux-gnu
archive=LinkDesk-$version-hpc-x86_64.tar.gz
[[ $(uname -m) == x86_64 && -f $image && -x $image ]] || {
    echo "Expected an executable AppImage on x86-64 Linux" >&2
    exit 1
}
grep -qx 'VERSION_CODENAME=jammy' "$sys/etc/os-release" || { echo "Expected Ubuntu 22.04" >&2; exit 1; }

work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cd "$work"
mkdir -m 700 LinkDesk
unset APPIMAGE_EXTRACT_AND_RUN
"$image" --appimage-extract >/dev/null
mv squashfs-root LinkDesk/runtime
usr=$work/LinkDesk/runtime/usr
doc=$usr/share/doc/linkdesk
install -m755 "$root/packaging/linux/hpc/start.sh" LinkDesk/
install -m644 "$root/packaging/linux/hpc/README.txt" LinkDesk/
install -Dm644 "$root/scripts/calibrate-linkdesk-clock.py" LinkDesk/scripts/calibrate-linkdesk-clock.py
install -Dm644 "$root/LICENSE" "$doc/LICENSE"
(cd "$(dirname -- "$image")" && sha256sum -- "$(basename -- "$image")") > "$doc/AppImage.sha256"

# 只修改解出的 Qt 副本。加载器与 qt.conf 同目录，保留 Qt 的相对插件路径。
objcopy --remove-section=.note.ABI-tag "$usr/lib/libQt6Core.so.6"
install -m755 "$lib/ld-linux-x86-64.so.2" "$usr/bin/"
for dep in libEGL.so.1 libGL.so.1 libGLX.so.0 libGLdispatch.so.0 libOpenGL.so.0 \
    libX11-xcb.so.1 libX11.so.6 libc.so.6 libcom_err.so.2 libdl.so.2 libexpat.so.1 \
    libfontconfig.so.1 libfreetype.so.6 libgcc_s.so.1 libgpg-error.so.0 libm.so.6 \
    libpthread.so.0 libresolv.so.2 librt.so.1 libstdc++.so.6 libuuid.so.1 \
    libwayland-client.so.0 libxcb.so.1 libz.so.1 libnss_files.so.2 libnss_dns.so.2; do
    install -m755 "$lib/$dep" "$usr/lib/$dep"
done
mkdir -p "$usr/lib/locale" "$doc/ubuntu"
cp -R "$sys/usr/lib/locale/C.utf8" "$usr/lib/locale/"
for lang in en_US zh_CN; do
    localedef --no-archive -i "$lang" -f UTF-8 "$usr/lib/locale/$lang.utf8"
done
cp -R "$sys/usr/share/common-licenses" "$doc/ubuntu/"
for pkg in libc6 libegl1 libgl1 libglx0 libglvnd0 libopengl0 libx11-xcb1 libx11-6 \
    libcom-err2 libexpat1 libfontconfig1 libfreetype6 libgcc-s1 libgpg-error0 libstdc++6 \
    libuuid1 libwayland-client0 libxcb1 zlib1g; do
    cp -L "$sys/usr/share/doc/$pkg/copyright" "$doc/ubuntu/$pkg.txt"
    awk -v pkg="$pkg" '/^Package: /{found=($2==pkg)} found && /^Version: /{print pkg,$2;exit}' "$sys/var/lib/dpkg/status"
done > "$doc/ubuntu/packages.txt"
ln -sfnT ../start.sh LinkDesk/runtime/AppRun
actual=$(LinkDesk/start.sh --headless --version)
[[ $actual == "LinkDesk $version" ]] || { echo "Expected LinkDesk $version, got $actual" >&2; exit 1; }

(cd LinkDesk && find . -type f -print0 | sort -z | xargs -0 sha256sum) > files.sha256
mv files.sha256 LinkDesk/
# 旧版 GNU tar 会对纪元零点的每个成员打印警告。未显式选择构建时间时固定在 2000 年。
tar --sort=name --mtime="@${SOURCE_DATE_EPOCH:-946684800}" --owner=0 --group=0 --numeric-owner -cf - LinkDesk \
    | gzip -n -4 > "$archive"
sha256sum "$archive" > "$archive.sha256"
mkdir -p -- "$out"
cp "$archive" "$archive.sha256" "$out/"
(cd "$out" && sha256sum -c "$archive.sha256")
