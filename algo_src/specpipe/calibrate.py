"""阶段二：能量刻度与响应矩阵构建。

输入多个能谱的拟合结果与对应的已知能量、源强标度，输出四类结果：

  能量刻度      拟合中心对标称能量的一次多项式与残差
  峰形系数      a 的三次多项式，nu、m、峰位偏移的一次多项式
  响应矩阵      由解析峰形逐列生成的 n 乘 n 矩阵，列和为一
  效率拟合      由各刻度线净面积与源强反推的相对效率样点及 log E 多项式

尺度 a 不直接取逐峰拟合值。逐峰拟合的 a 在低能段受强康普顿本底影响，在
重叠线组里又被共享约束拉平，用少量带噪样本拟三次多项式会在样本之间
产生明显振荡。外部 Geant4 谱的展宽模型已在 config/pipeline.json 中给出，
故 a 由 FWHM(E) 解析确定后写成三次多项式。对称峰形模式下 nu 与 m 是
配置常量，刻度谱只负责拟合 a、峰位偏移与效率曲线；完整模式下还拟合
偏度 nu 与峰度 m。拟合、刻度、响应矩阵共用 physics.peak_eps 给出的
不对称参数，避免三处峰形口径不一致。
"""

import numpy as np

from . import config as cfgmod
from . import physics


def collect_points(cfg, fit_records, truths):
    """把多个拟合结果整理成刻度样点表。"""
    lib = cfgmod.gamma_library(cfg)
    points = []
    for rec in cfgmod.calibration_spectra(cfg):
        sid = rec["id"]
        fit = fit_records[sid]
        truth = truths[sid]
        act = truth["components"][rec["nuclide"]]
        intensity = dict((round(e, 2), I) for e, I in lib[rec["nuclide"]])
        for peak in fit["peaks"]:
            hint = peak["hint_keV"]
            if hint not in [round(e, 2) for e in rec["lines_keV"]]:
                continue
            if peak["chi2_red"] > float(cfg["pipeline"]["fit"]["chi2_max"]):
                continue
            I = intensity.get(round(hint, 2))
            if I is None or I <= 0 or peak["area"] <= 0:
                continue
            eps_hat = peak["area"] / (act * I)
            s_eps_hat = float(peak["s_area"]) / (act * I)
            points.append(dict(
                spectrum_id=sid, nuclide=rec["nuclide"],
                E_nominal_keV=float(hint), E_fit_keV=float(peak["center_keV"]),
                s_E_keV=float(peak["s_center_keV"]),
                area=float(peak["area"]), s_area=float(peak["s_area"]),
                a=float(peak["a"]), s_a=float(peak["s_a"]),
                nu=float(peak["nu"]), s_nu=float(peak["s_nu"]),
                m=float(peak["m"]), s_m=float(peak["s_m"]),
                shift_keV=float(peak["center_keV"] - hint),
                s_shift_keV=float(peak["s_center_keV"]),
                fwhm_keV=float(peak["fwhm_keV"]),
                s_fwhm_keV=float(peak["s_fwhm_keV"]),
                relative_resolution=float(peak["fwhm_keV"] / hint),
                s_relative_resolution=float(peak["s_fwhm_keV"] / hint),
                chi2_red=float(peak["chi2_red"]),
                activity=float(act), intensity_per_decay=float(I),
                eps_hat=float(eps_hat), s_eps_hat=s_eps_hat,
            ))
    if len(points) < 4:
        raise RuntimeError("有效刻度样点不足 4 个，无法构建响应矩阵")
    return points


