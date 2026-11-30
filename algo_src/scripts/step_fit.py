#!/usr/bin/env python3
"""阶段一：能谱拟合。

输入  两列谱 CSV 的 x,y 数据，以及 config/calibration.json 中的提示能量
输出  拟合 JSON，含每个峰的中心值、面积、峰形参数与中心不确定度

不传 --id 时按自动寻峰模式运行，不依赖任何核素先验信息。
"""

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from specpipe import config as cfgmod, fit, io  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--in", dest="inp", required=True, help="输入谱 CSV，两列 E_keV,counts")
    ap.add_argument("--out", required=True, help="输出拟合 JSON")
    ap.add_argument("--id", default=None, help="刻度谱 id，提供提示能量与核素库线")
    args = ap.parse_args()

    cfg = cfgmod.load_all()
    x, y = io.read_spectrum(args.inp)
    hints, nuclide = None, None
    if args.id:
        rec = cfgmod.calibration_by_id(cfg, args.id)
        hints, nuclide = rec["lines_keV"], rec["nuclide"]
    rec = fit.fit_spectrum(cfg, x, y, hint_energies=hints, nuclide=nuclide)
    rec["input"] = str(Path(args.inp).as_posix())
    io.write_json(args.out, rec)
    print("拟合 %s 完成，%d 个峰，中心 keV %s，约化 chi2 %s"
          % (args.inp, rec["n_peaks"],
             [round(p["center_keV"], 2) for p in rec["peaks"]],
             [round(p["chi2_red"], 2) for p in rec["peaks"]]))


if __name__ == "__main__":
    main()
