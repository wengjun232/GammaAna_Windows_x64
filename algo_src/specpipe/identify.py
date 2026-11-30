"""阶段四：核素识别。

输入解谱得到的谱表，输出推测的核素、置信度与探测到的强度。算法不读取
原始能谱、响应矩阵或谱真值。效率拟合曲线与核素库是静态先验资源，由
config 目录与刻度产物提供。

识别是带不确定度约束的非负稀疏线性逆问题。M[i,j] 为核素 j 的各条库线
按发射几率、效率与峰形权重折算到观测峰 i 上的期望面积系数。先用 L1
惩罚的 FISTA 选候选子集，再在子集上无惩罚重估以去掉 L1 收缩偏差，用
协方差算 z 值并逐个剪枝。最后做强线覆盖复核，把只靠一条重叠线混入、
其余强线全部缺失的候选剔除。

单个峰对上某条库线不构成识别依据。输出同时给出未解释峰清单与高度相关
的不可分辨候选组，供人工复核。
"""

import math
from bisect import bisect_left

import numpy as np

from . import config as cfgmod
from . import physics


def index_library(lib):
    lines = sorted((float(eg), name, float(I))
                   for name, ls in lib.items() for eg, I in ls)
    return lines, [r[0] for r in lines], {n: j for j, n in enumerate(lib)}


def build_matrix(cfg, peaks, sE, eff, lib):
    p = cfg["pipeline"]["identification"]
    lines, elib, col = index_library(lib)
    M = np.zeros((len(peaks), len(lib)))
    for i, E in enumerate(peaks):
        sigma = np.hypot(sE[i], 0.15 * physics.fwhm(E, cfg))
        width = max(float(p["k_window"]) * sigma, float(p["floor_keV"]))
        lo = bisect_left(elib, E - width)
        hi = bisect_left(elib, E + width)
        for eg, name, I in lines[lo:hi]:
            shape = max(float(physics.fwhm(eg, cfg)) / 2.355, 0.3)
            weight = np.exp(-0.5 * ((E - eg) / shape) ** 2)
            M[i, col[name]] += I * float(eff(eg)) * weight
    return M, list(lib)


def sparse_nnls(X, y, lam=0.0, n_iter=4000):
    L = max(float(np.linalg.eigvalsh(X.T @ X)[-1]), 1e-12)
    u = np.zeros(X.shape[1])
    z = u.copy()
    t = 1.0
    for _ in range(n_iter):
        grad = X.T @ (X @ z - y)
        u_new = np.maximum(z - (grad + lam) / L, 0.0)
        t_new = (1.0 + np.sqrt(1.0 + 4.0 * t * t)) / 2.0
        z = u_new + ((t - 1.0) / t_new) * (u_new - u)
        u, t = u_new, t_new
    return u


def _covered(cfg, peaks, eff, lib, name):
    p = cfg["pipeline"]["identification"]
    lines = lib[name]
    ref = max(I * float(eff(eg)) for eg, I in lines)
    visible = [(eg, I * float(eff(eg)) / ref) for eg, I in lines
               if I * float(eff(eg)) / ref >= float(p["visible_fraction"])]
    if len(visible) < 3:
        return True
    hit = 0
    for eg, _ in visible:
        win = max(3.0 * np.hypot(0.3, 0.15 * physics.fwhm(eg, cfg)), 1.0)
        if np.any(np.abs(peaks - eg) < win):
            hit += 1
    return hit / len(visible) >= float(p["missing_check"])


