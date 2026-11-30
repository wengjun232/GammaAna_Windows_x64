"""外部 Geant4 谱导入。

流水线不再自行生成模拟能谱。本模块读取 data/Geant4sim 下由 Geant4 导出的
hSmear 两列谱，该文件已含光电输运、探测效率、Fano 涨落、电子学噪声与
电荷收集不均匀性的影响。

导入分三步。先校验外部谱为 3000 道、每道 1 keV、覆盖 0 至 3000 keV；再
按计数密度在道中心之间作线性插值，重采样成多道系统的 6000 道谱，并按
总计数归一化保持面积守恒；最后统一乘 mca_scale_factor，模拟一次采集的
计数规模。混合场景由各单核素谱线性叠加得到。

谱与源强标度按同一比例缩放，刻度阶段反推的 eps_hat 因此与缩放无关，仍
等于 Geant4 的全能峰绝对效率。重采样保持总计数不变，谱形在 0.5 keV 网格
上连续，避免把每道复制成两个半道留下阶梯状伪结构。效率曲线从 Geant4 的
efficiency_curve.csv 按配置给定的能量点作双对数插值，写成 io.SCHEMA
规定的八列格式。

输出的谱文件第一列仍是道中心能量 E_keV，道址由 config.channel_of 换算。
truth.json 保持既有字段，并记录多道轴与缩放系数，供绘图、核验与刻度消费。
"""

import numpy as np

from . import config as cfgmod
from . import io, physics


def _input_axis(cfg):
    """外部谱的输入能量轴，道宽由 config/geant4.json 给出。"""
    b = cfgmod.input_bin_keV(cfg)
    n = int(round(cfgmod.axis_max_keV(cfg) / b))
    p = cfg["pipeline"]["energy_axis"]
    return float(p["min_keV"]) + (np.arange(n) + 0.5) * b


def _rebin_to_mca(cfg, y):
    """把输入谱重采样到多道轴，返回道宽比与谱。

    外部谱是 1 keV 道的期望值直方图。直接把每道复制成两个半道会留下
    成对相等的阶梯，与拟合使用的连续峰形不符，也会让解谱在阶梯边缘
    多提伪峰。这里在道中心之间对计数密度作线性插值，按输出道宽折算成
    每道计数，最后按总计数归一化保持面积守恒。
    """
    b_in = cfgmod.input_bin_keV(cfg)
    b_out = cfgmod.bin_keV(cfg)
    factor = int(round(b_in / b_out))
    if factor < 1 or abs(b_in - factor * b_out) > 1e-9:
        raise ValueError(
            "外部谱道宽 %.3f keV 不是多道道宽 %.3f keV 的整数倍，无法重采样"
            % (b_in, b_out))
    y = np.asarray(y, float)
    n_out = cfgmod.n_channels(cfg)
    if len(y) * factor != n_out:
        raise ValueError(
            "重采样后 %d 道与配置的 %d 道不一致" % (len(y) * factor, n_out))
    x_in = (np.arange(len(y)) + 0.5) * b_in
    x_out = (np.arange(n_out) + 0.5) * b_out
    d_in = y / b_in
    d_out = np.interp(x_out, x_in, d_in, left=d_in[0], right=d_in[-1])
    out = d_out * b_out
    if out.sum() > 0:
        out *= y.sum() / out.sum()
    return factor, out


def _read_geant4_spectrum(cfg, nuclide):
    """读取单个核素的外部谱，校验输入轴并重采样到多道轴。"""
    path = cfgmod.geant4_spectrum_path(cfg, nuclide)
    if not path.exists():
        raise FileNotFoundError("缺少外部谱 %s" % path)
    E, y = io.read_spectrum(path)
    axis_in = _input_axis(cfg)
    if len(E) != len(axis_in) or not np.allclose(E, axis_in, atol=1e-6):
        raise ValueError(
            "外部谱 %s 的能量轴与输入道宽不一致，读得 %d 道、中心 %.3f 至 %.3f keV，"
            "应为 %d 道、中心 %.3f 至 %.3f keV"
            % (path, len(E), E[0], E[-1], len(axis_in), axis_in[0], axis_in[-1]))
    factor, y_out = _rebin_to_mca(cfg, y)
    meta_path = cfgmod.geant4_meta_path(cfg, nuclide)
    meta = io.read_json(meta_path) if meta_path.exists() else {}
    return (E, np.asarray(y, float), cfgmod.energy_axis(cfg), y_out,
            factor, meta)


def _window_area(E, y, e_center, cfg):
    """以 e_center 为中心取 3.5 倍半高宽窗口，扣两侧中位本底后的净计数。"""
    w = max(3.5 * float(physics.fwhm(e_center, cfg)), 3.0)
    core = (E >= e_center - w) & (E <= e_center + w)
    side = (((E >= e_center - 2.0 * w) & (E < e_center - w))
            | ((E > e_center + w) & (E <= e_center + 2.0 * w)))
    base = float(np.median(y[side])) if np.any(side) else 0.0
    return max(float(np.sum(y[core] - base)), 1e-9)


