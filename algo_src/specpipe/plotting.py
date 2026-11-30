"""绘图层。

只读各阶段落盘的产物，不参与算法计算。每张图只放一个内容，图内不设标题，
不放口径说明，只保留坐标轴标签、刻度、图例与数据点数值标注。字号按最终
PDF 中的实际显示磅数定标：刻度 9 pt、轴标签 10.5 pt、图例 9.5 pt、
数据标注 9 pt。
"""

from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib import font_manager
from matplotlib.colors import LogNorm
import numpy as np

from . import config as cfgmod
from . import io
from . import physics

ROOT = cfgmod.ROOT
DATA = ROOT / "data"
PLOTS = ROOT / "plots"

_AXIS = cfgmod.load("pipeline")["energy_axis"]
E_MAX = (float(_AXIS["min_keV"])
         + float(_AXIS["bin_keV"]) * int(_AXIS["n_channels"]))
N_CH = int(_AXIS["n_channels"])
BIN_KEV = float(_AXIS["bin_keV"])
MIN_KEV = float(_AXIS["min_keV"])
CH_LABEL = "道址 / ch"
COUNT_LABEL = "count"
E_LABEL = "能量 / keV"


def _ch(E):
    """能量 keV 换成从 0 起算的道址，能谱类绘图共用。

    道址与能量轴同源，均取自 config/pipeline.json；诊断图不使用本函数。
    """
    return (np.asarray(E, float) - MIN_KEV) / BIN_KEV


FONT_CANDIDATES = ["Microsoft YaHei", "Microsoft YaHei UI",
                   "Noto Sans CJK SC", "Noto Sans CJK JP", "Noto Sans CJK",
                   "Noto Serif CJK SC", "AR PL UMing CN",
                   "WenQuanYi Zen Hei", "SimHei"]
CJK_FONT_FILES = ["/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
                  "/usr/share/fonts/truetype/microsoft/msyhl.ttc",
                  "/usr/share/fonts/truetype/arphic/uming.ttc"]
BLUE = "#1f4e79"
RED = "#b02418"
GREY = "#5a6068"
ORANGE = "#c47a10"
GREEN = "#2b6b4f"


_FONT_CHOICE = None


def setup():
    # WSL 的 matplotlibrc 把 font.family 设成 serif，且字体缓存里未登记
    # 中文黑体。优先注册同时含简体中文与数学减号 U+2212 的 Noto Sans CJK，
    # 后者是对数坐标负指数刻度必需的，AR PL UMing CN 缺该字形会显示方框。
    global _FONT_CHOICE
    # 该环境的 matplotlibrc 同时把 font.family 设为 serif、把
    # constrained_layout 设为 True。后者与 tight_layout 及 colorbar 冲突，
    # 显式关掉后所有图统一用经典 tight 布局。
    plt.rcParams["figure.constrained_layout.use"] = False
    plt.rcParams["font.family"] = "sans-serif"
    if _FONT_CHOICE is None:
        from matplotlib.ft2font import FT2Font
        for path in CJK_FONT_FILES:
            if not Path(path).exists():
                continue
            try:
                font = FT2Font(path)
                if 0x80FD not in font.get_charmap() or 0x2212 not in font.get_charmap():
                    continue
                font_manager.fontManager.addfont(path)
                _FONT_CHOICE = font_manager.FontProperties(fname=path).get_name()
                break
            except Exception:
                continue
        if _FONT_CHOICE is None:
            names = {f.name for f in font_manager.fontManager.ttflist}
            for c in FONT_CANDIDATES:
                if c in names:
                    _FONT_CHOICE = c
                    break
    plt.rcParams["font.sans-serif"] = ([_FONT_CHOICE, "DejaVu Sans"]
                                       if _FONT_CHOICE else ["DejaVu Sans"])
    plt.rcParams["axes.unicode_minus"] = False
    plt.rcParams.update({
        "font.size": 9.0,
        "axes.labelsize": 10.5,
        "xtick.labelsize": 9.0,
        "ytick.labelsize": 9.0,
        "legend.fontsize": 9.5,
        "axes.linewidth": 0.8,
        "figure.dpi": 160,
        "savefig.dpi": 160,
        # PDF 输出按矢量保存，字体以 TrueType 轮廓嵌入；若当前中文字体是
        # CFF 轮廓，save() 会回退到 Type 3，保证中文不变成空心方框。
        "pdf.fonttype": 42,
        "pdf.use14corefonts": False,
        "figure.facecolor": "white",
        "axes.facecolor": "white",
        "legend.frameon": False,
        # 该环境的 matplotlibrc 把 xaxis.labellocation 设为 right、
        # yaxis.labellocation 设为 top，且 labelpad 只有 0.5，标签会贴着
        # 刻度挤在角上。统一改回居中并恢复默认留白。
        "xaxis.labellocation": "center",
        "yaxis.labellocation": "center",
        "axes.labelpad": 4.0,
    })


def new_fig(w=7.0, h=3.2):
    setup()
    return plt.subplots(figsize=(w, h), dpi=160)