def identify(cfg, peak_table, efficiency_fit, lib=None, applications=None):
    """输入谱表字典，输出结构化识别结果。

    applications 为应用场景标签列表，交由 identification_library 取子集；
    直接传入 lib 时该参数不生效，便于外部做库规模的对照实验。
    """
    p = cfg["pipeline"]["identification"]
    lib = (cfgmod.identification_library(cfg, applications) if lib is None
           else lib)
    peaks_raw = np.asarray(peak_table["E"], float)
    area_raw = np.asarray(peak_table["area"], float)
    sA_raw = np.asarray(peak_table["sA"], float)
    sE_raw = np.asarray(peak_table["sE"], float)
    # 铅屏蔽特征 X 射线与逃逸伴峰所在能区没有核素库线，落在这些窗口里的
    # 峰作为负向知识剔除，避免反卷积振铃被当成样品核素的未解释峰。
    windows = cfg["pipeline"]["identification"].get("artifact_windows_keV", [])
    keep = np.ones(len(peaks_raw), bool)
    for lo, hi in windows:
        keep &= ~((peaks_raw >= float(lo)) & (peaks_raw <= float(hi)))
    excluded = [round(float(x), 3) for x in peaks_raw[~keep]]
    peaks, area = peaks_raw[keep], area_raw[keep]
    sA, sE = sA_raw[keep], sE_raw[keep]
    base = dict(excluded_artifact_peaks_keV=excluded,
                n_peaks_raw=len(peaks_raw),
                library_size=len(lib))
    eff = physics.eff_fit_factory(efficiency_fit)
    if len(peaks) == 0:
        return dict(**base, nuclides=[], unexplained_peaks_keV=[],
                    max_standardized_residual=0.0,
                    indistinguishable_groups=[], n_peaks=0)

    M, names = build_matrix(cfg, peaks, sE, eff, lib)
    w = 1.0 / sA
    X = M * w[:, None]
    y = area * w
    scale = np.linalg.norm(X, axis=0)
    scale[scale == 0] = 1.0
    Xn = X / scale
    coarse = sparse_nnls(Xn, y, lam=float(p["lam"]))
    support = np.flatnonzero(coarse > 1e-8 * max(coarse.max(), 1.0))
    if float(p["missing_check"]) > 0.0:
        support = np.array([j for j in support
                            if _covered(cfg, peaks, eff, lib, names[j])], dtype=int)
    while len(support):
        Xs = Xn[:, support]
        a_s = sparse_nnls(Xs, y, lam=0.0)
        cov = np.linalg.pinv(Xs.T @ Xs)
        z = a_s / np.sqrt(np.maximum(np.diag(cov), 1e-12))
        if z.min() >= float(p["z_min"]):
            break
        support = np.delete(support, int(np.argmin(z)))
    if not len(support):
        return dict(**base, nuclides=[],
                    unexplained_peaks_keV=[float(x) for x in peaks],
                    max_standardized_residual=round(float(np.max(np.abs(y))), 3),
                    indistinguishable_groups=[], n_peaks=len(peaks))

    Xs = Xn[:, support]
    a_s = sparse_nnls(Xs, y, lam=0.0)
    cov = np.linalg.pinv(Xs.T @ Xs)
    z = a_s / np.sqrt(np.maximum(np.diag(cov), 1e-12))
    a = a_s / scale[support]
    resid = y - X[:, support] @ a
    unexplained = np.flatnonzero(np.abs(resid) > float(p["resid_max"]))

    norm = np.linalg.norm(Xs, axis=0)
    corr = (Xs.T @ Xs) / np.maximum(np.outer(norm, norm), 1e-12)
    groups = []
    for i in range(len(support)):
        for j in range(i + 1, len(support)):
            if corr[i, j] > float(p["corr_max"]):
                groups.append([names[support[i]], names[support[j]],
                               round(float(corr[i, j]), 4)])

    nuclides = []
    strength = np.array([float(np.sum(M[:, support[k]] * a[k]))
                         for k in range(len(support))])
    smax = max(float(strength.max()), 1e-12)
    for k, j in enumerate(support):
        matched = [float(peaks[i]) for i in range(len(peaks)) if M[i, j] > 0]
        nuclides.append(dict(
            name=names[j],
            activity=round(float(a[k]), 3),
            strength_counts=round(float(strength[k]), 1),
            relative_strength=round(float(strength[k] / smax), 4),
            z=round(float(z[k]), 2),
            confidence=round(math.erf(float(z[k]) / math.sqrt(2.0)), 8),
            matched_peaks_keV=[round(x, 3) for x in matched],
        ))
    nuclides.sort(key=lambda r: r["strength_counts"], reverse=True)
    return dict(**base, nuclides=nuclides,
                unexplained_peaks_keV=[round(float(peaks[i]), 3) for i in unexplained],
                max_standardized_residual=round(float(np.max(np.abs(resid))), 3),
                indistinguishable_groups=groups,
                n_peaks=len(peaks))
