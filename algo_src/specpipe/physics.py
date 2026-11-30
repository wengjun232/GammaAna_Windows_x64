"""探测器响应模型与峰形。

能量分辨率采用 Geant4 11.4.3 的分段 FWHM 平方模型，与导入的 hSmear 谱
所用展宽参数完全一致：Fano 项加常数电子学噪声与收集不均匀项构成低能段，
59.54 keV 处 6%、122.06 keV 处 5%、661.66 keV 处 1.487% 三个锚点之间
按 FWHM 平方线性插值，最高锚点以上按第二段斜率加 Fano 项外推。

峰形沿用论文式 (1) 的扰动 Pearson-IV。本文件余下的效率解析模型取自 NIST
XCOM 派生锚点，已由 data/Geant4sim/efficiency_curve.csv 取代，保留作
历史对照，流水线不再调用。
"""

import numpy as np

_GL_T, _GL_W = np.polynomial.legendre.leggauss(200)
_GL_PHI = _GL_T * (np.pi / 2.0)
_GL_W = _GL_W * (np.pi / 2.0)
_GL_COS = np.cos(_GL_PHI)


# ---------------------------------------------------------------- 分辨率

def fwhm2_piecewise(E, cfg):
    """Geant4 分段 FWHM 平方模型，返回 FWHM 的平方，单位为 keV 的平方。"""
    p = cfg["pipeline"]["resolution"]
    E = np.maximum(np.asarray(E, float), 0.0)
    k2 = 2.3548200450309493 ** 2
    cf = k2 * float(p["fano"]) * float(p["pair_energy_eV"]) / 1000.0
    e1, e2, e3 = [float(x) for x in p["anchors_keV"]]
    r1, r2, r3 = [float(x) for x in p["anchors_relative_fwhm"]]
    f1, f2, f3 = e1 * r1, e2 * r2, e3 * r3
    nlow = float(p["noise_fwhm_keV_low"])
    alow2 = (f1 * f1 - cf * e1 - nlow * nlow) / (e1 * e1)
    s1 = (f2 * f2 - f1 * f1) / (e2 - e1)
    s2 = (f3 * f3 - f2 * f2) / (e3 - e2)
    return np.maximum(np.where(
        E <= e1, cf * E + nlow * nlow + alow2 * E * E,
        np.where(E <= e2, f1 * f1 + s1 * (E - e1),
                 np.where(E <= e3, f2 * f2 + s2 * (E - e2),
                          f3 * f3 + (s2 + cf) * (E - e3)))), 0.01)


def fwhm(E, cfg):
    return np.sqrt(fwhm2_piecewise(E, cfg))


def fwhm_relative(E, cfg):
    return fwhm(E, cfg) / np.maximum(np.asarray(E, float), 1.0)


# ---------------------------------------------------------------- 峰形

def peak_eps(cfg):
    """峰形不对称参数，拟合、刻度、响应矩阵与绘图层共用一个口径。

    外部 Geant4 谱经高斯卷积展宽，fit.peak_shape 取 symmetric 时 eps 固定
    为零；完整模式取 fit.eps_fixed，与 detector.pearson4_eps 数值一致。
    """
    p = cfg["pipeline"]["fit"]
    if str(p.get("peak_shape", "pearson4")) == "symmetric":
        return 0.0
    return float(p.get("eps_fixed",
                       cfg["pipeline"]["detector"]["pearson4_eps"]))


def symmetric_shape_params(cfg):
    """对称模式的固定峰形参数，nu 与 eps 为零，m 由配置给出。"""
    return 0.0, float(cfg["pipeline"]["fit"].get("symmetric_m", 25.0)), 0.0

def pearson4_norm(nu, m, eps):
    """扰动 Pearson-IV 在全实轴上的积分，换元 xi = tan(phi) 后高斯求积。"""
    y = (_GL_COS ** (2.0 * m - 2.0)
         * (1.0 - eps * _GL_PHI)
         * np.exp(-nu * _GL_PHI))
    return float(np.dot(_GL_W, y))


def pearson4_shape(x, mu, a, nu, m, eps):
    xi = (np.asarray(x, float) - mu) / a
    y = (1.0 + xi ** 2) ** (-m)
    y *= (1.0 - eps * np.arctan(xi))
    y *= np.exp(-nu * np.arctan(xi))
    return np.maximum(y, 0.0)


def pearson4_peak(x, area, mu, a, nu, m, eps):
    """面积严格等于 area 的峰形，与 WSL fit_pack.py 的 peak 定义一致。"""
    return area * pearson4_shape(x, mu, a, nu, m, eps) / (a * pearson4_norm(nu, m, eps))


def width_factor(nu, m, eps, n=20001):
    """半高宽与尺度 a 之比。峰形不对称，峰值不在 xi = 0。"""
    xi = np.linspace(-10.0, 10.0, n)
    y = pearson4_shape(xi, 0.0, 1.0, nu, m, eps)
    half = 0.5 * float(y.max())
    idx = np.flatnonzero(y >= half)
    if len(idx) < 2 or idx[0] == 0 or idx[-1] >= n - 1:
        return 2.0 * np.sqrt(2.0 ** (1.0 / m) - 1.0)
    i0, i1 = int(idx[0]), int(idx[-1])
    xl = xi[i0 - 1] + (half - y[i0 - 1]) / (y[i0] - y[i0 - 1]) * (xi[i0] - xi[i0 - 1])
    xr = xi[i1] + (half - y[i1]) / (y[i1 + 1] - y[i1]) * (xi[i1 + 1] - xi[i1])
    return float(xr - xl)