def build_energy_response(cfg, points):
    E = np.array([p["E_nominal_keV"] for p in points])
    C = np.array([p["E_fit_keV"] for p in points])
    deg = int(cfg["pipeline"]["calibration"]["energy_fit_degree"])
    ecoef = np.polyfit(E, C, deg).tolist()
    resid = C - np.polyval(ecoef, E)

    cal = cfg["pipeline"]["calibration"]
    r = cfg["pipeline"]["resolution"]
    coef = {}
    for key in ["nu", "m", "shift"]:
        v = np.array([p[key if key != "shift" else "shift_keV"] for p in points])
        coef[key] = np.polyfit(E, v, int(cal["shape_poly_degree"])).tolist()

    eps = physics.peak_eps(cfg)
    lo, hi = cal["a_fit_range_keV"]
    grid = np.linspace(float(lo), float(hi), int(cal["a_fit_points"]))
    nu = np.clip(np.polyval(coef["nu"], grid), 0.0, 5.0)
    m = np.clip(np.polyval(coef["m"], grid), 1.7, 40.0)
    fac = np.array([physics.width_factor(float(a), float(b), eps) for a, b in zip(nu, m)])
    coef["a"] = np.polyfit(grid, physics.fwhm(grid, cfg) / fac,
                           int(cal["a_poly_degree"])).tolist()

    check = []
    for e in [59.5, 122.06, 661.66, 1173.23, 1332.49,
              cfgmod.axis_max_keV(cfg)]:
        fw = float(physics.fwhm(e, cfg))
        check.append(dict(E_keV=e, fwhm_keV=round(fw, 4),
                          relative=round(fw / e, 5)))
    return dict(
        energy_calibration=dict(model="拟合中心对标称能量的多项式",
                                coefficients=ecoef,
                                residual_keV=[round(float(x), 4) for x in resid],
                                max_abs_residual_keV=round(float(np.max(np.abs(resid))), 4)),
        fwhm_model=dict(
            model=r["model"], source=r["source"],
            anchors_keV=r["anchors_keV"],
            anchors_relative_fwhm=r["anchors_relative_fwhm"],
            fano=r["fano"], pair_energy_eV=r["pair_energy_eV"],
            noise_fwhm_keV_low=r["noise_fwhm_keV_low"],
            check_points=check),
        shape_coefficients=coef,
        calibration_points=points,
        n_points=len(points),
        pearson4_eps=eps,
    )


def build_efficiency_fit(cfg, points):
    E = np.array([p["E_nominal_keV"] for p in points])
    eps = np.array([p["eps_hat"] for p in points])
    good = (E > 40.0) & (eps > 0.0)
    ref = 100.0
    deg = int(cfg["pipeline"]["calibration"]["efficiency_poly_degree"])
    coef = np.polyfit(np.log(E[good] / ref), np.log(eps[good]), deg)
    pred = np.exp(np.polyval(coef, np.log(E[good] / ref)))
    return dict(
        model="log(eps) 对 log(E/E_ref) 的多项式",
        logE_poly=[float(x) for x in coef],
        E_ref_keV=ref,
        samples=[dict(E_keV=p["E_nominal_keV"], eps_hat=p["eps_hat"],
                      s_eps_hat=p["s_eps_hat"],
                      eps_fit=float(np.exp(np.polyval(coef, np.log(p["E_nominal_keV"] / ref)))))
                 for p in points],
        max_relative_deviation=round(float(np.max(np.abs(pred / eps[good] - 1.0))), 4),
        valid_range_keV=[float(E[good].min()), float(E[good].max())],
    )


def build_response(cfg, energy_response):
    """按解析峰形逐列生成响应矩阵，列和归一为 1。"""
    E = cfgmod.energy_axis(cfg)
    n = len(E)
    b = cfgmod.bin_keV(cfg)
    eps = physics.peak_eps(cfg)
    a, nu, m, shift = physics.shape_from_coeff(energy_response["shape_coefficients"], E, cfg)
    S = np.zeros((n, n), dtype=np.float32)
    for j, eg in enumerate(E):
        width = max(6.0 * float(physics.fwhm(eg, cfg)), 12.0)
        lo = max(0, int((eg - width - 0.5 * b) / b))
        hi = min(n, int((eg + width - 0.5 * b) / b) + 1)
        if hi <= lo:
            continue
        col = physics.pearson4_shape(E[lo:hi], eg + shift[j], a[j], nu[j], m[j], eps)
        s = col.sum()
        if s > 0:
            S[lo:hi, j] = (col / s).astype(np.float32)
    return S


def calibrate(cfg, fit_records, truths):
    points = collect_points(cfg, fit_records, truths)
    energy_response = build_energy_response(cfg, points)
    efficiency_fit = build_efficiency_fit(cfg, points)
    S = build_response(cfg, energy_response)
    return energy_response, efficiency_fit, S
