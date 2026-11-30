#!/usr/bin/env python3
"""外部 Geant4 谱导入的统一数据入口，只产生文件，不产生绘图。

由 --kind 区分三类产物，输入输出格式如下。

curve
    输入 data/Geant4sim/efficiency_curve.csv
    输出 data/model/efficiency.csv，列定义见 specpipe/io.py 的 SCHEMA

calibration
    输入 config/calibration.json 中 --id 指定的谱定义，以及该核素的
    <核素>_3MeV.csv 与 .meta.json
    输出 data/cal/<id>.csv 与 data/cal/<id>.truth.json

scene
    输入 config/scenes.json 中 --id 指定的场景定义，以及各成分核素的
    <核素>_3MeV.csv 与 .meta.json
    输出 data/scenes/<id>.csv 与 data/scenes/<id>.truth.json

谱 CSV 统一为两列，E_keV 与 counts，共 6000 道、每道 0.5 keV。外部谱
先按面积守恒重采样，再乘 config/geant4.json 的 mca_scale_factor，源强标度
同步放大。同名真值 JSON 记录源强标度、多道轴、缩放系数与逐条库线的窗口
净面积，供拟合提示与真值对比图使用。本脚本不做任何蒙特卡洛抽样，谱内容
完全来自外部模拟结果。所有算法在 specpipe 包内，本脚本只做参数解析与
文件读写。
"""

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from specpipe import config as cfgmod, import_spectra, io  # noqa: E402


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--kind", required=True,
                    choices=["curve", "calibration", "scene"],
                    help="产物类型")
    ap.add_argument("--id", default=None,
                    help="谱 id，curve 不需要，其余见对应配置文件")
    ap.add_argument("--out", required=True, help="输出谱 CSV 或效率曲线 CSV 路径")
    args = ap.parse_args()

    cfg = cfgmod.load_all()
    out = Path(args.out)

    if args.kind == "curve":
        rows = import_spectra.efficiency_rows(cfg)
        io.write_efficiency_curve(out, rows)
        for r in rows:
            if min(abs(r[0] - e) for e in (59.54, 661.66, 1332.49)) < 0.01:
                print("  E=%8.2f keV  本征效率 %8.4f%%  绝对效率 %9.6f%%  全能峰绝对效率 %9.6f%%"
                      % (r[0], 100 * r[4], 100 * r[6], 100 * r[7]))
        print("Geant4 效率曲线已插值写出 %s，共 %d 个能量点" % (out, len(rows)))
        return

    if not args.id:
        ap.error("--kind %s 需要 --id" % args.kind)

    if args.kind == "calibration":
        rec = cfgmod.calibration_by_id(cfg, args.id)
        E, counts, truth = import_spectra.import_calibration_spectrum(cfg, rec)
        label = "刻度谱 %s" % args.id
        detail = "核素 %s，最强峰目标计数 %.0f" % (
            rec["nuclide"], rec["target_peak_counts"])
    else:
        rec = cfgmod.scene_by_id(cfg, args.id)
        E, counts, truth = import_spectra.import_scene_spectrum(cfg, rec)
        label = "场景谱 %s" % args.id
        detail = "成分 %s" % list(rec["components"])

    io.write_spectrum(out, E, counts)
    truth_path = out.with_suffix(".truth.json")
    io.write_json(truth_path, truth)
    print("%s 已写出 %s 与 %s，%s，%d 道每道 %.1f keV，缩放系数 %.2f，来源 %s，总计数 %.0f"
          % (label, out, truth_path, detail,
             truth["mca_channels"], truth["mca_bin_keV"],
             truth["mca_scale_factor"],
             ", ".join(truth["geant4_files"]), counts.sum()))


if __name__ == "__main__":
    main()
