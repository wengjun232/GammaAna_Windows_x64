#!/usr/bin/env python3
"""生成 GammaSense 软件图标。

输出 resources/GammaSense.svg（矢量源）、GammaSense.png（256 像素，Qt 资源）
与 GammaSense.ico（16 至 256 像素多尺寸，Windows 可执行程序图标）。
小尺寸帧单独绘制，只保留底色、峰形与主峰亮点，避免缩略后细节糊成一片。
"""

import io
import math
import struct
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent
OUT = ROOT / "resources"
OUT.mkdir(exist_ok=True)
SIZE = 1024

PEAKS = ((330.0, 150.0, 30.0), (545.0, 430.0, 38.0), (740.0, 205.0, 30.0))
SIMPLE_PEAKS = ((360.0, 210.0, 55.0), (565.0, 480.0, 62.0))
BASE = 768.0
LEFT, RIGHT = 118.0, 906.0


def draw_gamma(d):
    """几何方式画小写 gamma，避免不同字体把 γ 渲染成大写 Y。"""
    color = (126, 226, 212, 255)
    arms = [(742, 150), (800, 246), (872, 150)]
    stem = [(800, 246), (796, 302), (770, 322)]
    d.line(arms, fill=color, width=26, joint="curve")
    d.line(stem, fill=color, width=26, joint="curve")
    for x, y in (arms[0], arms[2], stem[-1]):
        d.ellipse([x - 13, y - 13, x + 13, y + 13], fill=color)


def curve_points(peaks, detail):
    points = []
    x = LEFT
    while x <= RIGHT:
        y = BASE
        for center, amp, sigma in peaks:
            y -= amp * math.exp(-0.5 * ((x - center) / sigma) ** 2)
        if detail:
            y -= 5.0 * math.sin(x * 0.085) + 3.0 * math.sin(x * 0.29)
        points.append((x, y))
        x += 3.0
    return points


def rounded_background(img):
    mask = Image.new("L", (SIZE, SIZE), 0)
    ImageDraw.Draw(mask).rounded_rectangle(
        [36, 36, 988, 988], radius=216, fill=255)
    grad = Image.new("RGBA", (SIZE, SIZE))
    gd = ImageDraw.Draw(grad)
    for y in range(SIZE):
        t = y / (SIZE - 1)
        color = (int(20 * (1 - t) + 8 * t),
                 int(62 * (1 - t) + 22 * t),
                 int(96 * (1 - t) + 38 * t), 255)
        gd.line([(0, y), (SIZE, y)], fill=color)
    img.paste(grad, (0, 0), mask)
    d = ImageDraw.Draw(img)
    d.rounded_rectangle([36, 36, 988, 988], radius=216,
                        outline=(72, 158, 186, 255), width=8)
    return d


def draw_icon(detail=True):
    img = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    d = rounded_background(img)
    peaks = PEAKS if detail else SIMPLE_PEAKS
    points = curve_points(peaks, detail)
    width = 14 if detail else 30

    if detail:
        d.rounded_rectangle([88, 88, 936, 936], radius=170,
                            outline=(48, 106, 140, 170), width=4)
        d.polygon([(LEFT, BASE + 6)] + points + [(RIGHT, BASE + 6)],
                  fill=(64, 190, 215, 48))
    else:
        d.polygon([(LEFT, BASE + 6)] + points + [(RIGHT, BASE + 6)],
                  fill=(64, 190, 215, 86))

    d.line(points, fill=(232, 246, 255, 255), width=width, joint="curve")

    if detail:
        d.line([(LEFT, 800), (RIGHT, 800)], fill=(70, 132, 162, 255), width=5)
        for x in range(160, 900, 72):
            d.line([(x, 800), (x, 816)], fill=(70, 132, 162, 255), width=5)

    for index, (center, amp, _) in enumerate(peaks):
        y = BASE - amp
        radius = 46 if not detail else (18 if index == 1 else 11)
        if detail and index == 1:
            for halo, alpha in ((62, 42), (44, 74)):
                d.ellipse([center - halo, y - halo, center + halo, y + halo],
                          fill=(255, 170, 60, alpha))
        d.ellipse([center - radius, y - radius, center + radius, y + radius],
                  fill=(255, 178, 74, 255))

    if detail:
        draw_gamma(d)
    return img


