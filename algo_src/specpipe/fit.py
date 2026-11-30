"""阶段一：能谱拟合。

输入两列 x,y 谱数据，输出每个峰的中心值及其不确定度、净面积与峰形参数。

外部 Geant4 谱由高斯卷积展宽得到，峰形对称。配置 fit.peak_shape 取
symmetric 时，扰动 Pearson-IV 的不对称参数 nu 与 eps 固定为零，峰度 m
固定为 symmetric_m，尺度 a 与整体峰位偏移由谱拟合，形状在峰区逼近高斯。
取 pearson4 时退回论文式 (1) 的完整参数拟合，用于方法复现对照。

    S(xi) = (1 + xi^2)^(-m) (1 - eps arctan(xi)) exp(-nu arctan(xi))
    xi    = (x - mu) / a
    peak  = area * S / sum(S)
    bkg   = b0 + b1 u + b2 u^2,  u = (x - xc) / 100

相距不足 5 倍半高宽的峰归为一组，共享尺度与整体峰位偏移，各自独立面积。
组内落在拟合窗附近的弱库线一并建模，否则弱线尾部会把强线的形状参数
带偏。拟合窗在低能侧取 1.8 倍半高宽、高能侧取 3.0 倍半高宽，把外部
谱的低能拖尾与逃逸伴峰留在窗外；窗口内本底用二次多项式，并逐线给出
连续谱形状列吸收康普顿台阶。

外部谱是无统计涨落的期望值谱，拟合权重在泊松项之外按配置比例加入模型
失配项。拟合输出的中心值由整体峰位偏移加到库线能量上得到，能量刻度
环节用该中心值与标称能量作差求刻度残差。各量的标准不确定度取雅可比
矩阵伪逆的对角元，半高宽的不确定度按尺度参数传播。curves 字段保存
重建拟合曲线与本底所需的全部参数，绘图端不再重复拟合。
"""

import numpy as np
from scipy.optimize import least_squares
from scipy.signal import find_peaks

from . import config as cfgmod
from . import physics


def auto_candidates(cfg, x, y):
    """未知核素时的自动寻峰，返回按能量排序的候选中心。"""
    y = np.asarray(y, float)
    floor = float(np.median(y))
    prom = max(0.02 * float(y.max()), 5.0 * np.sqrt(max(float(y.max()), 1.0)))
    idx, _ = find_peaks(y, prominence=prom, distance=4)
    out = []
    for i in idx:
        if i == 0 or i >= len(y) - 1 or y[i] < floor:
            continue
        y0, y1, y2 = y[i - 1], y[i], y[i + 1]
        den = y0 - 2.0 * y1 + y2
        dv = 0.5 * (y0 - y2) / den if abs(den) > 1e-12 else 0.0
        e = float(x[i] + np.clip(dv, -1.0, 1.0) * (x[1] - x[0]))
        if e >= float(cfg["pipeline"]["deconvolution"]["min_energy_keV"]):
            out.append(e)
    return sorted(out)


def _groups(cfg, energies):
    p = cfg["pipeline"]["fit"]
    out = []
    for e in sorted(energies):
        fw = float(physics.fwhm(e, cfg))
        if out and e - out[-1][-1] < float(p["group_fwhm"]) * fw:
            out[-1].append(float(e))
        else:
            out.append([float(e)])
    return out


def _model_lines(cfg, nuclide, group, lo, hi):
    """组内待建模的库线，含提示线与落在窗口附近的弱库线。"""
    lines = sorted(set(float(x) for x in group))
    if nuclide:
        lib = cfgmod.gamma_library(cfg)
        if nuclide in lib:
            fw = float(physics.fwhm(np.mean(group), cfg))
            for eg, _ in lib[nuclide]:
                if lo - 2.0 * fw < eg < hi + 2.0 * fw and eg not in lines:
                    lines.append(float(eg))
    return sorted(lines)