def save(fig, path):
    p = Path(path)
    p.parent.mkdir(parents=True, exist_ok=True)
    try:
        fig.tight_layout()
    except RuntimeError:
        # matplotlib 3.10 在带 colorbar 的图上不允许再切换布局引擎
        fig.subplots_adjust(left=0.12, right=0.86, bottom=0.12, top=0.94)
    if p.suffix.lower() == ".pdf":
        # 矢量 PDF。优先按 Type 42 嵌入 TrueType 字体；当前中文黑体若为
        # CFF 轮廓，matplotlib 会拒绝 Type 42，此时回退 Type 3 保留字形。
        try:
            with plt.rc_context({"pdf.fonttype": 42}):
                fig.savefig(p, format="pdf")
        except Exception:
            with plt.rc_context({"pdf.fonttype": 3}):
                fig.savefig(p, format="pdf")
    else:
        fig.savefig(p)
    plt.close(fig)
    return p


SPECTRUM_SCALES = ("linear", "log")


def _apply_scale(ax, scale, ymax, log_top=None, linear_top=None,
                 log_bottom=1.0):
    """按尺度设定能谱纵轴。线性版从零起，对数版以 1 计数为下限。

    返回网格线应使用的刻度级别。对数轴下不调用 ticklabel_format，避免
    覆盖负指数刻度的格式。
    """
    if scale not in SPECTRUM_SCALES:
        raise ValueError("纵轴尺度只能是 %s 或 %s" % SPECTRUM_SCALES)
    peak = max(float(ymax), 1.0)
    if scale == "log":
        ax.set_yscale("log")
        if log_top is None:
            ax.set_ylim(bottom=log_bottom)
        else:
            ax.set_ylim(log_bottom, log_top)
        return "both"
    ax.set_yscale("linear")
    ax.set_ylim(0.0, linear_top if linear_top is not None else 1.15 * peak)
    ax.ticklabel_format(axis="y", style="plain", useOffset=False)
    return "major"


def _efficiency_rows():
    return io.read_table(DATA / "model/efficiency.csv",
                         ["E_keV", "mu_pe_per_cm", "mu_compton_per_cm",
                          "mu_total_per_cm", "eps_intrinsic", "eps_window",
                          "eps_absolute", "eps_sim"])


def _E(cfg):
    return cfgmod.energy_axis(cfg)


# ---------------------------------------------------------------- 效率曲线

def plot_efficiency_curve(cfg, out):
    rows = _efficiency_rows()
    E = np.array([float(r["E_keV"]) for r in rows])
    intr = np.array([float(r["eps_intrinsic"]) for r in rows])
    abso = np.array([float(r["eps_absolute"]) for r in rows])
    fig, ax = new_fig()
    ax.loglog(E, 100.0 * intr, color=BLUE, linewidth=1.3, label="Geant4 本征效率")
    ax.loglog(E, 100.0 * abso, color=RED, linewidth=1.3, linestyle="--",
              label="Geant4 含立体角绝对效率")
    for eg in [59.54, 122.06, 661.66, 1332.49]:
        v = float(np.interp(eg, E, 100.0 * intr))
        ax.plot([eg], [v], marker="o", markersize=3.5, color=BLUE)
        ax.annotate("%.3g%%" % v, (eg, v), xytext=(4, -14),
                    textcoords="offset points", fontsize=9, color=BLUE)
    ax.set_xlabel("gamma 能量 / keV")
    ax.set_ylabel("探测效率 / %")
    ax.set_xlim(10.0, E_MAX)
    ax.set_ylim(top=120.0)
    ax.grid(True, which="both", linewidth=0.3, alpha=0.35)
    ax.legend(loc="lower left")
    return save(fig, out)


# ---------------------------------------------------------------- 响应模型

def _shape_axes(kind):
    return {
        "shape_a": ("尺度 a / keV", "a"),
        "shape_nu": ("偏度 nu", "nu"),
        "shape_m": ("峰度 m", "m"),
        "shape_shift": ("峰位偏移 / keV", "shift"),
    }[kind]


def plot_shape(cfg, kind, out):
    rec = io.read_json(DATA / "model/energy_response.json")
    coef = rec["shape_coefficients"]
    pts = rec["calibration_points"]
    E = np.linspace(10.0, E_MAX, 400)
    ylabel, key = _shape_axes(kind)
    y = np.polyval(coef[key], E)
    lo, hi = {"a": (0.8, 60.0), "nu": (0.0, 5.0),
              "m": (1.7, 8.0), "shift": (-4.0, 4.0)}[key]
    y = np.clip(y, lo, hi)
    fig, ax = new_fig()
    ax.plot(E, y, color=BLUE, linewidth=1.3, label="刻度多项式")
    xe = np.array([p["E_nominal_keV"] for p in pts])
    s_xe = np.array([p["s_E_keV"] for p in pts])
    field = {"a": "a", "nu": "nu", "m": "m", "shift": "shift_keV"}[key]
    s_field = {"a": "s_a", "nu": "s_nu", "m": "s_m",
               "shift": "s_shift_keV"}[key]
    ye = np.array([p[field] for p in pts])
    s_ye = np.array([p[s_field] for p in pts])
    ax.errorbar(xe, ye, yerr=s_ye, xerr=s_xe, linestyle="none",
                marker="o", markersize=4.0, capsize=2.5, elinewidth=0.8,
                color=RED, ecolor=RED, label="刻度谱拟合样点")
    ax.set_xlabel("gamma 能量 / keV")
    ax.set_ylabel(ylabel)
    ax.set_xlim(0.0, E_MAX)
    ax.grid(True, linewidth=0.3, alpha=0.35)
    ax.legend()
    return save(fig, out)