def svg_text(points):
    poly = " ".join("%.1f,%.1f" % p for p in points)
    area = "%.1f,%.1f " % (LEFT, BASE + 6) + poly + " %.1f,%.1f" % (RIGHT, BASE + 6)
    dots = []
    for index, (center, amp, _) in enumerate(PEAKS):
        y = BASE - amp
        radius = 18 if index == 1 else 11
        dots.append(
            '<circle cx="%.1f" cy="%.1f" r="%d" fill="#ffb24a"/>' %
            (center, y, radius))
    ticks = "".join(
        '<line x1="%d" y1="800" x2="%d" y2="816" stroke="#4684a2" stroke-width="5"/>' %
        (x, x) for x in range(160, 900, 72))
    return """<svg xmlns="http://www.w3.org/2000/svg" width="1024" height="1024" viewBox="0 0 1024 1024">
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#143e60"/>
      <stop offset="1" stop-color="#081626"/>
    </linearGradient>
    <clipPath id="round"><rect x="36" y="36" width="952" height="952" rx="216"/></clipPath>
  </defs>
  <g clip-path="url(#round)">
    <rect x="36" y="36" width="952" height="952" fill="url(#bg)"/>
    <polygon points="%s" fill="#40bed7" fill-opacity="0.19"/>
    <polyline points="%s" fill="none" stroke="#e8f6ff" stroke-width="14"
              stroke-linejoin="round" stroke-linecap="round"/>
    <line x1="118" y1="800" x2="906" y2="800" stroke="#4684a2" stroke-width="5"/>
    %s
    %s
  </g>
  <rect x="36" y="36" width="952" height="952" rx="216" fill="none"
        stroke="#489eba" stroke-width="8"/>
  <rect x="88" y="88" width="848" height="848" rx="170" fill="none"
        stroke="#306a8c" stroke-opacity="0.67" stroke-width="4"/>
  <path d="M742 150 L800 246 L872 150" fill="none" stroke="#7ee2d4"
        stroke-width="26" stroke-linecap="round" stroke-linejoin="round"/>
  <path d="M800 246 L796 302 L770 322" fill="none" stroke="#7ee2d4"
        stroke-width="26" stroke-linecap="round" stroke-linejoin="round"/>
</svg>
""" % (area, poly, ticks, "\n    ".join(dots))


def save_ico(path, frames):
    blobs = []
    for size, image in frames:
        buf = io.BytesIO()
        image.save(buf, format="PNG", optimize=True)
        blobs.append((size, size, buf.getvalue()))
    payload = bytearray(struct.pack("<HHH", 0, 1, len(blobs)))
    offset = 6 + 16 * len(blobs)
    data = bytearray()
    for width, height, raw in blobs:
        # ICO 目录项用一个字节存宽高，0 表示 256 像素
        payload += struct.pack("<BBBBHHII", width % 256, height % 256,
                               0, 0, 1, 32, len(raw), offset)
        data += raw
        offset += len(raw)
    path.write_bytes(bytes(payload + data))


def main():
    detailed = draw_icon(True)
    simple = draw_icon(False)
    detailed.resize((256, 256), Image.LANCZOS).save(OUT / "GammaSense.png")
    (OUT / "GammaSense.svg").write_text(svg_text(curve_points(PEAKS, True)),
                                      encoding="utf-8")
    frames = []
    for size in (16, 32, 48, 64, 128, 256):
        source = simple if size <= 32 else detailed
        frames.append((size, source.resize((size, size), Image.LANCZOS)))
    save_ico(OUT / "GammaSense.ico", frames)
    print("已生成 resources/GammaSense.svg、GammaSense.png、GammaSense.ico")


if __name__ == "__main__":
    main()
