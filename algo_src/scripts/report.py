#!/usr/bin/env python3
"""汇总流水线报告。

读取各阶段落盘产物，输出纯文本报告，包含数据格式清单、核素库与应用场景、
刻度核验数值、单核素与混合核素的识别结果、图清单与 Makefile 目标说明。
"""

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from specpipe import config as cfgmod, io, physics  # noqa: E402

ROOT = cfgmod.ROOT


def _fmt_conf(c):
    return ">0.999999" if c >= 0.999999 else "%.6f" % c


def _near_pairs(cfg, lib):
    """跨核素近邻线对数，能量差小于该能量处半高宽的一半。"""
    lines = sorted((float(e), n) for n, ls in lib.items() for e, _ in ls)
    out = 0
    for i, (e1, n1) in enumerate(lines):
        w = 0.5 * float(physics.fwhm(e1, cfg))
        for e2, n2 in lines[i + 1:]:
            if e2 - e1 > w:
                break
            if n1 != n2:
                out += 1
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", default="results/pipeline_report.txt", help="输出报告路径")
    args = ap.parse_args()
    cfg = cfgmod.load_all()
    L = []
    add = L.append

    add("CZT 能谱四阶段流水线报告")
    add("=" * 72)
    add("")
    add("运行环境为 WSL Linux，编排入口为项目根目录的 Makefile，解释器为 python3。")
    add("四个算法阶段分别放在 specpipe/fit.py、calibrate.py、deconvolve.py 与")
    add("identify.py，外部谱导入放在 import_spectra.py，探测器响应与峰形放在")
    add("physics.py，绘图放在 plotting.py。scripts 目录只承担命令行参数解析")
    add("与文件读写，不含算法。本项目不再生成模拟谱。")
    add("静态核素线表放在 config/nuclides.json，能量轴与算法阈值集中在")
    add("config/pipeline.json，应用场景与场景清单放在 config/scenes.json，")
    add("外部谱目录、文件变体与核素名映射放在 config/geant4.json。")
    add("")
    add("一、阶段与依赖")
    add("")
    add("外部谱导入与刻度都分成数据与绘图两步。make import 读取")
    add("data/Geant4sim 下的 Geant4 hSmear 谱，校验输入为 3000 道、每道 1 keV")
    add("后按面积守恒重采样到 6000 道、每道 0.5 keV，按目标峰计数缩放并统一乘")
    add("config/geant4.json 的 mca_scale_factor，混合场景由单核素谱线性叠加，")
    add("产出效率曲线、刻度谱与解谱用谱的数据文件，不做蒙特卡洛抽样。")
    add("谱与源强标度同步放大，刻度反推的全能峰效率不变。make import_draw")
    add("只读取这些文件绘图，能谱图横轴为道址、纵轴为 count，诊断图横轴")
    add("保留 keV。make simulation 与 make simulation_draw 是兼容别名。")
    add("make calibration 以四个刻度谱的 x、y 数据为输入，产出逐个核素的峰形拟合")
    add("结果、带标准不确定度的刻度样点表、能量刻度与响应矩阵，不产生图。")
    add("make calibration_draw 读取上述数据绘图，两类目标不改写对方的产物。")
    add("")
    add("拟合阶段输入两列谱数据的 x 与 y，输出每个峰的中心值、净面积、峰形参数")
    add("及其标准不确定度，并保存重建拟合曲线所需的全部参数。刻度阶段汇总多个谱")
    add("的拟合结果，配合已知能量与源强，输出能量刻度、峰形系数、响应矩阵与效率")
    add("拟合。解谱阶段以响应矩阵和测量能谱为输入，输出谱表。核素识别阶段只以")
    add("谱表为输入，效率拟合曲线与核素库作为静态先验资源由 config 目录提供，")
    add("识别层按应用场景标签从完整线表取子集，不读取原始能谱、响应矩阵或")
    add("导入真值。")
    add("")
    add("二、跨阶段数据格式")
    add("")
    add(io.format_schema())
    add("")
    add("三、核素库与应用场景")
    add("")
    src = cfg["nuclides"]
    lib_all = src["library"]
    n_nuc = len(lib_all)
    n_lines = sum(len(v["lines"]) for v in lib_all.values())
    all_E = [float(e) for v in lib_all.values() for e, _ in v["lines"]]
    ax = cfg["pipeline"]["energy_axis"]
    n_ch = int(ax["n_channels"])
    bin_w = float(ax["bin_keV"])
    add("静态线表在 config/nuclides.json，登记 %d 个核素、%d 条光子线，最低线"
        % (n_nuc, n_lines))
    add("%.2f keV，最高线 %.2f keV。强度单位为每 100 次母核衰变的光子数，"
        % (min(all_E), max(all_E)))
    add("config.py 读取时换算成每衰变光子数。多道系统取 %d 道、每道 %.1f keV，"
        % (n_ch, bin_w))
    add("覆盖 %.1f 至 %.1f keV，响应矩阵、绘图与核验范围由同一份配置推导。"
        % (float(ax["min_keV"]) + 0.5 * bin_w,
           float(ax["min_keV"]) + (n_ch - 0.5) * bin_w))
    add("plot-deconvolve 的解谱结果图以能量 keV 为主横轴，顶部附道址副轴，")
    add("每个峰位标出谱表拟合能量值；其余能谱图横轴显示道址，道址等于能量")
    add("除以 %.1f；诊断图横轴保留 keV，" % bin_w)
    add("半高宽、线性度与效率曲线仍按 keV 读数。导入谱与源强标度同步乘 %.2f，"
        % cfgmod.mca_scale_factor(cfg))
    add("计数保留浮点，全能峰效率与能量刻度不受该系数影响。")
    add("线表数据取自 %s。" % src["data_source"])
    add("")
    add("数据层不作筛选，谱导入、刻度与绘图使用完整库。识别层按应用场景标签取")
    add("子集，标签配置在 config/scenes.json 的 default_applications 与各场景的")
    default_apps = cfg["scenes"].get("default_applications",
                                     src.get("default_applications", []))
    used_apps, n_mixed = set(), 0
    for rec in cfgmod.scenes(cfg):
        used_apps.update(rec.get("applications", default_apps))
        if rec["kind"] == "mixed":
            n_mixed += 1
    unused_apps = [g for g in src["application_groups"] if g not in used_apps]
    add("applications 字段，命令行 --applications 可临时覆盖。%d 个应用组的规模如下。"
        % len(src["application_groups"]))
    for g, desc in src["application_groups"].items():
        names = [n for n, v in lib_all.items() if g in v.get("applications", [])]
        nl = sum(len(lib_all[n]["lines"]) for n in names)
        add("  %-24s 核素 %2d  线 %3d   %s" % (g, len(names), nl, desc))
    add("")
    add("识别层另外施加四项过滤。共享线表登记的 %.2f keV 湮没辐射不参与打分；"
        % float(src["shared_lines_keV"][0]))
    add("identification_exclude 列出的库线不参与打分；低于 %.1f keV 提峰门槛的线"
        % float(src["low_energy_cutoff_keV"]))
    add("与超出能量轴上限的线一并丢弃。过滤后无可用线的核素不进入解混矩阵。")
    dflt = default_apps
    dlib = cfgmod.identification_library(cfg, dflt)
    add("流水线默认只启用 %s，识别矩阵为 %d 列、%d 条线。产品按销售场景在"
        % (", ".join(dflt), len(dlib), sum(len(v) for v in dlib.values())))
    add("scenes.json 里更换标签，线表本身不改动。%d 个混合场景按成分核素所属标签组"
        % n_mixed)
    add("显式指定集合，全部场景共启用 %d 个应用组。" % len(used_apps))
    add("")
    add("511.00 keV 湮没辐射是正电子核素共用线，库内统一按共享线剔除。18F、")
    add("11C、13N、15O 只有这一条线，过滤后不进入识别矩阵，不能单凭能谱定性，")
    add("需半衰期或给药记录辅助。125I 与 129I 的线全部低于 %.1f keV 门槛，"
        % float(src["low_energy_cutoff_keV"]))
    add("同样不参与识别。131I 的 80.185 keV 与 133Ba 的 80.99 keV 在当前")
    add("分辨率下不可分辨，前者按 identification_exclude 剔除。110mAg 的")
    add("657.76 keV 与 137Cs 的 661.66 keV 同样不可分辨，识别结果会列入")
    add("不可分辨候选组。508 至 514 keV 的观测峰按 artifact_windows_keV")
    add("整体剔除，避免正电子湮没辐射连上 232Th 的 510.77 keV 线。")
    add("")
    full_lib = cfgmod.identification_library(cfg, [])
    n_full = _near_pairs(cfg, full_lib)
    n_base = _near_pairs(cfg, dlib)
    add("不做标签筛选而直接对全库解混时，过滤后的 %d 个核素之间存在 %d 组"
        % (len(full_lib), n_full))
    add("跨核素近邻线对，能量差小于该能量处半高宽的一半；默认识别集内该")
    add("数值为 %d 组。候选列增多会把同一条观测峰分给多个核素，压低 z 值并"
        % n_base)
    add("抬高误报，按销售场景收敛候选集是主要控制手段。已建验证场景覆盖")
    used_sorted = sorted(used_apps)
    for i in range(0, len(used_sorted), 3):
        add("  %s" % "、".join(used_sorted[i:i + 3]))
    if unused_apps:
        add("其余 %d 个应用组尚无独立验证场景，识别参数未针对这些组单独"
            % len(unused_apps))
        add("标定，产品定型前应补充场景谱并逐组核验。")
    add("")
    add("四、刻度核验")
    add("")
    er = io.read_json(ROOT / "data/model/energy_response.json")
    ef = io.read_json(ROOT / "data/model/efficiency_fit.json")
    pts = io.read_table(ROOT / "data/fit/calibration_points.csv",
                        ["spectrum_id", "nuclide", "E_nominal_keV",
                         "E_fit_keV", "s_E_keV", "fwhm_keV", "s_fwhm_keV",
                         "chi2_red"])
    add("刻度谱取自 241Am、57Co、137Cs、60Co 四个核素，共 %d 个刻度样点，"
        % len(pts))
    add("标称能量覆盖 59.54 至 1332.49 keV。扩展线表中的其余核素不参与刻度，")
    add("只在导入场景与识别层使用。能量刻度最大残差 %.3f keV，效率拟合最大"
        % er["energy_calibration"]["max_abs_residual_keV"])
    add("相对偏差 %.2f%%。" % (100 * ef["max_relative_deviation"]))
    add("逐条库线的拟合结果如下，正负号后为标准不确定度，即刻度图误差棒的半长。")
    for r in pts:
        add("  %-7s %-7s  标称 %8.2f  中心 %8.3f ± %.3f  半高宽 %6.3f ± %.3f  约化卡方 %.2f"
            % (r["spectrum_id"], r["nuclide"], float(r["E_nominal_keV"]),
               float(r["E_fit_keV"]), float(r["s_E_keV"]),
               float(r["fwhm_keV"]), float(r["s_fwhm_keV"]),
               float(r["chi2_red"])))
    fc = cfg["pipeline"]["fit"]
    if str(fc.get("peak_shape", "pearson4")) == "symmetric":
        add("外部 Geant4 谱经高斯卷积展宽，峰形对称。拟合把 nu 与 eps 固定为零，")
        add("m 固定为 %.1f，只解尺度 a 与整体峰位偏移，半高宽的不确定度只由"
            % float(fc["symmetric_m"]))
        add("尺度 a 的拟合方差传播。低能侧按 %.1f 倍半高宽、高能侧按 %.1f 倍"
            % (float(fc["window_fwhm_low"]), float(fc["window_fwhm_high"])))
        add("半高宽取拟合窗，把电荷收集拖尾与 Cd/Te K 逃逸伴峰留在窗外。外部")
        add("谱无统计涨落，拟合权重另按谱高的 %.0f%% 计入模型失配项。"
            % (100 * float(fc["model_mismatch_fraction"])))
    else:
        add("半高宽的不确定度由 a、nu、m 的拟合协方差子块传播得到。")
    add("能量刻度残差的不确定度取峰中心的标准不确定度。57Co 的 122.06 与 136.47 keV 属于同一")
    add("拟合组，共享峰形参数，两条线给出相同半高宽，与各自能量的模型值之差")
    add("反映组内共享约束，不是拟合失效；偏差图上 136.47 keV 点因此低于零线。")
    add("能谱展宽与响应矩阵共用 Geant4 的分段 FWHM 平方模型，三个锚点为")
    add("59.54 keV 处 6%、122.06 keV 处 5% 与 661.66 keV 处 1.487%，锚点之间")
    add("按 FWHM 平方线性插值，低能段含 Fano 项、常数电子学噪声与收集不均匀项，")
    add("最高锚点以上按第二段斜率加 Fano 项外推。各核验点如下。")
    for c in er["fwhm_model"]["check_points"]:
        add("  能量 %8.2f keV    半高宽 %7.3f keV    相对 %6.2f%%"
            % (c["E_keV"], c["fwhm_keV"], 100 * c["relative"]))
    add("")
    rows = io.read_table(ROOT / "data/model/efficiency.csv",
                         ["E_keV", "eps_intrinsic", "eps_absolute"])
    add("Geant4 效率曲线插值到配置能量点后的代表值如下，完整表在")
    add("data/model/efficiency.csv，原始表在 data/Geant4sim/efficiency_curve.csv。")
    for r in rows:
        e = float(r["E_keV"])
        if any(abs(e - t) < 0.01 for t in [59.54, 661.66, 1332.49, 3000.0]):
            add("  能量 %8.2f keV    本征效率 %8.4f%%    绝对效率 %9.6f%%"
                % (e, 100 * float(r["eps_intrinsic"]), 100 * float(r["eps_absolute"])))
    add("效率曲线来自 Geant4 光子输运模拟，覆盖 10 至 10000 keV，导入时按")
    add("双对数插值到 config/pipeline.json 给出的能量点。识别层使用的效率拟合")
    add("仍由刻度谱的净峰面积与源强标度反推，与导入时的谱缩放无关。")
    add("效率拟合取 log E 的三次多项式。样点只有 6 个，阶数升到四次或五次虽")
    add("能压低样点偏差，却会在 1332 keV 以上翻转下降趋势，2614 keV 处的")
    add("效率反而高于 1332 keV。三次式保留单调外推行为，样点处的偏差作")
    add("为代价接受。该拟合只作识别层的相对权重，不用于活度定值。")
    add("")
    add("五、单核素与混合核素识别结果")
    add("")
    total_fp = total_fn = 0
    for rec in cfgmod.scenes(cfg):
        sid = rec["id"]
        truth = io.read_json(ROOT / "data/scenes" / (sid + ".truth.json"))
        res = io.read_json(ROOT / "data/id" / (sid + ".json"))
        real = set(truth["components"])
        found = set(x["name"] for x in res["nuclides"])
        fp, fn = len(found - real), len(real - found)
        total_fp += fp
        total_fn += fn
        apps = res.get("applications")
        app_txt = ", ".join(apps) if apps else "未筛选，全库"
        add("%s  类型 %s  真实核素 %s" % (sid, rec["kind"], ", ".join(sorted(real))))
        add("  识别库 %d 列，应用场景标签 %s" % (res.get("library_size", 0), app_txt))
        add("  谱表 %d 条峰，识别 %d 个核素，误报 %d，漏报 %d，未解释峰 %d 条，最大标准化残差 %.2f"
            % (res["n_peaks"], len(found), fp, fn,
               len(res["unexplained_peaks_keV"]),
               res["max_standardized_residual"]))
        for x in res["nuclides"]:
            add("    %-8s  z=%6.2f  置信度 %s  强度 %12.1f 计数  相对强度 %.3f  匹配峰 %s"
                % (x["name"], x["z"], _fmt_conf(x["confidence"]),
                   x["strength_counts"], x["relative_strength"],
                   ", ".join("%.2f" % e for e in x["matched_peaks_keV"])))
        if res["indistinguishable_groups"]:
            add("    不可分辨候选组 %s" % res["indistinguishable_groups"])
        if res.get("excluded_artifact_peaks_keV"):
            add("    伪峰能区剔除 keV %s" % res["excluded_artifact_peaks_keV"])
        up = res["unexplained_peaks_keV"]
        for k in range(0, len(up), 8):
            add("    未解释峰 keV %s"
                % ", ".join("%.2f" % e for e in up[k:k + 8]))
        add("")
    add("全部场景合计误报 %d 个，漏报 %d 个。置信度由 z 值按双侧正态分布换算，"
        % (total_fp, total_fn))
    add("强度为该核素在谱表上解释的峰面积总和，不作活度定值。识别库列数由")
    add("标签子集决定，各场景按成分核素指定标签组，共线核素在不可分辨候选组中列出。")
    add("外部 Geant4 谱保留了 Cd/Te K 逃逸伴峰、电子对效应的逃逸峰、康普顿")
    add("边与特征 X 射线，解析响应矩阵只包含全能峰，反卷积会把这些结构还原")
    add("成谱表上的弱峰。这些峰与核素线表不匹配，不构成误报，但会拉高最大")
    add("标准化残差并进入未解释峰清单，供人工复核。外部谱是期望值谱，峰面积")
    add("不确定度不含统计涨落，标准化残差的绝对值不宜按泊松谱的尺度解读。")
    add("")
    add("六、绘图产物")
    add("")
    add("能谱全轴图横轴按能量轴配置取 %d 道，对应上限 %.1f keV，效率曲线、"
        % (cfgmod.n_channels(cfg), cfgmod.axis_max_keV(cfg)))
    add("响应矩阵与模型图按 keV 同步延伸到该上限。能谱图按两种纵轴各出一版。")
    add("无后缀文件为从零起的线性纵轴，峰高比例与连续谱平台可直接读出；")
    add("带 _log 后缀的文件为对数纵轴，下限取 1 计数，弱峰与本底起伏不被强峰压平。")
    add("两类文件各自独立，数据相同，纵轴尺度不同。")
    add("plots/efficiency.png 为 5 mm CZT 探测效率变化曲线，保持双对数坐标。")
    add("plots/cal 目录为每个刻度谱出线性与对数两张图，标出拟合用刻度线的")
    add("能量值 keV。plots/calibration 目录为刻度结果图，四个核素各有线性与对数")
    add("两张拟合图，谱数据点带泊松误差棒并叠加拟合曲线与本底；三张能量")
    add("分辨率图的样点带半高宽不确定度误差棒，其中偏差图把误差棒放大到")
    add("可见尺度；线性度图的样点带峰中心不确定度误差棒。拟合图横轴按该次")
    add("拟合窗口自适应道址，只显示参与拟合的道，峰位与半高宽数值仍以 keV")
    add("标注。这些刻度图各配一份同名矢量 PDF，中文随文件嵌入。")
    add("plots/model 目录含四个峰形系数、峰形族、响应矩阵、效率刻度，以及")
    add("依赖解谱产物的 MLEM 收敛与双线解卷积效果图。")
    add("plots/spectra 目录为每个导入场景谱出线性与对数两张图。")
    add("plots/deconv 目录每个场景五张图，解谱前的能谱与原谱解谱叠加图各有")
    add("线性与对数两版，主横轴为能量 keV、顶部附道址副轴，逐峰标出谱表")
    add("拟合能量值，低能密集区的标注用引线指回各自峰位；叠加图的右轴为")
    add("解卷积幅度，保持线性；另有真值与解谱结果对比的散点图一张，")
    add("样点标出对应能量 keV。")
    add("plots/identify 目录每个场景线性与对数两张图，在能谱上标出真实")
    add("核素、反推核素、置信度与探测强度。反推核素的统计文字集中列在右上，")
    add("真实核素名按主峰位置横向避让后用细引线指回对应标记。")
    add("")
    add("七、Makefile 目标")
    add("")
    for t, d in TARGETS:
        add("  %-22s %s" % (t, d))
    add("")
    add("单独重跑某一阶段时删除对应产物即可，make 会按依赖关系重新生成下游文件。")
    add("改 config/scenes.json 的标签后，make 会把配置文件的时间戳变化传给")
    add("识别目标，重新生成 data/id 下的结果，其他阶段产物不受影响。")
    add("make clean 清空 data 与 plots 下的生成物，保留 config、specpipe 与 scripts。")

    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text("\n".join(L) + "\n", encoding="utf-8")
    print("报告已写出 %s，全部场景合计误报 %d 个，漏报 %d 个"
          % (out, total_fp, total_fn))