def plot_pearson4_family(cfg, out):
    eps = physics.peak_eps(cfg)
    fig, ax = new_fig()
    for eg in [59.54, 122.06, 356.02, 661.66, 1332.49]:
        a, nu, m, _ = physics.true_shape(eg, cfg)
        fw = float(physics.fwhm(eg, cfg))
        x = np.linspace(-3.0 * fw, 3.0 * fw, 600)
        y = physics.pearson4_shape(x, 0.0, a, nu, m, eps)
        ax.plot(x, y / y.max(), linewidth=1.1, label="%.2f keV" % eg)
    ax.set_xlabel("相对峰中心能量 / keV")
    ax.set_ylabel("归一化幅度")
    ax.grid(True, linewidth=0.3, alpha=0.35)
    ax.legend(ncol=2)
    return save(fig, out)


def plot_response_matrix(cfg, out):
    S = np.load(DATA / "model/response_matrix.npy")
    n = S.shape[0]
    b = cfgmod.bin_keV(cfg)
    fig, ax = new_fig(6.2, 4.0)
    img = ax.imshow(np.clip(S.T, 1e-7, None), origin="lower",
                    extent=[0.0, n * b, 0.0, n * b], aspect="auto",
                    norm=LogNorm(vmin=1e-6, vmax=float(S.max())),
                    cmap="viridis")
    cb = fig.colorbar(img, ax=ax, fraction=0.046, pad=0.02)
    cb.ax.tick_params(labelsize=9)
    cb.set_label("单位入射光子的道计数", fontsize=10.5)
    ax.set_xlabel("测量能量 / keV")
    ax.set_ylabel("入射能量 / keV")
    return save(fig, out)


def plot_efficiency_fit(cfg, out):
    rows = _efficiency_rows()
    E = np.array([float(r["E_keV"]) for r in rows])
    sim = np.array([float(r["eps_sim"]) for r in rows])
    rec = io.read_json(DATA / "model/efficiency_fit.json")
    eff = physics.eff_fit_factory(rec)
    grid = np.linspace(40.0, E_MAX, 400)
    s = np.array([p["E_keV"] for p in rec["samples"]])
    v = np.array([p["eps_hat"] for p in rec["samples"]])
    sv = np.array([p["s_eps_hat"] for p in rec["samples"]])
    fig, ax = new_fig()
    ax.semilogy(E, sim, color=BLUE, linewidth=1.3, label="Geant4 全能峰绝对效率")
    ax.semilogy(grid, eff(grid), color=GREEN, linewidth=1.2,
                linestyle="--", label="刻度谱反推拟合")
    ax.errorbar(s, v, yerr=sv, linestyle="none", marker="o", markersize=4.0,
                capsize=2.5, elinewidth=0.8, color=RED, ecolor=RED,
                label="刻度样点")
    ax.set_xlabel("gamma 能量 / keV")
    ax.set_ylabel("归一化探测效率")
    ax.set_xlim(0.0, E_MAX)
    ax.grid(True, which="both", linewidth=0.3, alpha=0.35)
    ax.legend()
    return save(fig, out)


def plot_mlem_convergence(cfg, out):
    rows = io.read_table(DATA / "deconv/single_57Co_convergence.csv",
                         ["iteration", "deviance"])
    it = np.array([float(r["iteration"]) for r in rows])
    dev = np.array([float(r["deviance"]) for r in rows])
    fig, ax = new_fig()
    ax.plot(it, dev, color=BLUE, linewidth=1.2)
    ax.set_xlabel("MLEM 迭代次数")
    ax.set_ylabel("泊松偏差")
    ax.grid(True, linewidth=0.3, alpha=0.35)
    return save(fig, out)


def plot_article_deconvolution(cfg, out):
    rows = io.read_table(DATA / "deconv/single_57Co.csv",
                         ["E_keV", "measured", "deconvolved"])
    E = np.array([float(r["E_keV"]) for r in rows])
    mu = np.array([float(r["measured"]) for r in rows])
    phi = np.array([float(r["deconvolved"]) for r in rows])
    sel = (E > 95.0) & (E < 160.0)
    x = E[sel]
    fig, ax = new_fig()
    ax.plot(x, mu[sel] / mu[sel].max(), color=GREY, linewidth=1.2,
            label="原始谱")
    ax.plot(x, phi[sel] / phi[sel].max(), color=RED, linewidth=1.3,
            label="解析响应 MLEM 解卷积")
    for eg in [122.06, 136.47]:
        ax.axvline(eg, color=BLUE, linewidth=0.7, linestyle=":")
        ax.annotate("%.2f" % eg, (eg, 1.02), xytext=(0, 3),
                    textcoords="offset points", fontsize=9,
                    ha="center", color=BLUE)
    ax.set_xlabel("gamma 能量 / keV")
    ax.set_ylabel("归一化幅度")
    ax.set_ylim(0.0, 1.15)
    ax.legend()
    return save(fig, out)


MODEL_KINDS = {
    "shape_a": lambda c, o: plot_shape(c, "shape_a", o),
    "shape_nu": lambda c, o: plot_shape(c, "shape_nu", o),
    "shape_m": lambda c, o: plot_shape(c, "shape_m", o),
    "shape_shift": lambda c, o: plot_shape(c, "shape_shift", o),
    "pearson4_family": plot_pearson4_family,
    "response_matrix": plot_response_matrix,
    "efficiency_fit": plot_efficiency_fit,
    "mlem_convergence": plot_mlem_convergence,
    "article_deconvolution": plot_article_deconvolution,
}

