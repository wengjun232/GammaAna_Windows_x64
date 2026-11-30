"""流水线全部文件的输入输出格式定义。

所有跨阶段数据都落盘，阶段之间不共享内存对象。每个读写函数校验必需的列或
字段，格式不符时给出带文件名的错误，避免错误数据静默流入下一阶段。

SCHEMA 是格式清单，Makefile 的 help 目标与最终报告都从此处打印，保证文档
与实际文件始终一致。
"""

from pathlib import Path

import numpy as np

SCHEMA = {
    "spectrum_csv": {
        "file": "data/cal/*.csv, data/scenes/*.csv",
        "columns": ["E_keV", "counts"],
        "unit": "keV, 每道 count",
        "producer": "import",
        "consumer": "fit, deconvolve",
        "note": "两列等长，E_keV 为道中心，等间隔 0.5 keV，共 6000 道，道址等于 E_keV 除以 0.5；内容来自 data/Geant4sim 的 hSmear 谱，导入时按面积守恒重采样、按目标峰计数缩放并统一乘 mca_scale_factor，混合谱由单核素谱线性叠加；另有同名 .truth.json",
    },
    "truth_json": {
        "file": "data/cal/*.truth.json, data/scenes/*.truth.json",
        "fields": ["components", "relative_components", "target_peak_counts", "seed", "lines", "geant4_files", "normalization", "mca_scale_factor", "mca_channels", "mca_bin_keV", "mca_peak_counts"],
        "line_fields": ["nuclide", "E_keV", "intensity_per_decay", "area"],
        "producer": "import",
        "consumer": "fit, plotting, verify",
        "note": "导入记录，seed 恒为零表示外部谱无随机抽样；lines 的 area 为多道谱上库线窗口的净计数；mca 字段记录道数、道宽、缩放系数与缩放后的峰窗口计数；刻度谱另含 fit_hint_keV",
    },
    "fit_json": {
        "file": "data/fit/*.json",
        "fields": ["input", "nuclide", "model", "peaks", "curves"],
        "peak_fields": ["center_keV", "s_center_keV", "area", "s_area", "a", "s_a", "nu", "s_nu", "m", "s_m", "eps", "fwhm_keV", "s_fwhm_keV", "chi2_red", "background"],
        "producer": "fit",
        "consumer": "calibrate, plotting",
        "note": "center_keV 为拟合峰中心，area 为峰形积分净计数；s_ 前缀为标准不确定度；curves 保存重建拟合曲线与本底所需的全部参数",
    },
    "calibration_points_csv": {
        "file": "data/fit/calibration_points.csv",
        "columns": ["spectrum_id", "nuclide", "E_nominal_keV", "E_fit_keV", "s_E_keV", "shift_keV", "s_shift_keV", "fwhm_keV", "s_fwhm_keV", "relative_resolution", "s_relative_resolution", "area", "s_area", "a", "s_a", "nu", "s_nu", "m", "s_m", "chi2_red", "activity", "intensity_per_decay", "eps_hat", "s_eps_hat"],
        "producer": "calibrate",
        "consumer": "plotting, verify",
        "note": "各刻度核素逐条库线的拟合结果与标准不确定度，能量分辨率图与线性度图的误差棒取自该表",
    },
    "energy_response_json": {
        "file": "data/model/energy_response.json",
        "fields": ["energy_calibration", "fwhm_model", "shape_coefficients", "calibration_points", "n_points", "pearson4_eps"],
        "producer": "calibrate",
        "consumer": "deconvolve, plotting",
    },
    "efficiency_fit_json": {
        "file": "data/model/efficiency_fit.json",
        "fields": ["logE_poly", "E_ref_keV", "samples", "valid_range_keV"],
        "producer": "calibrate",
        "consumer": "identify, plotting",
        "note": "由 Geant4 刻度谱的拟合净面积与源强标度反推的全能峰效率样点，作 log E 三次多项式拟合",
    },
    "efficiency_csv": {
        "file": "data/model/efficiency.csv",
        "columns": ["E_keV", "mu_pe_per_cm", "mu_compton_per_cm", "mu_total_per_cm", "eps_intrinsic", "eps_window", "eps_absolute", "eps_sim"],
        "producer": "import",
        "consumer": "plotting",
        "note": "由 data/Geant4sim/efficiency_curve.csv 双对数插值到 curve_keV 的八列效率表；外部表未提供质量衰减系数，mu_ 三列置零，eps_window 置一，eps_sim 为全能峰绝对效率",
    },
    "response_matrix_npy": {
        "file": "data/model/response_matrix.npy",
        "shape": "n_channels 乘 n_channels, float32, 列和为一",
        "producer": "calibrate",
        "consumer": "deconvolve",
    },
    "peak_table_csv": {
        "file": "data/peaks/*.csv",
        "columns": ["E_keV", "sE_keV", "area", "sA_stat", "sA_total", "sn"],
        "producer": "deconvolve",
        "consumer": "identify, plotting",
        "note": "谱表，即峰位置与净计数及其不确定度，核素识别唯一依赖的输入",
    },
    "deconvolved_csv": {
        "file": "data/deconv/*.csv",
        "columns": ["E_keV", "measured", "deconvolved"],
        "producer": "deconvolve",
        "consumer": "plotting",
    },
    "identification_json": {
        "file": "data/id/*.json",
        "fields": ["case", "applications", "library_size", "nuclides", "unexplained_peaks_keV", "max_standardized_residual", "indistinguishable_groups", "excluded_artifact_peaks_keV", "n_peaks_raw", "n_peaks"],
        "nuclide_fields": ["name", "activity", "strength_counts", "relative_strength", "z", "confidence", "matched_peaks_keV"],
        "producer": "identify",
        "consumer": "plotting, report",
    },
}