TARGETS = [
    ("make help", "列出全部目标与运行方式"),
    ("make import", "只产数据文件，导入 Geant4 谱、效率曲线与真值记录"),
    ("make import_draw", "只产绘图，效率曲线图与能谱图的线性、对数两版"),
    ("make import-curve", "把 Geant4 效率曲线插值到配置能量点"),
    ("make import-calibration", "导入单核素刻度谱与真值记录"),
    ("make import-scenes", "导入单核素谱与线性叠加的混合谱"),
    ("make simulation", "make import 的兼容别名，语义为导入"),
    ("make plot-efficiency", "绘制探测效率变化曲线"),
    ("make plot-calibration", "绘制全部刻度能谱，线性与对数各一张"),
    ("make plot-spectra", "绘制全部导入场景能谱，线性与对数各一张"),
    ("make calibration", "只产刻度数据，拟合结果、刻度样点表与响应矩阵"),
    ("make fit-calibration", "对四个刻度能谱做峰形拟合，输出峰中心与不确定度"),
    ("make model", "汇总拟合结果，输出刻度样点表、能量刻度与响应矩阵"),
    ("make calibration_draw", "绘制刻度结果图、分辨率图、线性度图与模型图"),
    ("make plot-fit", "四个核素拟合图，线性与对数、PNG 与矢量 PDF 各一版"),
    ("make plot-resolution", "三张能量分辨率图，样点带误差棒，PNG 与 PDF 各一版"),
    ("make plot-linearity", "能量刻度残差图，样点带误差棒，PNG 与 PDF 各一版"),
    ("make plot-model", "峰形系数、峰形族、响应矩阵与效率刻度图"),
    ("make deconvolve", "对全部场景做 MLEM 解谱并输出谱表"),
    ("make plot-deconvolve", "每个场景绘制五张解谱图，含两版纵轴的原谱与叠加图"),
    ("make plot-article", "MLEM 收敛与论文双线解卷积效果图"),
    ("make identify", "对全部谱表做核素识别，识别库按应用场景标签筛选"),
    ("make plot-identify", "绘制真实核素与反推核素对照图，线性与对数各一张"),
    ("make report", "汇总报告，含核素库规模与应用标签清单"),
    ("make verify", "核验产物格式、能量轴与识别结果"),
    ("make all", "按依赖顺序执行全部目标"),
    ("make clean", "清空生成数据、图与报告"),
]


if __name__ == "__main__":
    main()