# 能量分辨率与线性度图由 plot_calibration 绘制，样点全部带误差棒，不在此列。


def plot_model(cfg, kind, out):
    if kind not in MODEL_KINDS:
        raise KeyError("未知模型绘图类型 %s，可用 %s" % (kind, list(MODEL_KINDS)))
    return MODEL_KINDS[kind](cfg, out)


# ---------------------------------------------------------------- 刻度图

def _cal_points():
    fields = ["E_nominal_keV", "E_fit_keV", "s_E_keV", "shift_keV",
              "fwhm_keV", "s_fwhm_keV", "relative_resolution",
              "s_relative_resolution", "chi2_red"]
    rows = io.read_table(DATA / "fit/calibration_points.csv", fields)
    arr = {k: np.array([float(r[k]) for r in rows]) for k in fields}
    return rows, arr


def _point_labels(ax, x, y, texts, color=GREY):
    """数据点数值标注，邻近点上下错行，白底衬避免压住误差棒与网格。"""
    for i, (xi, yi, txt) in enumerate(zip(x, y, texts)):
        ax.annotate(txt, (xi, yi), xytext=(0, 8 if i % 2 == 0 else -15),
                    textcoords="offset points", fontsize=9, ha="center",
                    color=color,
                    bbox=dict(facecolor="white", edgecolor="none",
                              alpha=0.82, pad=0.5))


def _fit_curve_model(cfg, x, curve):
    """按 fit 落盘的参数重建总模型、本底与连续谱，不在绘图层重新拟合。"""
    eps = float(curve["eps"])
    u = (x - float(curve["center_keV"])) / 100.0
    b = curve["background"]
    baseline = b[0] + b[1] * u + b[2] * u * u
    peaks = np.zeros_like(x)
    edge_w = float(cfg["pipeline"]["simulation"]["compton_edge_width_keV"])
    for eg, area, amp in zip(curve["lines"], curve["areas"],
                             curve["continuum_amplitudes"]):
        sh = physics.pearson4_shape(x, float(eg) + float(curve["shift"]),
                                    float(curve["a"]), float(curve["nu"]),
                                    float(curve["m"]), eps)
        s = sh.sum()
        if s > 0.0:
            peaks += float(area) * sh / s
        edge = physics.compton_edge_keV(float(eg))
        ew = max(0.08 * edge, edge_w)
        ramp = 0.35 + 0.65 * np.minimum(x / max(edge, 1.0), 1.0)
        taper = 0.5 * (1.0 - np.tanh((x - edge) / ew))
        baseline += float(amp) * np.maximum(ramp * taper / max(edge, 1.0), 0.0)
    return baseline, baseline + peaks


