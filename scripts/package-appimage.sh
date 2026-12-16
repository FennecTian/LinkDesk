#!/usr/bin/env bash
# 用所需最低发行版的 glibc 构建。示例：QMAKE=/opt/Qt/bin/qmake bash scripts/package-appimage.sh
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
build=$(realpath -m "${1:-$root/build-linux-release}")
output=$(realpath -m "${2:-$root/dist/linux}")
cache=${XDG_CACHE_HOME:-$HOME/.cache}/linkdesk-packaging
qmake=${QMAKE:-qmake6}
[[ $(uname -m) = x86_64 ]] || { echo "This runtime targets x86_64." >&2; exit 1; }
mkdir -p "$build" "$output" "$cache"
work=$(mktemp -d "$build/package.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
appdir=$work/AppDir
qtpath() { "$qmake" -query "$1"; }

# 校验编译工具与 AppImage 的 ELF 启动器。缓存可预先填入，以便离线打包。
fetch() {
    local name=$1 url=$2 digest=$3
    if ! echo "$digest  $cache/$name" | sha256sum --check --status 2>/dev/null; then
        curl --fail --location --retry 2 -H 'Accept: application/octet-stream' "$url" -o "$work/$name"
        echo "$digest  $work/$name" | sha256sum --check
        install -m755 "$work/$name" "$cache/$name"
    fi
}
fetch linuxdeploy https://github.com/linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage \
    c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d
fetch runtime-x86_64 https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64 \
    2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d

cmake -S "$root" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
    -DCMAKE_INSTALL_PREFIX=/usr -DQt6_ROOT="$(qtpath QT_INSTALL_PREFIX)"
cmake --build "$build" --target LinkDesk
DESTDIR="$appdir" cmake --install "$build"
version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build/CMakeCache.txt")
desktop-file-validate "$appdir/usr/share/applications/linkdesk.desktop"

plugins=$(qtpath QT_INSTALL_PLUGINS)
translations=$(qtpath QT_INSTALL_TRANSLATIONS)
qtlibs=$(qtpath QT_INSTALL_LIBS)
python3 "$root/packaging/linux/deploy-qml.py" "$(qtpath QT_INSTALL_LIBEXECS)/qmlimportscanner" \
    "$root/ui/qml" "$(qtpath QT_INSTALL_QML)" "$appdir/usr/qml"
shopt -s nullglob
plugin_files=("$plugins"/platforms/{libqxcb,libqoffscreen}.so "$plugins"/platforms/libqwayland*.so
    "$plugins"/imageformats/*.so "$plugins"/iconengines/libqsvgicon.so
    "$plugins"/sqldrivers/libqsqlite.so "$plugins"/tls/libqopensslbackend.so
    "$plugins"/platformthemes/libqxdgdesktopportal.so "$plugins"/xcbglintegrations/*.so
    "$plugins"/platforminputcontexts/*ibus*.so "$plugins"/wayland-decoration-client/*.so
    "$plugins"/wayland-graphics-integration-client/*wayland-egl*.so "$plugins"/wayland-shell-integration/*.so)
compgen -G "$plugins/platforms/libqwayland*.so" >/dev/null || { echo "Missing Qt Wayland plugin" >&2; exit 1; }
for plugin in "${plugin_files[@]}"; do
    install -Dm755 "$plugin" "$appdir/usr/plugins/${plugin#"$plugins"/}"
done
for lang in zh_CN zh_TW ja en; do
    for catalog in "$translations"/{qt,qtbase,qtdeclarative}_"$lang".qm; do
        [[ ! -f "$catalog" ]] || install -Dm644 "$catalog" "$appdir/usr/translations/$(basename "$catalog")"
    done
done
cat > "$appdir/usr/bin/qt.conf" <<'EOF'
[Paths]
Prefix=..
Plugins=plugins
QmlImports=qml
Translations=translations
EOF
install -Dm755 "$(command -v secret-tool)" "$appdir/usr/libexec/linkdesk/secret-tool"
install -m755 "$root/packaging/linux/AppRun" "$work/AppRun"
# linuxdeploy 为插件和辅助程序分别设置相对 RPATH，不改变系统桌面进程使用的库。
export LD_LIBRARY_PATH="$qtlibs${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
mapfile -t ssl_libs < <(ldd "$appdir/usr/bin/linkdesk" | awk '/lib(ssl|crypto)\.so/ {print $3}')
lib_args=()
for lib in "${ssl_libs[@]}"; do lib_args+=(--library "$lib"); done
plugin_args=()
while IFS= read -r -d '' module; do
    plugin_args+=(--deploy-deps-only "$module")
done < <(find "$appdir/usr/qml" "$appdir/usr/plugins" -type f -name '*.so' -print0)
APPIMAGE_EXTRACT_AND_RUN=1 "$cache/linuxdeploy" --appdir "$appdir" "${lib_args[@]}" \
    "${plugin_args[@]}" \
    --deploy-deps-only "$appdir/usr/libexec/linkdesk" --custom-apprun "$work/AppRun"
unset LD_LIBRARY_PATH
ln -s linkdesk.svg "$appdir/.DirIcon"
[[ -f "$appdir/usr/lib/libQt6Quick.so.6" ]] && compgen -G "$appdir/usr/lib/libssl.so.*" >/dev/null || {
    echo "Qt or OpenSSL missing from AppDir" >&2; exit 1;
}
licenses="$appdir/usr/share/doc/linkdesk"
mkdir -p "$licenses"
if [[ -d "$(qtpath QT_INSTALL_PREFIX)/sbom" ]]; then cp -r "$(qtpath QT_INSTALL_PREFIX)/sbom" "$licenses/qt-sbom"; fi
for license in /usr/share/common-licenses/LGPL-3 /usr/share/doc/{openssl,libsecret-1-0}/copyright \
    /usr/share/licenses/{qt6-base,openssl,libsecret}; do
    [[ ! -e "$license" ]] || cp -Lr "$license" "$licenses/$(basename "$(dirname "$license")")-$(basename "$license")"
done
mksquashfs "$appdir" "$work/payload" -all-root -noappend -comp zstd -b 1M -no-progress
image=$(mktemp "$output/.LinkDesk.XXXXXXXX")
trap 'rm -rf -- "$work"; rm -f -- "$image"' EXIT
cat "$cache/runtime-x86_64" "$work/payload" > "$image"
chmod 755 "$image"
APPIMAGE_EXTRACT_AND_RUN=1 "$image" --headless --version
artifact="$output/LinkDesk-$version-linux-x86_64.AppImage"
mv -fT "$image" "$artifact"
echo "$artifact"