def _scaled_spectrum(cfg, nuclide, rel, target):
    """把单个核素的外部谱缩放并重采样，返回多道谱、元数据与缩放信息。"""
    E_in, y_in, E_out, y_out, factor, meta = _read_geant4_spectrum(cfg, nuclide)
    k = int(np.argmax(y_in))
    e_peak = float(E_in[k])
    a_raw = _window_area(E_in, y_in, e_peak, cfg)
    mca = cfgmod.mca_scale_factor(cfg)
    scale = float(target) * float(rel) / a_raw
    key = cfg["geant4"]["activity_reference"]
    photons = float(meta.get(key, 1.0))
    info = dict(scale=scale, mca_scale_factor=mca,
                activity=scale * mca * photons,
                emitted_photons=photons, peak_keV=e_peak,
                raw_window_area=a_raw,
                input_channels=len(E_in),
                input_bin_keV=cfgmod.input_bin_keV(cfg),
                output_channels=len(E_out),
                output_bin_keV=cfgmod.bin_keV(cfg),
                rebin_factor=factor,
                geant4_file=cfgmod.geant4_spectrum_path(cfg, nuclide).name)
    return E_out, y_out * (scale * mca), info


def _truth_lines(cfg, nuclide, E, y, lines=None):
    """按库线表从多道谱中逐条提取窗口净面积，供真值对比图使用。"""
    lib = cfgmod.gamma_library(cfg)
    out = []
    for eg, I in (lines if lines is not None else lib[nuclide]):
        if eg <= 0.0 or eg >= E[-1]:
            continue
        out.append(dict(nuclide=nuclide, E_keV=round(float(eg), 3),
                        intensity_per_decay=round(float(I), 6),
                        area=round(_window_area(E, y, float(eg), cfg), 2)))
    return out


def _mca_fields(cfg, target):
    """真值记录里的多道轴与缩放字段，谱与源强标度同步放大。"""
    mca = cfgmod.mca_scale_factor(cfg)
    return dict(mca_scale_factor=mca,
                mca_channels=cfgmod.n_channels(cfg),
                mca_bin_keV=cfgmod.bin_keV(cfg),
                mca_peak_counts=float(target) * mca)


def import_calibration_spectrum(cfg, rec):
    """生成单个刻度谱及其真值记录。"""
    name = rec["nuclide"]
    target = float(rec["target_peak_counts"])
    E, y, info = _scaled_spectrum(cfg, name, 1.0, target)
    truth = dict(
        components={name: round(info["activity"], 3)},
        relative_components={name: 1.0},
        target_peak_counts=target,
        seed=0,
        lines=_truth_lines(cfg, name, E, y),
        fit_hint_keV=list(rec["lines_keV"]),
        spectrum_id=rec["id"],
        purpose="calibration",
        source=cfg["geant4"]["primary_histogram"],
        geant4_files=[info["geant4_file"]],
        normalization={name: info},
        **_mca_fields(cfg, target)
    )
    return E, y, truth


def import_scene_spectrum(cfg, rec):
    """生成场景谱，单核素直接取谱，多核素按相对强度线性叠加。"""
    E = cfgmod.energy_axis(cfg)
    total = np.zeros_like(E, dtype=float)
    components, norms, lines, files = {}, {}, [], []
    target = float(rec["target_peak_counts"])
    for name, rel in rec["components"].items():
        Ei, yi, info = _scaled_spectrum(cfg, name, float(rel), target)
        total += yi
        components[name] = round(info["activity"], 3)
        norms[name] = info
        files.append(info["geant4_file"])
        lines.extend(_truth_lines(cfg, name, Ei, yi))
    truth = dict(
        components=components,
        relative_components=dict(rec["components"]),
        target_peak_counts=target,
        seed=0,
        lines=sorted(lines, key=lambda r: r["E_keV"]),
        scene_id=rec["id"],
        kind=rec["kind"],
        purpose="deconvolution and identification",
        source=cfg["geant4"]["primary_histogram"],
        geant4_files=files,
        normalization=norms,
        **_mca_fields(cfg, target)
    )
    return E, total, truth


def efficiency_rows(cfg):
    """把 Geant4 效率曲线插值到配置能量点，写成八列格式。

    Geant4 表给的是全相互作用本征效率与绝对效率，另给本征全能峰效率。
    全能峰绝对效率用本征全能峰效率乘几何份额折算，与刻度反推的 eps_hat
    同量纲，供效率拟合对照图使用。质量衰减系数列外部表未提供，置零。
    """
    src = io.read_table(cfgmod.geant4_efficiency_path(cfg),
                        ["E_keV", "eps_total_intrinsic",
                         "eps_total_absolute", "eps_photo_signal"])
    Es = np.array([float(r["E_keV"]) for r in src])
    intr = np.array([float(r["eps_total_intrinsic"]) for r in src])
    abso = np.array([float(r["eps_total_absolute"]) for r in src])
    photo = np.array([float(r["eps_photo_signal"]) for r in src])
    geom = np.divide(abso, intr, out=np.zeros_like(abso), where=intr > 0)
    full = photo * geom
    target = np.asarray(cfg["pipeline"]["efficiency"]["curve_keV"], float)

    def interp(values):
        good = (Es > 0) & (values > 0)
        return np.exp(np.interp(np.log(np.maximum(target, 1.0)),
                                np.log(Es[good]), np.log(values[good])))

    v_intr, v_abso, v_full = interp(intr), interp(abso), interp(full)
    return [(float(e), 0.0, 0.0, 0.0, float(v_intr[i]), 1.0,
             float(v_abso[i]), float(v_full[i]))
            for i, e in enumerate(target)]
