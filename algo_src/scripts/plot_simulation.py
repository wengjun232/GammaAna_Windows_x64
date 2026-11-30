#!/usr/bin/env python3
"""外部谱导入后的统一绘图入口，读取导入数据文件，只产生 PNG。

由 --kind 区分三类图，每张图独立成文件。

efficiency
    输入 data/model/efficiency.csv
    输出 plots/efficiency.png

calibration
    输入 data/cal/<id>.csv 与同名 .truth.json
    输出 plots/cal/<id>.png 与 plots/cal/<id>_log.png

scene
    输入 data/scenes/<id>.csv
    输出 plots/spectra/<id>.png 与 plots/spectra/<id>_log.png

能谱图横轴为道址、纵轴为 count，按 --scale 指定纵轴尺度，linear 为从零起
的线性坐标，log 为以 1 计数为下限的对数坐标，两种尺度各写入一个独立文件。
效率曲线图横轴保留 keV，不受 --scale 影响，保持双对数坐标。

本脚本不改变任何数据文件，也不读取拟合、响应矩阵或识别结果。绘图实现在
specpipe/plotting.py，图内只保留坐标轴标签、刻度、图例与数据标注。
"""

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from specpipe import config as cfgmod, plotting  # noqa: E402


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--kind", required=True,
                    choices=["efficiency", "calibration", "scene"],
                    help="绘图类型")
    ap.add_argument("--id", default=None,
                    help="谱 id，efficiency 不需要")
    ap.add_argument("--scale", default="linear",
                    choices=list(plotting.SPECTRUM_SCALES),
                    help="能谱纵轴尺度，linear 或 log，默认 linear")
    ap.add_argument("--out", required=True, help="输出 PNG 路径")
    args = ap.parse_args()

    cfg = cfgmod.load_all()
    if args.kind == "efficiency":
        p = plotting.plot_efficiency_curve(cfg, args.out)
        print("效率曲线图已写出 %s" % p)
        return

    if not args.id:
        ap.error("--kind %s 需要 --id" % args.kind)

    if args.kind == "calibration":
        p = plotting.plot_calibration_png(cfg, args.id, args.out, args.scale)
        print("刻度谱图 %s 纵轴 %s 已写出 %s" % (args.id, args.scale, p))
    else:
        p = plotting.plot_spectrum_png(cfg, args.id, args.out, args.scale)
        print("场景谱图 %s 纵轴 %s 已写出 %s" % (args.id, args.scale, p))


if __name__ == "__main__":
    main()
