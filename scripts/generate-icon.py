# /// script
# requires-python = ">=3.10"
# dependencies = ["resvg-py==0.5.0"]
# ///
"""由品牌 SVG 生成 Windows ICO。更新图形后运行 uv run scripts/generate-icon.py。"""
from pathlib import Path
import struct

import resvg_py


assets = Path(__file__).resolve().parents[1] / "ui" / "assets"
sizes = (16, 20, 24, 32, 40, 48, 64, 96, 128, 256)
directory = bytearray(struct.pack("<HHH", 0, 1, len(sizes)))
pixels = bytearray()
for size in sizes:
    # 每个 DPI 档直接栅格化矢量图。外圈留透明，托盘在深色和浅色任务栏上都能沿用同一份资源。
    png = resvg_py.svg_to_bytes(svg_path=str(assets / "LinkDesk.svg"), width=size, height=size)
    offset = 6 + len(sizes) * 16 + len(pixels)
    dimension = size % 256  # ICO 目录用一个字节表示宽高，0 表示 256。
    directory.extend(struct.pack("<BBBBHHII", dimension, dimension, 0, 0, 1, 32, len(png), offset))
    pixels.extend(png)

(assets / "LinkDesk.ico").write_bytes(directory + pixels)
