#!/usr/bin/env python3
"""绘制能量响应模型与论文解谱方法复现图。

可用类型见 specpipe/plotting.py 的 MODEL_KINDS。每张图只放一个内容。
"""

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from specpipe import config as cfgmod, plotting  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--kind", required=True, help="绘图类型，见 MODEL_KINDS")
    ap.add_argument("--out", required=True, help="输出 PNG")
    args = ap.parse_args()
    cfg = cfgmod.load_all()
    p = plotting.plot_model(cfg, args.kind, args.out)
    print("模型图 %s 已写出 %s" % (args.kind, p))


if __name__ == "__main__":
    main()
