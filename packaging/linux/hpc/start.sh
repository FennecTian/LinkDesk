#!/bin/bash
# 浪潮 CentOS 7 x86-64 兼容包。直接启动和通过软链接启动共用同一个入口。
set -euo pipefail
umask 077
ulimit -c 0
self=$(readlink -f -- "$0")
dir=${self%/*}
usr=$dir/runtime/usr
base=$dir
if [[ $dir =~ ^(.*/LinkDesk)/releases/[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    base=${BASH_REMATCH[1]}
fi
export LINKDESK_CLOCK_DIR="${LINKDESK_CLOCK_DIR:-$base}"

if [[ $# == 0 ]]; then
    if [[ -z ${DISPLAY:-} && ${QT_QPA_PLATFORM:-} != offscreen ]]; then
        echo '请从浪潮图形桌面的终端启动。检查版本可加 --version。' >&2
        exit 1
    fi
    # 复用旧版设备口令。已有资料丢失口令时，不生成另一份无法解锁原身份的新口令。
    if [[ -z ${LINKDESK_PASSPHRASE_FILE:-} ]]; then
        cfg=$HOME/.config/linkdesk-hpc
        key=$cfg/device.passphrase
        mkdir -p -m 700 "$cfg"
        if [[ ! -f $key ]]; then
            if [[ -e $base/profile || -L $base/profile ]]; then
                echo "已有设备资料。请先恢复原口令文件 $key 或指定 LINKDESK_PASSPHRASE_FILE。" >&2
                exit 1
            fi
            tmp=$(mktemp "$cfg/.new.XXXXXXXX")
            trap 'rm -f -- "$tmp"' EXIT
            head -c 32 /dev/urandom | base64 > "$tmp"
            [[ $(wc -c < "$tmp") == 45 ]]
            ln -T "$tmp" "$key" || [[ -f $key ]]
            rm -f -- "$tmp"
            trap - EXIT
        fi
        export LINKDESK_PASSPHRASE_FILE="$key"
    fi
    set -- --profile "$base/profile"
fi

# 在新范围打开窗口时仍从此启动器进入。动态库只传给私有加载器。
unset LD_LIBRARY_PATH QT_PLUGIN_PATH QT_QPA_PLATFORM_PLUGIN_PATH QML2_IMPORT_PATH QML_IMPORT_PATH
unset QT_QPA_PLATFORMTHEME QT_STYLE_OVERRIDE QT_QUICK_CONTROLS_STYLE
export APPIMAGE="$self" LOCPATH="$usr/lib/locale"
export QT_QPA_PLATFORM="${QT_QPA_PLATFORM:-xcb}" QT_QUICK_BACKEND="${QT_QUICK_BACKEND:-software}"
export QT_XCB_GL_INTEGRATION="${QT_XCB_GL_INTEGRATION:-none}"
exec "$usr/bin/ld-linux-x86-64.so.2" --inhibit-cache --library-path "$usr/lib" "$usr/bin/linkdesk" "$@"
