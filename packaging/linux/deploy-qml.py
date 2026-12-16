"""按 Qt 实际解析的导入关系收集 QML。插件与模块保持原来的相对位置。"""
import json
import shutil
import subprocess
import sys
from pathlib import Path


def copy_module(source, destination):
    # 嵌套的 qmldir 属于另一个模块，由扫描器单独选择；其余目录可能是控件素材。
    def skip(directory, names):
        return [name for name in names if (Path(directory) / name / "qmldir").is_file()]

    shutil.copytree(source, destination, dirs_exist_ok=True, ignore=skip)


def main(scanner, sources, imports, output):
    modules = json.loads(subprocess.check_output([
        scanner, "-rootPath", sources, "-importPath", imports,
    ]))
    for item in modules:
        if item["type"] != "module":
            continue
        if not item.get("path"):
            # Qt 6.8 的 Controls 列表也会枚举这些仅随相应平台提供的可选样式。
            if item["name"] in {"QtQuick.Controls.Windows", "QtQuick.Controls.macOS", "QtQuick.Controls.iOS"}:
                continue
            raise SystemExit(f"Qt could not resolve QML module {item['name']}")
        source = Path(item["path"])
        copy_module(source, Path(output) / source.relative_to(imports))


if __name__ == "__main__":
    main(*sys.argv[1:])