def write_json(path, obj):
    import json
    p = Path(path)
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(json.dumps(obj, indent=2, ensure_ascii=False), encoding="utf-8")
    return p


def read_json(path):
    import json
    p = Path(path)
    if not p.exists():
        raise FileNotFoundError("缺少输入文件 %s" % p)
    return json.loads(p.read_text(encoding="utf-8"))


def write_spectrum(path, E, y):
    """写入两列谱 CSV。"""
    E = np.asarray(E, float)
    y = np.asarray(y, float)
    if E.ndim != 1 or y.ndim != 1 or len(E) != len(y):
        raise ValueError("谱数据必须是两列等长一维数组")
    p = Path(path)
    p.parent.mkdir(parents=True, exist_ok=True)
    np.savetxt(p, np.column_stack([E, y]), delimiter=",",
               header="E_keV,counts", comments="", fmt="%.6f")
    return p


def read_spectrum(path):
    """读取两列谱 CSV，返回能量轴与计数。"""
    p = Path(path)
    if not p.exists():
        raise FileNotFoundError("缺少谱文件 %s" % p)
    arr = np.loadtxt(p, delimiter=",", skiprows=1)
    if arr.ndim != 2 or arr.shape[1] != 2:
        raise ValueError("%s 需为两列谱数据" % p)
    return arr[:, 0], arr[:, 1]


def write_table(path, fieldnames, rows):
    """写入带表头的 CSV 谱表或曲线表。"""
    import csv
    p = Path(path)
    p.parent.mkdir(parents=True, exist_ok=True)
    with open(p, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=fieldnames)
        w.writeheader()
        for r in rows:
            w.writerow(r)
    return p


def read_table(path, required):
    """读取 CSV 表并校验必需列，返回字典列表。"""
    import csv
    p = Path(path)
    if not p.exists():
        raise FileNotFoundError("缺少表文件 %s" % p)
    with open(p, newline="", encoding="utf-8") as f:
        reader = csv.DictReader(f)
        cols = reader.fieldnames or []
        missing = [c for c in required if c not in cols]
        if missing:
            raise ValueError("%s 缺少列 %s" % (p, missing))
        rows = list(reader)
    return rows


def write_peak_table(path, rows):
    fields = ["E_keV", "sE_keV", "area", "sA_stat", "sA_total", "sn"]
    return write_table(path, fields, rows)


def read_peak_table(path):
    rows = read_table(path, ["E_keV", "sE_keV", "area", "sA_stat", "sA_total"])
    if not rows:
        return dict(E=np.array([]), sE=np.array([]), area=np.array([]),
                    sA=np.array([]), sn=np.array([]), rows=[])
    arr = lambda k: np.array([float(r[k]) for r in rows])
    return dict(E=arr("E_keV"), sE=arr("sE_keV"), area=arr("area"),
                sA=arr("sA_total"), sA_stat=arr("sA_stat"),
                sn=arr("sn") if "sn" in rows[0] else arr("area") / arr("sA_total"),
                rows=rows)


def write_efficiency_curve(path, table):
    fields = ["E_keV", "mu_pe_per_cm", "mu_compton_per_cm", "mu_total_per_cm",
              "eps_intrinsic", "eps_window", "eps_absolute", "eps_sim"]
    rows = [dict(zip(fields, [round(float(v), 8) for v in row])) for row in table]
    return write_table(path, fields, rows)


def read_efficiency_curve(path):
    fields = ["E_keV", "eps_sim"]
    rows = read_table(path, fields)
    E = np.array([float(r["E_keV"]) for r in rows])
    eps = np.array([float(r["eps_sim"]) for r in rows])
    return E, eps


def format_schema():
    lines = []
    for key, spec in SCHEMA.items():
        lines.append("[%s]" % key)
        lines.append("  文件      %s" % spec["file"])
        if "columns" in spec:
            lines.append("  列        %s" % ", ".join(spec["columns"]))
        if "fields" in spec:
            lines.append("  字段      %s" % ", ".join(spec["fields"]))
        if "peak_fields" in spec:
            lines.append("  峰字段    %s" % ", ".join(spec["peak_fields"]))
        if "nuclide_fields" in spec:
            lines.append("  核素字段  %s" % ", ".join(spec["nuclide_fields"]))
        if "shape" in spec:
            lines.append("  形状      %s" % spec["shape"])
        if "unit" in spec:
            lines.append("  单位      %s" % spec["unit"])
        lines.append("  产生      %s" % spec["producer"])
        lines.append("  消费      %s" % spec["consumer"])
        if "note" in spec:
            lines.append("  说明      %s" % spec["note"])
        lines.append("")
    return "\n".join(lines)