def _fit_group(cfg, x, y, group, nuclide, group_id):
    p = cfg["pipeline"]["fit"]
    symmetric = str(p.get("peak_shape", "pearson4")) == "symmetric"
    eps = physics.peak_eps(cfg)
    nu_fixed, m_fixed, _ = physics.symmetric_shape_params(cfg)
    fw = float(physics.fwhm(np.mean(group), cfg))
    # 外部 Geant4 谱在低能侧带电荷收集拖尾与 Cd/Te K 逃逸伴峰，这些结构
    # 属于响应矩阵与本底，不属全能峰核。低能侧取较窄窗口，高能侧保留
    # 足够道数以约束二次本底。window_fwhm 保留为两侧统一的兼容取值。
    w_low = float(p.get("window_fwhm_low", p.get("window_fwhm", 3.2)))
    w_high = float(p.get("window_fwhm_high", p.get("window_fwhm", 3.2)))
    lo, hi = group[0] - w_low * fw, group[-1] + w_high * fw
    sel = (x >= lo) & (x <= hi)
    xx, yy = x[sel], y[sel]
    lines = _model_lines(cfg, nuclide, group, lo, hi)
    n = len(lines)
    if len(xx) < 12 or n == 0:
        return [], None
    # 康普顿边在拟合窗内形成平滑台阶，低次多项式本底无法吸收。逐线构造
    # 近似的连续谱形状列，幅度作为自由参数，避免台阶把峰形参数和峰净面积
    # 带偏。241Am 的康普顿边落在 48.3 keV，正处在其拟合窗内。
    edge_w_base = float(cfg["pipeline"]["simulation"]["compton_edge_width_keV"])
    cont_cols = []
    for eg in lines:
        edge = physics.compton_edge_keV(eg)
        ew = max(0.08 * edge, edge_w_base)
        ramp = 0.35 + 0.65 * np.minimum(xx / max(edge, 1.0), 1.0)
        taper = 0.5 * (1.0 - np.tanh((xx - edge) / ew))
        cont_cols.append(np.maximum(ramp * taper / max(edge, 1.0), 0.0))
    xc = float(np.mean(group))
    u = (xx - xc) / 100.0
    mismatch = float(p.get("model_mismatch_fraction", 0.0))
    sigma = np.sqrt(np.maximum(yy, 1.0)
                    + (mismatch * np.maximum(yy, 0.0)) ** 2)
    b0 = float(np.median(np.concatenate([yy[:5], yy[-5:]])))
    seed_nu, seed_m = ((nu_fixed, m_fixed) if symmetric else (1.1, 3.0))
    a0 = fw / physics.width_factor(seed_nu, seed_m, eps)
    amp0 = []
    for eg in lines:
        m = np.abs(xx - eg) < 0.8 * fw
        amp0.append(max(float(np.sum(yy[m] - b0)), 10.0) if m.any() else 10.0)

    n2 = 2 * n

    def residual(q):
        areas = q[:n]
        steps = q[n:n2]
        if symmetric:
            a, shift, c0, c1, c2 = q[n2:]
            nu, m = nu_fixed, m_fixed
        else:
            a, nu, m, shift, c0, c1, c2 = q[n2:]
        if a <= 0.0 or m <= 1.5:
            return np.full(len(xx), 1e6)
        model = c0 + c1 * u + c2 * u * u
        for k, eg in enumerate(lines):
            sh = physics.pearson4_shape(xx, eg + shift, a, nu, m, eps)
            s = sh.sum()
            if s <= 0.0:
                return np.full(len(xx), 1e6)
            model = model + areas[k] * sh / s + steps[k] * cont_cols[k]
        return (model - yy) / sigma

    if symmetric:
        q0 = amp0 + [0.55 * v for v in amp0] + [a0, 0.0, b0, 0.0, 0.0]
        lb = [0.0] * n2 + [0.5, -8.0, 0.0, -1e4, -1e4]
        ub = [1e14] * n2 + [12.0 * fw, 8.0, 1e8, 1e4, 1e4]
    else:
        q0 = (amp0 + [0.55 * v for v in amp0]
              + [a0, 1.1, 3.0, 0.0, b0, 0.0, 0.0])
        lb = [0.0] * n2 + [0.5, 0.0, 1.6, -8.0, 0.0, -1e4, -1e4]
        ub = [1e14] * n2 + [12.0 * fw, 5.0, 40.0, 8.0, 1e8, 1e4, 1e4]
    try:
        res = least_squares(residual, q0, bounds=(lb, ub),
                            max_nfev=int(p["max_nfev"]))
    except Exception:
        return [], None
    if not res.success:
        return [], None
    q = res.x
    cov = np.linalg.pinv(res.jac.T @ res.jac)
    chi2 = float(np.sum(res.fun ** 2) / max(len(xx) - len(q), 1))
    if symmetric:
        a, shift, c0, c1, c2 = (float(v) for v in q[n2:n2 + 5])
        nu, m = nu_fixed, m_fixed
        i_shift = n2 + 1
    else:
        a, nu, m, shift, c0, c1, c2 = (float(v) for v in q[n2:n2 + 7])
        i_shift = n2 + 3

    # 半高宽为 a 与 width_factor(nu, m, eps) 之积。对称模式只有 a 参与
    # 传播；完整模式用中心差分求 nu、m 的雅可比，再按协方差子块传播。
    w0 = physics.width_factor(nu, m, eps)
    s_a = float(np.sqrt(max(cov[n2, n2], 0.0)))
    s_shift = float(np.sqrt(max(cov[i_shift, i_shift], 0.0)))
    if symmetric:
        s_fwhm = w0 * s_a
        s_nu = s_m = 0.0
    else:
        h = 1.0e-3
        dw_dnu = (physics.width_factor(nu + h, m, eps)
                  - physics.width_factor(nu - h, m, eps)) / (2.0 * h)
        dw_dm = (physics.width_factor(nu, m + h, eps)
                 - physics.width_factor(nu, m - h, eps)) / (2.0 * h)
        J = np.array([w0, a * dw_dnu, a * dw_dm])
        ix = [n2, n2 + 1, n2 + 2]
        C3 = cov[np.ix_(ix, ix)]
        s_fwhm = float(np.sqrt(max(float(J @ C3 @ J), 0.0)))
        s_nu = float(np.sqrt(max(cov[n2 + 1, n2 + 1], 0.0)))
        s_m = float(np.sqrt(max(cov[n2 + 2, n2 + 2], 0.0)))

    out = []
    for eg in group:
        if eg not in lines:
            continue
        k = lines.index(eg)
        out.append(dict(
            center_keV=round(float(eg + shift), 4),
            s_center_keV=round(s_shift, 4),
            hint_keV=round(float(eg), 3),
            area=round(float(q[k]), 2),
            s_area=round(float(np.sqrt(max(cov[k, k], 0.0))), 2),
            a=round(a, 5), s_a=round(s_a, 5),
            nu=round(nu, 5), s_nu=round(s_nu, 5),
            m=round(m, 5), s_m=round(s_m, 5),
            eps=eps,
            fwhm_keV=round(a * w0, 4),
            s_fwhm_keV=round(s_fwhm, 4),
            chi2_red=round(chi2, 3),
            background=dict(center_keV=round(xc, 3),
                            b0=round(c0, 3), b1=round(c1, 3), b2=round(c2, 3),
                            continuum_amplitudes=[round(float(v), 1)
                                                  for v in q[n:n2]]),
            group=group_id,
        ))
    # 拟合曲线的完整参数随拟合结果一起落盘，绘图端据此重建总模型与本底，
    # 不在绘图层重新做拟合。
    curve = dict(group=group_id, lo=float(lo), hi=float(hi),
                 lines=[float(v) for v in lines],
                 areas=[float(v) for v in q[:n]],
                 continuum_amplitudes=[float(v) for v in q[n:n2]],
                 a=a, nu=nu, m=m, shift=shift, eps=eps,
                 center_keV=float(xc), background=[c0, c1, c2],
                 chi2_red=float(chi2))
    return out, curve


def fit_spectrum(cfg, x, y, hint_energies=None, nuclide=None):
    """输入谱 x,y，输出拟合结果字典。hint_energies 为空时自动寻峰。"""
    x = np.asarray(x, float)
    y = np.asarray(y, float)
    auto = hint_energies is None or len(hint_energies) == 0
    hints = auto_candidates(cfg, x, y) if auto else [float(e) for e in hint_energies]
    peaks, curves = [], []
    for gid, group in enumerate(_groups(cfg, hints)):
        fitted, curve = _fit_group(cfg, x, y, group, nuclide, gid)
        peaks.extend(fitted)
        if curve is not None:
            curves.append(curve)
    peaks.sort(key=lambda r: r["center_keV"])
    model = ("对称近高斯 Pearson-IV 峰形加二次本底"
             if cfg["pipeline"]["fit"].get("peak_shape") == "symmetric"
             else "扰动 Pearson-IV 峰形加二次本底，eps 固定")
    return dict(
        input="", nuclide=nuclide or "",
        model=model,
        peak_search="自动寻峰" if auto else "刻度清单提示能量",
        n_peaks=len(peaks), peaks=peaks, curves=curves,
    )
