#!/usr/bin/env python3
"""流水线产物核验。

检查各阶段文件是否齐全、格式是否符合 io.SCHEMA，并对照导入真值统计
核素识别的误报与漏报。文件缺失或格式错误时以非零状态退出。
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import numpy as np  # noqa: E402

from specpipe import config as cfgmod, io  # noqa: E402

ROOT = cfgmod.ROOT
errors = []
warnings = []


def need(path):
    if not (ROOT / path).exists():
        errors.append("缺少 %s" % path)


def main():
    cfg = cfgmod.load_all()
    cal_ids = cfgmod.cal_id_list(cfg)
    scene_ids = cfgmod.id_list(cfg)
    axis_max = cfgmod.axis_max_keV(cfg)
    n = cfgmod.n_channels(cfg)

    need("data/model/efficiency.csv")
    need("data/model/response_matrix.npy")
    need("data/model/energy_response.json")
    need("data/model/efficiency_fit.json")
    need("data/fit/calibration_points.csv")
    need("plots/efficiency.png")
    need("results/pipeline_report.txt")
    for kind in ("resolution", "resolution_relative",
                 "resolution_deviation", "linearity"):
        need("plots/calibration/%s.png" % kind)
        need("plots/calibration/%s.pdf" % kind)
    for sid in cal_ids:
        need("data/cal/%s.csv" % sid)
        need("data/cal/%s.truth.json" % sid)
        need("plots/cal/%s.png" % sid)
        need("plots/cal/%s_log.png" % sid)
        need("plots/calibration/%s_fit.png" % sid)
        need("plots/calibration/%s_fit_log.png" % sid)
        need("plots/calibration/%s_fit.pdf" % sid)
        need("plots/calibration/%s_fit_log.pdf" % sid)
        need("data/fit/%s.json" % sid)
        Ec, yc = io.read_spectrum(ROOT / "data/cal" / (sid + ".csv"))
        if len(Ec) != n or len(yc) != n:
            errors.append("%s 刻度谱长度 %d 与能量轴 %d 不符" % (sid, len(Ec), n))
        ct = io.read_json(ROOT / "data/cal" / (sid + ".truth.json"))
        if abs(float(ct.get("mca_scale_factor", 0.0))
               - cfgmod.mca_scale_factor(cfg)) > 1e-9:
            errors.append("%s 记录的多道缩放系数与配置不符" % sid)
        if int(ct.get("mca_channels", 0)) != n:
            errors.append("%s 记录的多道道数与配置不符" % sid)
    for sid in scene_ids:
        need("data/scenes/%s.csv" % sid)
        need("data/scenes/%s.truth.json" % sid)
        need("data/peaks/%s.csv" % sid)
        need("data/deconv/%s.csv" % sid)
        need("data/deconv/%s_convergence.csv" % sid)
        need("data/id/%s.json" % sid)
        need("plots/spectra/%s.png" % sid)
        need("plots/spectra/%s_log.png" % sid)
        for panel in (1, 2, 3):
            stem = "plots/deconv/%s_%d_%s" % (
                sid, panel, {1: "raw", 2: "overlay", 3: "truth"}[panel])
            need("%s.png" % stem)
            if panel in (1, 2):
                need("%s_log.png" % stem)
        need("plots/identify/%s.png" % sid)
        need("plots/identify/%s_log.png" % sid)
    for kind in ("shape_a", "shape_nu", "shape_m", "shape_shift",
                 "pearson4_family", "response_matrix", "efficiency_fit",
                 "mlem_convergence", "article_deconvolution"):
        need("plots/model/%s.png" % kind)

    if errors:
        for e in errors:
            print("FAIL  %s" % e)
        print("核验未通过，共 %d 项缺失" % len(errors))
        return 1

    S = np.load(ROOT / "data/model/response_matrix.npy")
    if S.shape != (n, n):
        errors.append("响应矩阵形状 %s 与能量轴 %d 道不符" % (S.shape, n))
    colsum = S.sum(axis=0)
    if float(np.max(np.abs(colsum - 1.0))) > 1e-4:
        errors.append("响应矩阵列和未归一，最大偏差 %.5f" % float(np.max(np.abs(colsum - 1.0))))

    pts = io.read_table(ROOT / "data/fit/calibration_points.csv",
                        ["E_nominal_keV", "E_fit_keV", "s_E_keV",
                         "fwhm_keV", "s_fwhm_keV"])
    if len(pts) < 4:
        errors.append("刻度样点表不足 4 条")
    if any(float(r["s_E_keV"]) <= 0 or float(r["s_fwhm_keV"]) <= 0 for r in pts):
        errors.append("刻度样点表存在非正的标准不确定度，误差棒无效")

    for sid in cal_ids:
        rec = io.read_json(ROOT / "data/fit" / (sid + ".json"))
        if rec["n_peaks"] < 1:
            errors.append("%s 拟合结果没有峰" % sid)
        if not rec.get("curves"):
            errors.append("%s 缺少重建拟合曲线的参数" % sid)
        for p in rec["peaks"]:
            if not (0.0 < p["center_keV"] < axis_max) or p["area"] <= 0:
                errors.append("%s 拟合峰中心或面积异常" % sid)
            if p["s_center_keV"] <= 0 or p["s_fwhm_keV"] <= 0:
                errors.append("%s 拟合峰缺少标准不确定度" % sid)

    fp_total = fn_total = 0
    lib_sizes = set()
    for sid in scene_ids:
        E, y = io.read_spectrum(ROOT / "data/scenes" / (sid + ".csv"))
        if len(E) != n or len(y) != n:
            errors.append("%s 能谱长度 %d 与能量轴 %d 不符" % (sid, len(E), n))
        pt = io.read_peak_table(ROOT / "data/peaks" / (sid + ".csv"))
        if len(pt["E"]) and not np.all(np.diff(pt["E"]) > 0):
            errors.append("%s 谱表峰位未按能量排序" % sid)
        truth = io.read_json(ROOT / "data/scenes" / (sid + ".truth.json"))
        if abs(float(truth.get("mca_scale_factor", 0.0))
               - cfgmod.mca_scale_factor(cfg)) > 1e-9:
            errors.append("%s 记录的多道缩放系数与配置不符" % sid)
        res = io.read_json(ROOT / "data/id" / (sid + ".json"))
        real = set(truth["components"])
        found = set(x["name"] for x in res["nuclides"])
        fp, fn = sorted(found - real), sorted(real - found)
        fp_total += len(fp)
        fn_total += len(fn)
        lib_sizes.add(int(res.get("library_size", 0)))
        if int(res.get("library_size", 0)) <= 0:
            errors.append("%s 识别库为空，应用场景标签配置可能有误" % sid)
        if fp or fn:
            warnings.append("%s 误报 %s 漏报 %s" % (sid, fp, fn))
        for x in res["nuclides"]:
            if not (0.0 <= x["confidence"] <= 1.0) or x["strength_counts"] <= 0:
                errors.append("%s 的 %s 置信度或强度异常" % (sid, x["name"]))

    for w in warnings:
        print("WARN  %s" % w)
    if errors:
        for e in errors:
            print("FAIL  %s" % e)
        print("核验未通过，共 %d 项格式或数值错误" % len(errors))
        return 1
    print("核验通过。%d 个刻度谱，%d 条刻度线，%d 个场景，响应矩阵 %s，"
          "能量轴上限 %.0f keV，列和归一。"
          % (len(cal_ids), len(pts), len(scene_ids), S.shape, axis_max))
    print("识别库列数 %s，应用场景标签按 config/scenes.json 配置。"
          % sorted(lib_sizes))
    print("核素识别合计误报 %d 个，漏报 %d 个。" % (fp_total, fn_total))
    return 0


if __name__ == "__main__":
    sys.exit(main())
