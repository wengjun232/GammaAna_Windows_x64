#!/usr/bin/env python3
"""阶段三：解谱。

输入  data/model/response_matrix.npy 与 data/scenes/<id>.csv 测量能谱
输出  data/peaks/<id>.csv         谱表，峰位置与净计数及其不确定度
      data/deconv/<id>.csv        逐道原始谱与解卷积谱
      data/deconv/<id>_convergence.csv  MLEM 迭代收敛记录
"""

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import numpy as np  # noqa: E402

from specpipe import config as cfgmod, deconvolve, io  # noqa: E402

ROOT = cfgmod.ROOT


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--scene", required=True, help="场景 id")
    ap.add_argument("--outdir", default=None, help="输出目录，默认按类别写入 data 下")
    args = ap.parse_args()
    cfg = cfgmod.load_all()
    E, mu = io.read_spectrum(ROOT / "data/scenes" / (args.scene + ".csv"))
    S = np.load(ROOT / "data/model/response_matrix.npy")
    phi, rows, history = deconvolve.deconvolve(cfg, mu, S)

    io.write_peak_table(ROOT / "data/peaks" / (args.scene + ".csv"), rows)
    with open(ROOT / "data/deconv" / (args.scene + ".csv"), "w",
              newline="", encoding="utf-8") as f:
        f.write("E_keV,measured,deconvolved\n")
        for e, m, p in zip(E, mu, phi):
            f.write("%.4f,%.4f,%.4f\n" % (e, m, p))
    io.write_table(ROOT / "data/deconv" / (args.scene + "_convergence.csv"),
                   ["iteration", "deviance"],
                   [dict(iteration=i, deviance=round(d, 3)) for i, d in history])
    print("解谱 %s 完成，谱表 %d 条峰，峰能量 keV %s，末轮泊松偏差 %.1f"
          % (args.scene, len(rows), [r["E_keV"] for r in rows],
             history[-1][1] if history else float("nan")))


if __name__ == "__main__":
    main()