def true_shape(E, cfg):
    """峰形族图使用的参考峰形参数，与响应矩阵采用同一套形状口径。"""
    E = float(E)
    eps = peak_eps(cfg)
    if str(cfg["pipeline"]["fit"].get("peak_shape", "pearson4")) == "symmetric":
        nu, m, _ = symmetric_shape_params(cfg)
        shift = 0.0
    else:
        nu = 1.10 + 0.00025 * E
        m = 3.20 - 0.00035 * E
        shift = -0.25 - 0.00012 * E
    a = float(fwhm(E, cfg)) / width_factor(nu, m, eps)
    return a, nu, m, shift


def shape_from_coeff(coeff, E, cfg):
    """由刻度得到的多项式系数求任意能量处的峰形参数。"""
    E = np.asarray(E, float)
    a = np.clip(np.polyval(coeff["a"], E), 0.8, 200.0)
    nu = np.clip(np.polyval(coeff["nu"], E), 0.0, 5.0)
    m = np.clip(np.polyval(coeff["m"], E), 1.7, 40.0)
    shift = np.clip(np.polyval(coeff["shift"], E), -4.0, 4.0)
    return a, nu, m, shift


# ---------------------------------------------------------------- 效率模型

def _loglog_interp(E, anchors, power_low, power_high):
    a = np.asarray(anchors, float)
    xs, ys = np.log(a[:, 0]), np.log(a[:, 1])
    le = np.log(np.maximum(np.asarray(E, float), 1.0))
    ly = np.interp(le, xs, ys)
    ly = np.where(le < xs[0], ys[0] + power_low * (le - xs[0]), ly)
    ly = np.where(le > xs[-1], ys[-1] + power_high * (le - xs[-1]), ly)
    return np.exp(ly)


def mass_attenuation(E, cfg):
    p = cfg["pipeline"]["efficiency"]
    pe = _loglog_interp(E, p["anchor_mu_pe_rho"],
                        p["photoelectric_power_low"], p["photoelectric_power_high"])
    ac = np.asarray(p["anchor_mu_compton_rho"], float)
    slope = (np.log(ac[-1, 1]) - np.log(ac[0, 1])) / (np.log(ac[-1, 0]) - np.log(ac[0, 0]))
    compton = _loglog_interp(E, ac, 0.0, -0.70 if slope > -0.70 else slope)
    ar = np.asarray(p["anchor_mu_rayleigh_rho"], float)
    rayleigh = ar[0, 1] * (np.maximum(np.asarray(E, float), 1.0) / ar[0, 0]) ** p["rayleigh_power"]
    total = pe + compton + rayleigh
    return pe, compton, rayleigh, total


def window_transmission(E, cfg):
    p = cfg["pipeline"]["efficiency"]["window"]
    e0 = float(p["E0_keV"])
    return np.exp(-(e0 / np.maximum(np.asarray(E, float), 1e-3)) ** 3)


def geometry_factor(cfg):
    """点源在探测器灵敏面上的立体角份额。"""
    d = cfg["pipeline"]["detector"]
    r_cm = float(d["source_distance_mm"]) / 10.0
    return float(d["active_area_cm2"]) / (4.0 * np.pi * r_cm ** 2)


def efficiency_model(E, cfg):
    """返回效率曲线各列的字典，列定义见 io.SCHEMA。"""
    E = np.asarray(E, float)
    rho = float(cfg["pipeline"]["detector"]["density_g_cm3"])
    d_cm = float(cfg["pipeline"]["detector"]["thickness_mm"]) / 10.0
    pe, compton, rayleigh, total = mass_attenuation(E, cfg)
    mu_pe, mu_c, mu_r, mu_tot = (rho * x for x in (pe, compton, rayleigh, total))
    p_int = 1.0 - np.exp(-mu_tot * d_cm)
    f_pe = mu_pe / np.maximum(mu_tot, 1e-12)
    cc = float(cfg["pipeline"]["efficiency"]["charge_collection"])
    window = window_transmission(E, cfg)
    eps_int = p_int * f_pe * cc
    eps_abs = eps_int * window * geometry_factor(cfg)
    eps_sim = float(cfg["pipeline"]["efficiency"]["sim_norm"]) * eps_int * window
    return dict(E_keV=E, mu_pe_per_cm=mu_pe, mu_compton_per_cm=mu_c,
                mu_total_per_cm=mu_tot, eps_intrinsic=eps_int,
                eps_window=window, eps_absolute=eps_abs, eps_sim=eps_sim)


def efficiency_curve_rows(cfg):
    E = np.asarray(cfg["pipeline"]["efficiency"]["curve_keV"], float)
    m = efficiency_model(E, cfg)
    order = ["E_keV", "mu_pe_per_cm", "mu_compton_per_cm", "mu_total_per_cm",
             "eps_intrinsic", "eps_window", "eps_absolute", "eps_sim"]
    return [tuple(m[k][i] for k in order) for i in range(len(E))]


def eps_sim_factory(cfg, path):
    """从效率曲线 CSV 插值出归一化效率函数，导入层已不再调用。"""
    from . import io
    E, eps = io.read_efficiency_curve(path)

    def fn(e):
        return np.interp(np.asarray(e, float), E, eps)
    return fn


def eff_fit_factory(record):
    """从刻度输出的效率拟合参数重建效率函数。"""
    coef = np.asarray(record["logE_poly"], float)
    ref = float(record["E_ref_keV"])

    def fn(e):
        e = np.maximum(np.asarray(e, float), 1.0)
        return np.exp(np.polyval(coef, np.log(e / ref)))
    return fn


def compton_edge_keV(eg):
    return eg / (1.0 + 2.0 * eg / 511.0)