def plot_fit_curve(cfg, cid, out, scale="linear"):
    """刻度谱的逐核素拟合图。

    横轴为道址，范围按拟合窗口自适应，只覆盖参与该次拟合的道，不铺到
    多道系统的全轴；纵轴为 count。峰位与半高宽的数值仍以 keV 标注。
    """
    E, y = io.read_spectrum(DATA / "cal" / (cid + ".csv"))
    rec = io.read_json(DATA / "fit" / (cid + ".json"))
    curves = rec["curves"]
    mask = np.zeros(len(E), dtype=bool)
    model = np.full(len(E), np.nan)
    bkg = np.full(len(E), np.nan)
    for c in curves:
        sel = (E >= float(c["lo"])) & (E <= float(c["hi"]))
        if not sel.any():
            continue
        base, total = _fit_curve_model(cfg, E[sel], c)
        bkg[sel], model[sel] = base, total
        mask |= sel
    x, yv = _ch(E[mask]), y[mask]
    step = max(1, len(x) // 140)
    idx = np.arange(0, len(x), step)
    fig, ax = new_fig(7.2, 3.6)
    xd, yd = x[idx], yv[idx]
    err = np.sqrt(np.maximum(yd, 1.0))
    if scale == "log":
        # 对数轴只显示正计数，下误差棒不低于 0.5 计数的显示下限。
        keep = yd > 0.5
        xd, yd, err = xd[keep], yd[keep], err[keep]
        err = np.vstack([np.minimum(err, yd - 0.5), err])
    ax.errorbar(xd, yd, yerr=err,
                linestyle="none", marker="o", markersize=2.6,
                capsize=1.8, elinewidth=0.6, color=GREY, ecolor=GREY,
                alpha=0.85, label="刻度谱计数与泊松误差棒")
    ax.plot(_ch(E), model, color=RED, linewidth=1.3, label="峰形与本底合成拟合")
    ax.plot(_ch(E), bkg, color=BLUE, linewidth=1.0, linestyle="--",
            label="本底与康普顿连续谱")
    lo = min(float(c["lo"]) for c in curves)
    hi = max(float(c["hi"]) for c in curves)
    ax.set_xlim(float(_ch(lo - 3.0)), float(_ch(hi + 3.0)))
    peak = max(float(np.max(yv)), 1.0)
    which = _apply_scale(
        ax, scale, peak,
        log_bottom=0.5,
        log_top=10.0 ** (np.log10(max(peak, 10.0)) + 0.5),
        linear_top=1.42 * peak)
    for i, p in enumerate(rec["peaks"]):
        eg = float(p["center_keV"])
        c_eg = float(_ch(eg))
        ax.axvline(c_eg, color=GREY, linewidth=0.6, linestyle=":", alpha=0.5)
        frac = (eg - lo) / max(hi - lo, 1.0)
        ax.text(c_eg, 0.93 - 0.09 * (i % 2),
                "%.2f keV   FWHM %.2f ± %.2f keV"
                % (eg, float(p["fwhm_keV"]), float(p["s_fwhm_keV"])),
                transform=ax.get_xaxis_transform(), fontsize=9,
                ha="right" if frac > 0.68 else "left", va="top", color=RED,
                bbox=dict(facecolor="white", edgecolor="none",
                          alpha=0.85, pad=0.7))
    ax.set_xlabel(CH_LABEL)
    ax.set_ylabel(COUNT_LABEL)
    ax.grid(True, which=which, linewidth=0.3, alpha=0.3)
    ax.legend(loc="lower center", bbox_to_anchor=(0.5, 1.005), ncol=3,
              columnspacing=1.0, handlelength=1.8)
    return save(fig, out)


def plot_resolution(cfg, out, relative=False):
    _, a = _cal_points()
    x = a["E_nominal_keV"]
    grid = np.logspace(np.log10(40.0), np.log10(E_MAX), 500)
    fw = physics.fwhm(grid, cfg)
    model = 100.0 * fw / grid if relative else fw
    y = (100.0 * a["relative_resolution"] if relative else a["fwhm_keV"])
    sy = (100.0 * a["s_relative_resolution"] if relative
          else a["s_fwhm_keV"])
    fig, ax = new_fig()
    ax.plot(grid, model, color=BLUE, linewidth=1.3, label="装置分辨率模型")
    ax.errorbar(x, y, yerr=sy, xerr=a["s_E_keV"], linestyle="none",
                marker="o", markersize=4.5, capsize=2.8, elinewidth=0.9,
                color=RED, ecolor=RED, label="刻度谱拟合样点")
    r = cfg["pipeline"]["resolution"]
    ex = np.asarray(r["anchors_keV"], float)
    er = np.asarray(r["anchors_relative_fwhm"], float)
    ey = 100.0 * er if relative else ex * er
    ax.plot(ex, ey, linestyle="none", marker="s", markersize=5.0,
            color=ORANGE, label="Geant4 展宽模型锚点")
    _point_labels(ax, x, y, ["%.2f" % v for v in y], color=RED)
    ax.set_xscale("log")
    ax.set_xlim(40.0, E_MAX)
    ax.set_xlabel("gamma 能量 / keV")
    ax.set_ylabel("相对分辨率 / %" if relative else "半高宽 / keV")
    ax.grid(True, which="both", linewidth=0.3, alpha=0.32)
    ax.legend(loc="upper right" if relative else "lower right")
    return save(fig, out)


def plot_resolution_deviation(cfg, out):
    """半高宽实测与模型之差。绝对尺度下误差棒不到百分之一，此图放大后可见。"""
    _, a = _cal_points()
    x = a["E_nominal_keV"]
    y = a["fwhm_keV"] - physics.fwhm(x, cfg)
    sy = a["s_fwhm_keV"]
    fig, ax = new_fig()
    ax.axhline(0.0, color=GREY, linewidth=0.9, linestyle="--",
               label="装置分辨率模型零偏差")
    ax.errorbar(x, y, yerr=sy, xerr=a["s_E_keV"], linestyle="none",
                marker="o", markersize=4.5, capsize=2.8, elinewidth=0.9,
                color=RED, ecolor=RED, label="刻度谱半高宽与模型之差")
    _point_labels(ax, x, y, ["%.3f" % v for v in y], color=RED)
    ax.set_xscale("log")
    ax.set_xlim(40.0, E_MAX)
    span = max(float(np.max(np.abs(y)) + np.max(sy)), 0.05)
    ax.set_ylim(-1.5 * span, 1.5 * span)
    ax.set_xlabel("gamma 能量 / keV")
    ax.set_ylabel("半高宽实测值与模型之差 / keV")
    ax.grid(True, which="both", linewidth=0.3, alpha=0.32)
    ax.legend(loc="upper right")
    return save(fig, out)


def plot_linearity(cfg, out):
    _, a = _cal_points()
    x = a["E_nominal_keV"]
    y = a["E_fit_keV"] - x
    sy = a["s_E_keV"]
    rec = io.read_json(DATA / "model/energy_response.json")
    ecoef = rec["energy_calibration"]["coefficients"]
    grid = np.linspace(30.0, E_MAX, 400)
    fig, ax = new_fig()
    ax.axhline(0.0, color=GREY, linewidth=0.9, linestyle="--",
               label="理想刻度零偏差")
    ax.plot(grid, np.polyval(ecoef, grid) - grid, color=BLUE,
            linewidth=1.2, label="刻度多项式残差")
    ax.errorbar(x, y, yerr=sy, xerr=sy, linestyle="none", marker="o",
                markersize=4.5, capsize=2.8, elinewidth=0.9,
                color=RED, ecolor=RED, label="刻度谱拟合中心")
    _point_labels(ax, x, y, ["%.0f" % v for v in x], color=RED)
    ax.set_xscale("log")
    ax.set_xlim(40.0, E_MAX)
    span = max(float(np.max(np.abs(y)) + np.max(sy)), 0.2)
    ax.set_ylim(-1.35 * span, 1.35 * span)
    ax.set_xlabel("标称 gamma 能量 / keV")
    ax.set_ylabel("拟合中心与标称能量之差 / keV")
    ax.grid(True, which="both", linewidth=0.3, alpha=0.32)
    ax.legend(loc="upper right")
    return save(fig, out)


CALIBRATION_KINDS = ["fit", "resolution", "resolution_relative",
                     "resolution_deviation", "linearity"]


def plot_calibration(cfg, kind, out, cid=None, scale="linear"):
    if kind == "fit":
        if not cid:
            raise ValueError("绘制峰形拟合图需给出 --id")
        return plot_fit_curve(cfg, cid, out, scale)
    if kind == "resolution":
        return plot_resolution(cfg, out, relative=False)
    if kind == "resolution_relative":
        return plot_resolution(cfg, out, relative=True)
    if kind == "resolution_deviation":
        return plot_resolution_deviation(cfg, out)
    if kind == "linearity":
        return plot_linearity(cfg, out)
    raise KeyError("未知刻度绘图类型 %s，可用 %s" % (kind, CALIBRATION_KINDS))


# ---------------------------------------------------------------- 导入谱

def _plot_spectrum_curve(E, y, out, marks=None, scale="linear"):
    """画一条导入谱，横轴为道址，纵轴为 count，按 scale 取线性或对数。

    marks 为刻度线能量，换算成道址后画出竖线，标注文字仍写能量值 keV。
    线性版从零起，峰高比例与连续谱
    平台可直接读出；对数版以 1 计数为下限，弱峰与本底起伏不被强峰压平。
    两版各自独立成文件。
    """
    fig, ax = new_fig()
    ch = _ch(E)
    ax.plot(ch, y, color=BLUE, linewidth=0.8)
    ax.set_xlabel(CH_LABEL)
    ax.set_ylabel(COUNT_LABEL)
    ax.set_xlim(0.0, N_CH)
    peak = max(float(np.max(y)), 1.0)
    which = _apply_scale(
        ax, scale, peak,
        log_top=10.0 ** (np.log10(max(peak, 10.0)) + 0.5),
        linear_top=1.15 * peak)
    ax.grid(True, which=which, linewidth=0.3, alpha=0.3)
    for i, eg in enumerate(marks or []):
        c = float(_ch(eg))
        ax.axvline(c, color=GREY, linewidth=0.8, linestyle=":", alpha=0.45)
        ax.text(c, 0.975 - 0.105 * (i % 2), "%.2f keV" % eg,
                transform=ax.get_xaxis_transform(), fontsize=9,
                ha="center", va="top", color=GREY,
                bbox=dict(facecolor="white", edgecolor="none",
                          alpha=0.82, pad=0.8))
    return save(fig, out)


def plot_calibration_png(cfg, cid, out, scale="linear"):
    E, y = io.read_spectrum(DATA / "cal" / (cid + ".csv"))
    truth = io.read_json(DATA / "cal" / (cid + ".truth.json"))
    return _plot_spectrum_curve(E, y, out, truth["fit_hint_keV"], scale)


def plot_spectrum_png(cfg, sid, out, scale="linear"):
    E, y = io.read_spectrum(DATA / "scenes" / (sid + ".csv"))
    return _plot_spectrum_curve(E, y, out, scale=scale)


# ---------------------------------------------------------------- 解谱三图

def _deconv_rows(sid):
    return io.read_table(DATA / "deconv" / (sid + ".csv"),
                         ["E_keV", "measured", "deconvolved"])


def _energy_xaxis(ax):
    """解谱结果图主横轴用能量 keV，顶部副轴给出对应道址。

    刻度标定后的能量写在主横轴，读图时可直接取峰的能量；道址副轴保留
    与场景谱、刻度谱相同的道坐标，便于按道数对照。
    """
    ax.set_xlabel(E_LABEL)
    ax.set_xlim(MIN_KEV, E_MAX)
    top = ax.secondary_xaxis(
        "top",
        functions=(lambda e: (np.asarray(e, float) - MIN_KEV) / BIN_KEV,
                   lambda c: MIN_KEV + np.asarray(c, float) * BIN_KEV))
    top.set_xlabel(CH_LABEL, fontsize=9, labelpad=4.0)
    top.tick_params(labelsize=9)
    return top


def _peak_energy_labels(ax, energies, max_rows=4, fontsize=9):
    """在解谱结果图上逐峰标出能量值，单位 keV，不标道址。

    能量取谱表的拟合峰位，数值单位由主横轴的 keV 给出。低能区峰间距远小于文字宽度，标注按峰位顺序
    横向铺开到若干行，每行依次右推以保证文字不重叠，再用细引线指回
    各自的峰位；文字位置只作小幅平移，不改变峰位读数。
    """
    es = np.sort(np.asarray(energies, float))
    if not len(es):
        return
    labels = ["%.2f" % e for e in es]
    width = [len(t) * 0.0105 for t in labels]
    row_right, placed = [], []
    for e, txt, w in zip(es, labels, width):
        xf = (float(e) - MIN_KEV) / (E_MAX - MIN_KEV)
        target = min(max(xf - 0.5 * w, 0.010), 0.985 - w)
        chosen = None
        for r, last in enumerate(row_right):
            x = max(target, last + 0.020)
            if x + w <= 0.985:
                row_right[r] = x + w
                chosen = (r, x)
                break
        if chosen is None and len(row_right) < max_rows:
            x = max(target, 0.010)
            if x + w <= 0.985:
                row_right.append(x + w)
                chosen = (len(row_right) - 1, x)
        if chosen is None:
            r = int(np.argmin(row_right))
            x = max(target, 0.010)
            row_right[r] = x + w
            chosen = (r, x)
        placed.append((float(e), txt, chosen[0], chosen[1]))
        ax.axvline(float(e), color=GREY, linewidth=0.5,
                   linestyle=":", alpha=0.18)
    for e, txt, row, xf in placed:
        ax.annotate(
            txt, xy=(e, 0.700), xycoords=ax.get_xaxis_transform(),
            xytext=(xf, 0.965 - 0.068 * row), textcoords="axes fraction",
            fontsize=fontsize, ha="left", va="top", color=RED,
            bbox=dict(facecolor="white", edgecolor="none",
                      alpha=0.84, pad=0.4),
            arrowprops=dict(arrowstyle="-", color=GREY, linewidth=0.5,
                            alpha=0.45, shrinkA=1.0, shrinkB=2.0))


def _deconv_top(peak):
    """给顶部数行能量标注留出空白，返回线性上限与对数上限。"""
    return (1.48 * peak,
            10.0 ** (np.log10(max(peak, 10.0)) + 0.75))


def plot_deconv_panel(cfg, sid, panel, out, scale="linear"):
    rows = _deconv_rows(sid)
    E = np.array([float(r["E_keV"]) for r in rows])
    mu = np.array([float(r["measured"]) for r in rows])
    phi = np.array([float(r["deconvolved"]) for r in rows])
    peak = max(float(np.max(mu)), 1.0)
    linear_top, log_top = _deconv_top(peak)
    pt = io.read_peak_table(DATA / "peaks" / (sid + ".csv"))
    setup()
    if panel == 1:
        fig, ax = new_fig()
        ax.plot(E, mu, color=BLUE, linewidth=0.8)
        ax.set_ylabel(COUNT_LABEL)
        _energy_xaxis(ax)
        which = _apply_scale(ax, scale, peak, log_top=log_top,
                             linear_top=linear_top)
        _peak_energy_labels(ax, pt["E"])
        ax.grid(True, which=which, linewidth=0.3, alpha=0.3)
        return save(fig, out)
    if panel == 2:
        fig, ax = new_fig()
        l1, = ax.plot(E, mu, color=BLUE, linewidth=0.8, label="解谱前的能谱")
        ax.set_ylabel(COUNT_LABEL)
        _energy_xaxis(ax)
        # 左轴为能谱计数，随尺度切换；右轴为解卷积幅度，量纲不同且含零点，
        # 固定线性显示，避免双轴同时取对数后把零幅度截成空白。
        _apply_scale(ax, scale, peak, log_top=log_top,
                     linear_top=linear_top)
        ax2 = ax.twinx()
        l2, = ax2.plot(E, phi, color=RED, linewidth=0.9, alpha=0.85,
                       label="解谱结果")
        ax2.set_ylabel("解卷积幅度")
        ax2.tick_params(labelsize=9)
        _peak_energy_labels(ax, pt["E"])
        ax.legend(handles=[l1, l2], framealpha=0.90,
                  loc="lower right" if scale == "linear" else "lower left")
        return save(fig, out)
    if panel == 3:
        # 真值与解谱结果按峰面积逐一配对后作同量纲对比。解卷积谱的幅度
        # 与净面积量纲不同，直接把两条曲线叠在一起会随峰宽产生系统偏移。
        truth = io.read_json(DATA / "scenes" / (sid + ".truth.json"))
        lines = [r for r in truth["lines"] if r["E_keV"] < E_MAX]
        te = np.array([r["E_keV"] for r in lines])
        ta = np.array([r["area"] for r in lines])
        pairs = []
        for e, a in zip(pt["E"], pt["area"]):
            if not len(te):
                break
            k = int(np.argmin(np.abs(te - e)))
            win = max(3.0, 0.5 * float(physics.fwhm(e, cfg)))
            if abs(te[k] - e) < win:
                pairs.append((float(e), float(ta[k]), float(a)))
        tv = np.array([p[1] for p in pairs])
        mv = np.array([p[2] for p in pairs])
        lim = 1.15 * max(float(np.max(np.r_[tv, mv, 1.0])), 1.0)
        fig, ax = new_fig()
        ax.plot([0.0, lim], [0.0, lim], color=GREY, linewidth=0.8,
                linestyle="--", label="一致性线")
        ax.scatter(tv, mv, s=26, facecolors="none", edgecolors=BLUE,
                   linewidths=1.2, label="匹配峰")
        offsets = [(6, 10), (6, -14), (6, -28), (-6, 10), (-6, -14)]
        for rank, k in enumerate(sorted(range(len(pairs)),
                                        key=lambda q: -tv[q])[:5]):
            dx, dy = offsets[rank]
            ha = "left" if dx > 0 else "right"
            if tv[k] > 0.75 * lim:
                dx, ha = -6, "right"
            ax.annotate("%.1f keV" % pairs[k][0], (tv[k], mv[k]),
                        xytext=(dx, dy), textcoords="offset points",
                        fontsize=9, color=BLUE, ha=ha,
                        bbox=dict(facecolor="white", edgecolor="none",
                                  alpha=0.85, pad=0.4))
        ax.set_xlabel("真值峰面积 / count")
        ax.set_ylabel("解谱峰面积 / count")
        ax.set_xlim(0.0, lim)
        ax.set_ylim(0.0, lim)
        ax.grid(True, linewidth=0.3, alpha=0.3)
        ax.legend(loc="upper left")
        return save(fig, out)
    raise ValueError("解谱图编号只能是 1、2、3")


# ---------------------------------------------------------------- 识别结果

def plot_identify(cfg, sid, out, scale="linear"):
    E, y = io.read_spectrum(DATA / "scenes" / (sid + ".csv"))
    truth = io.read_json(DATA / "scenes" / (sid + ".truth.json"))
    result = io.read_json(DATA / "id" / (sid + ".json"))
    lib = cfgmod.gamma_library(cfg)
    ch = _ch(E)
    fig, ax = new_fig(8.2, 4.0)
    ax.plot(ch, y, color=BLUE, linewidth=0.7)
    ax.set_xlabel(CH_LABEL)
    ax.set_ylabel(COUNT_LABEL)
    ax.set_xlim(0.0, N_CH)
    peak = max(float(np.max(y)), 1.0)
    # 留出上部空白承载反推核素的数值标注，避免文字压在峰顶或越出画布。
    # 对数版上限取 3.0e5 与谱峰值上方半个数级中的较大者。
    _apply_scale(ax, scale, peak,
                 log_top=max(3.0e5,
                             10.0 ** (np.log10(max(peak, 10.0)) + 0.5)),
                 linear_top=1.55 * peak)

    real_marker = None
    found_marker = None
    unknown_marker = None
    artifact_marker = None
    real = []
    for name in sorted(truth["components"]):
        eg, _ = max(lib[name], key=lambda p: p[1])
        real.append((name, float(eg)))
    real.sort(key=lambda r: r[1])
    row_right = [0.0, 0.0]
    for name, eg in real:
        c = float(_ch(eg))
        yv = float(np.interp(eg, E, y))
        real_marker, = ax.plot([c], [yv], linestyle="none", marker="v",
                               markersize=6.0, markerfacecolor="none",
                               markeredgecolor=GREY, markeredgewidth=1.2)
        w = len(name) * 0.0105
        xf = c / N_CH
        target = min(max(xf - 0.5 * w, 0.010), 0.985 - w)
        chosen = None
        for r, last in enumerate(row_right):
            x = max(target, last + 0.012)
            if x + w <= 0.985:
                row_right[r] = x + w
                chosen = (r, x)
                break
        if chosen is None:
            r = int(np.argmin(row_right))
            x = max(target, 0.010)
            row_right[r] = x + w
            chosen = (r, x)
        ax.annotate(name, xy=(c, yv),
                    xytext=(chosen[1], 0.605 - 0.080 * chosen[0]),
                    textcoords="axes fraction", fontsize=9,
                    ha="left", va="center", color=GREY,
                    bbox=dict(facecolor="white", edgecolor="none",
                              alpha=0.85, pad=0.4),
                    arrowprops=dict(arrowstyle="-", color=GREY,
                                    linewidth=0.5, alpha=0.25,
                                    shrinkA=2.0, shrinkB=3.0))

    found = sorted(result["nuclides"], key=lambda r: r["matched_peaks_keV"][0]
                   if r["matched_peaks_keV"] else 0.0)
    for i, item in enumerate(found):
        if not item["matched_peaks_keV"]:
            continue
        eg = float(item["matched_peaks_keV"][0])
        c = float(_ch(eg))
        found_marker, = ax.plot([c], [float(np.interp(eg, E, y))],
                                linestyle="none", marker="^", markersize=6.0,
                                color=RED)
        conf = (">0.999999" if item["confidence"] >= 0.999999
                else "%.4f" % item["confidence"])
        txt = "%s  z=%.1f  P%s  强度 %.2e" % (item["name"], item["z"],
                                              conf, item["strength_counts"])
        ax.text(0.500, 0.965 - 0.030 * i, txt, transform=ax.transAxes,
                fontsize=9, ha="left", va="top", color=RED)

    for eg in result["unexplained_peaks_keV"]:
        unknown_marker, = ax.plot([float(_ch(eg))],
                                  [float(np.interp(eg, E, y))],
                                  linestyle="none", marker="x", markersize=5.0,
                                  color=ORANGE)
    for eg in result.get("excluded_artifact_peaks_keV", []):
        artifact_marker, = ax.plot([float(_ch(eg))],
                                   [float(np.interp(eg, E, y))],
                                   linestyle="none", marker="x", markersize=5.0,
                                   color=GREY)

    handles, labels = [], []
    if real_marker is not None:
        handles.append(real_marker)
        labels.append("真实核素")
    if found_marker is not None:
        handles.append(found_marker)
        labels.append("反推核素及置信度、强度")
    if unknown_marker is not None:
        handles.append(unknown_marker)
        labels.append("未解释峰")
    if artifact_marker is not None:
        handles.append(artifact_marker)
        labels.append("伪峰能区剔除")
    if handles:
        # 线性纵轴下左侧低能峰占满画布，图例移到右侧低计数区；对数纵轴
        # 下各峰高度接近，沿用左下位置。
        loc = "lower right" if scale == "linear" else "lower left"
        ax.legend(handles, labels, loc=loc, ncol=1)
    return save(fig, out)
