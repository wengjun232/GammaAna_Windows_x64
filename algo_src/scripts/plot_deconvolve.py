#!/usr/bin/env python3
"""绘制解谱结果三张图中的一张。

编号 1 为解谱前的能谱，编号 2 为原谱与解谱结果叠加，编号 3 为导入谱真值
与解谱结果的对比。各编号分别由 Makefile 的文件目标驱动。

编号 1 与 2 的能谱纵轴按 --scale 输出线性或对数两个独立文件；编号 3 是
峰面积散点对比，纵轴保持线性，不受 --scale 影响。
"""

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from specpipe import config as cfgmod, plotting  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--scene", required=True, help="场景 id")
    ap.add_argument("--panel", required=True, type=int, choices=[1, 2, 3],
                    help="图编号")
    ap.add_argument("--scale", default="linear",
                    choices=list(plotting.SPECTRUM_SCALES),
                    help="编号 1 与 2 的能谱纵轴尺度，linear 或 log，默认 linear")
    ap.add_argument("--out", required=True, help="输出 PNG")
    args = ap.parse_args()
    cfg = cfgmod.load_all()
    p = plotting.plot_deconv_panel(cfg, args.scene, args.panel, args.out,
                                   args.scale)
    print("解谱图 %s 第 %d 张纵轴 %s 已写出 %s"
          % (args.scene, args.panel, args.scale, p))


if __name__ == "__main__":
    main()
