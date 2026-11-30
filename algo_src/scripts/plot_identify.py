#!/usr/bin/env python3
"""绘制核素识别结果图。

在测量能谱上标出真实核素与解谱反推的核素，并标注反推结果的 z 值、
置信度与探测强度。单核素谱与混合核素谱各按 --scale 输出线性纵轴与
对数纵轴两张独立文件。
"""

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from specpipe import config as cfgmod, plotting  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--scene", required=True, help="场景 id")
    ap.add_argument("--scale", default="linear",
                    choices=list(plotting.SPECTRUM_SCALES),
                    help="能谱纵轴尺度，linear 或 log，默认 linear")
    ap.add_argument("--out", required=True, help="输出 PNG")
    args = ap.parse_args()
    cfg = cfgmod.load_all()
    p = plotting.plot_identify(cfg, args.scene, args.out, args.scale)
    print("识别结果图 %s 纵轴 %s 已写出 %s" % (args.scene, args.scale, p))


if __name__ == "__main__":
    main()
