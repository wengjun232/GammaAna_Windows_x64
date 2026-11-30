#!/usr/bin/env python3
"""阶段二：能量刻度与响应矩阵构建。

输入  data/fit/*.json 多个谱的拟合结果，data/cal/*.truth.json 的已知源强，
      以及 config/calibration.json 中的已知能量
输出  data/fit/calibration_points.csv 各刻度线的拟合结果与标准不确定度
      data/model/energy_response.json 能量刻度与峰形系数
      data/model/response_matrix.npy 解析响应矩阵
      data/model/efficiency_fit.json 由刻度面积反推的效率拟合

刻度样点表是能量分辨率图与线性度图的唯一数据来源，两类图的误差棒均由
该表的标准不确定度列给出。
"""

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import numpy as np  # noqa: E402

from specpipe import calibrate, config as cfgmod, io  # noqa: E402

ROOT = cfgmod.ROOT

POINT_FIELDS = [
    "spectrum_id", "nuclide", "E_nominal_keV", "E_fit_keV", "s_E_keV",
    "shift_keV", "s_shift_keV", "fwhm_keV", "s_fwhm_keV",
    "relative_resolution", "s_relative_resolution",
    "area", "s_area", "a", "s_a", "nu", "s_nu", "m", "s_m",
    "chi2_red", "activity", "intensity_per_decay", "eps_hat", "s_eps_hat",
]


def write_points(path, points):
    rows = []
    for p in points:
        rows.append({k: (p[k] if isinstance(p[k], str)
                         else round(float(p[k]), 6)) for k in POINT_FIELDS})
    return io.write_table(path, POINT_FIELDS, rows)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--outdir", default="data/model", help="模型产物目录")
    args = ap.parse_args()
    cfg = cfgmod.load_all()
    ids = cfgmod.cal_id_list(cfg)
    fits, truths = {}, {}
    for sid in ids:
        fits[sid] = io.read_json(ROOT / "data/fit" / (sid + ".json"))
        truths[sid] = io.read_json(ROOT / "data/cal" / (sid + ".truth.json"))
    energy_response, efficiency_fit, S = calibrate.calibrate(cfg, fits, truths)
    out = Path(args.outdir)
    points_csv = ROOT / "data/fit/calibration_points.csv"
    write_points(points_csv, energy_response["calibration_points"])
    io.write_json(out / "energy_response.json", energy_response)
    io.write_json(out / "efficiency_fit.json", efficiency_fit)
    np.save(out / "response_matrix.npy", S)
    print("刻度完成，有效样点 %d 个，样点表 %s，能量刻度最大残差 %.3f keV"
          % (energy_response["n_points"], points_csv.relative_to(ROOT),
             energy_response["energy_calibration"]["max_abs_residual_keV"]))
    print("响应矩阵形状 %s，非零元素 %d，列和范围 %.4f 至 %.4f"
          % (S.shape, int(np.count_nonzero(S)),
             float(S.sum(axis=0).min()), float(S.sum(axis=0).max())))
    print("效率拟合最大相对偏差 %.2f%%，模型产物写入 %s"
          % (100 * efficiency_fit["max_relative_deviation"], out))


if __name__ == "__main__":
    main()
