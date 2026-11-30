"""阶段三：解谱。

输入响应矩阵与测量能谱，输出谱表。谱表是峰位置、峰净计数及其不确定度的
集合，也是核素识别唯一依赖的输入。

解卷积采用 Shepp-Vardi 的 MLEM 迭代，与 Neuer 与 Jacobs 2015 年论文的
最大似然框架一致。论文用解析响应矩阵代替蒙特卡洛矩阵，并用协方差噪声
抑制器平滑迭代校正比；本实现把校正比做 0.55 道高斯平滑起同样作用。
平滑宽度、初始平滑与峰间距都以道为单位，道宽由 config/pipeline.json 给出。
列和为一，灵敏度项为一。

峰位从解卷积谱按相对峰高与泊松噪声下限提取。峰面积不用窗口积分，
而用响应矩阵列在局部窗口内做多峰加权拟合，一次给出所有峰面积与统计
不确定度，避免相邻强峰尾部抬高本底而扣掉弱峰面积。
"""

import numpy as np
from scipy.ndimage import gaussian_filter1d
from scipy.signal import find_peaks

from . import config as cfgmod
from . import physics


def mlem(cfg, mu, S, track=True):
    p = cfg["pipeline"]["deconvolution"]
    n_iter = int(p["iterations"])
    sig = float(p["smooth_sigma_channel"])
    phi = np.maximum(gaussian_filter1d(np.asarray(mu, float), 2.0), 1e-6)
    sens = np.maximum(S.sum(axis=0), 1e-9)
    history = []
    for it in range(n_iter):
        pred = np.maximum(S @ phi, 1e-9)
        ratio = gaussian_filter1d(mu / pred, sig)
        phi *= (S.T @ ratio) / sens
        np.maximum(phi, 0.0, out=phi)
        if track and (it % 10 == 0 or it == n_iter - 1):
            q = np.maximum(pred, 1e-9)
            dev = 2.0 * float(np.sum(q - mu + np.where(mu > 0, mu * np.log(np.maximum(mu, 1e-9) / q), 0.0)))
            history.append((it + 1, dev))
    return phi, history


def fit_peak_areas(cfg, mu, S, energies):
    """用响应矩阵列做局部多峰加权拟合，返回峰面积与统计不确定度。"""
    en = np.asarray(energies, float)
    if not len(en):
        return np.array([]), np.array([])
    E = cfgmod.energy_axis(cfg)
    n = cfgmod.n_channels(cfg)
    b = cfgmod.bin_keV(cfg)
    wfrac = float(cfg["pipeline"]["deconvolution"]["area_window_fwhm"])
    area = np.zeros(len(en))
    sA = np.zeros(len(en))
    groups = []
    for e in np.sort(en):
        fw = float(physics.fwhm(e, cfg))
        if groups and e - groups[-1][-1] < 5.0 * fw:
            groups[-1].append(float(e))
        else:
            groups.append([float(e)])
    for group in groups:
        fw = float(physics.fwhm(np.mean(group), cfg))
        lo, hi = group[0] - wfrac * fw, group[-1] + wfrac * fw
        sel = np.flatnonzero((E >= lo) & (E <= hi))
        x, y = E[sel], mu[sel]
        if len(x) < 12:
            continue
        cols = []
        for e0 in group:
            j = int(np.clip(round((e0 - 0.5 * b) / b), 0, n - 1))
            cols.append(S[sel, j].astype(float))
        cols.append(np.ones(len(x)))
        cols.append((x - float(np.mean(group))) / 100.0)
        A = np.column_stack(cols)
        w = 1.0 / np.sqrt(np.maximum(y, 1.0))
        Aw = A * w[:, None]
        coef, *_ = np.linalg.lstsq(Aw, y * w, rcond=None)
        cov = np.linalg.pinv(Aw.T @ Aw)
        for k, e0 in enumerate(group):
            idx = int(np.argmin(np.abs(en - e0)))
            area[idx] = coef[k]
            sA[idx] = float(np.sqrt(max(cov[k, k], 0.0)))
    return area, sA


def extract_peaks(cfg, phi, mu, S):
    """从解卷积谱提峰位，从原始谱拟合峰面积，生成谱表行。"""
    p = cfg["pipeline"]["deconvolution"]
    E = cfgmod.energy_axis(cfg)
    b = cfgmod.bin_keV(cfg)
    peak_max = float(phi.max())
    prom = max(float(p["prominence_fraction"]) * peak_max,
               float(p["prominence_poisson_k"]) * np.sqrt(peak_max))
    idx, _ = find_peaks(phi, prominence=prom, distance=4)
    energies = []
    for i in idx:
        if i == 0 or i >= len(phi) - 1:
            continue
        y0, y1, y2 = phi[i - 1], phi[i], phi[i + 1]
        den = y0 - 2.0 * y1 + y2
        dv = 0.5 * (y0 - y2) / den if abs(den) > 1e-12 else 0.0
        e0 = float(E[i] + np.clip(dv, -1.0, 1.0) * b)
        if e0 >= float(p["min_energy_keV"]):
            energies.append(e0)
    area, sA = fit_peak_areas(cfg, mu, S, energies)
    rows = []
    for e0, a, sa in zip(energies, area, sA):
        sa_stat = float(sa)
        sa_total = float(np.sqrt(sa_stat ** 2
                                 + (float(p["area_systematic_fraction"]) * a) ** 2))
        if sa_stat <= 0 or a / sa_stat < float(p["min_sigma"]):
            continue
        rows.append(dict(E_keV=round(e0, 3),
                         sE_keV=round(0.30 + 0.0002 * e0, 3),
                         area=round(float(a), 1),
                         sA_stat=round(sa_stat, 1),
                         sA_total=round(sa_total, 1),
                         sn=round(float(a / sa_stat), 1)))
    rows.sort(key=lambda r: r["E_keV"])
    return rows


def deconvolve(cfg, mu, S):
    phi, history = mlem(cfg, mu, S)
    rows = extract_peaks(cfg, phi, mu, S)
    return phi, rows, history
