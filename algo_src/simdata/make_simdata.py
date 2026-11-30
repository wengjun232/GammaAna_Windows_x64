# -*- coding: utf-8 -*-
"""给刻度谱与场景谱叠加多道采集基线，生成 Simdatas 数据。

实测文件 Imdetek.Spe 是 10000 Bq 的 241Am 谱，没有能量刻度。脚本先从
$ROI 圈出的 59.54 keV 峰求质心，得到实测谱每道对应的能量，再按能量等价
把低道 pedestal 噪声峰映射到 6000 道、0.5 keV 每道的输出网格。

计数水平按放射源活度定标。信号谱按实测 59.5 keV 净峰面积与活时间比折算，
使 241Am 刻度谱对应 10000 Bq、活时间 300 s 的一次采集。pedestal 属电子学
噪声，只按活时间比放大，不随源活度变；连续本底按实测平台本底折算。叠加后
逐道作泊松抽样，写出 GammaSense 可直接读入的 SPE 与便于核对的 CSV。

只用标准库，不依赖 numpy。参数集中在下方配置区，改完直接重跑本脚本。
"""

import csv
import math
import os
import random
import re
import statistics
from datetime import datetime
from pathlib import Path

# ---------------------------------------------------------------- 配置区
MEASURED_SPE = Path(os.environ.get("GAMMASENSE_MEASURED_SPE") or "E:/CZT_test/2026-10-20/Imdetek.Spe")
CSV_ROOT = Path(os.environ.get("GAMMASENSE_CSV_ROOT") or "C:/Users/wengjun/WorkBuddy/2026-11-09-10-02-13/data/export/csv")
OUT_DIR = Path(os.environ.get("GAMMASENSE_SIM_OUT") or str(Path(__file__).resolve().parent))

GROUPS = ("cal", "scenes")
N_CHANNELS = 6000
BIN_KEV = 0.5
FULL_SCALE_KEV = 3000.0

# 实测谱是 10000 Bq 的 241Am，输出谱的源活度也定在 10000 Bq
SOURCE_ACTIVITY_BQ = 10000.0
REFERENCE_ACTIVITY_BQ = 10000.0
AM241_PEAK_KEV = 59.54

# activity 按 10000 Bq 定标信号谱；keep 保留流水线的原始计数强度
SIGNAL_MODE = "activity"

# 实测谱噪声峰的截断道，80 至 100 道用作平台水平估计
PEDESTAL_TAIL_CHANNEL = 100
PEDESTAL_PLATEAU_FROM = 80
PEDESTAL_PLATEAU_TO = 200

# 连续本底形状，取自 config/pipeline.json 停用的 simulation 段
BACKGROUND_CONST = 12.0
BACKGROUND_EXP_AMP = 45.0
BACKGROUND_EXP_SCALE_KEV = 320.0

# 自动算出基线后再整体放大或缩小，1.0 为实测量级
PEDESTAL_SCALE = 1.0
BACKGROUND_SCALE = 1.0

POISSON_NOISE = True
LIVE_SECONDS = 300.00
REAL_SECONDS = 330.00
SEED = 20261123

MAKE_PREVIEW = True
PREVIEW_NAME = "241Am"
# ---------------------------------------------------------------- 配置区结束


def read_measured_spe(path):
    """读实测 SPE，返回计数、活时间、实时间与 ROI 起止道。"""
    lines = path.read_bytes().decode("latin-1").splitlines()
    idx = lines.index("$DATA:")
    row = idx + 1
    head = lines[row].split()
    if len(head) == 2 and head[0].isdigit() and head[1].isdigit():
        row += 1
    counts = []
    while row < len(lines):
        text = lines[row].strip()
        if not text or text.startswith("$"):
            break
        try:
            counts.append(int(float(text)))
        except ValueError:
            break
        row += 1
    if len(counts) < 2:
        raise ValueError("实测文件中没有读到有效的谱数据")
    tim = lines[lines.index("$MEAS_TIM:") + 1].split()
    live, real = float(tim[0]), float(tim[1])
    roi = None
    k = lines.index("$ROI:") + 1
    if k < len(lines) and lines[k].strip() == "1":
        pair = re.fullmatch(r"\s*(\d+)\s+(\d+)\s*", lines[k + 1])
        if pair:
            roi = (int(pair.group(1)), int(pair.group(2)))
    return counts, live, real, roi


def linear_baseline(counts, lo, hi, left, right):
    """两侧带中位数定一条直线，返回基线与扣除后的净峰面积。"""
    l_mid = (left[0] + left[1] - 1) / 2.0
    r_mid = (right[0] + right[1] - 1) / 2.0
    l_val = statistics.median(counts[left[0]:left[1]])
    r_val = statistics.median(counts[right[0]:right[1]])
    slope = (r_val - l_val) / (r_mid - l_mid)

    def base(c):
        return l_val + slope * (c - l_mid)

    net = sum(max(0.0, float(counts[c]) - base(c))
              for c in range(lo, hi + 1))
    return base, net, l_val, r_val


def peak_centroid(counts, roi, base):
    """ROI 内按扣除基线的权重求质心，作为 59.54 keV 的实测道址。"""
    lo, hi = roi
    weights = [max(0.0, float(counts[c]) - base(c))
               for c in range(lo, hi + 1)]
    total = sum(weights)
    if total <= 0.0:
        raise ValueError("实测谱 ROI 内没有可辨认的 59.54 keV 峰")
    return sum(c * w for c, w in zip(range(lo, hi + 1), weights)) / total


def read_signal_csv(path):
    """读流水线的 E_keV,counts 两列谱。"""
    energies, counts = [], []
    with path.open("r", encoding="utf-8-sig", newline="") as fp:
        reader = csv.reader(fp)
        next(reader, None)
        for row in reader:
            if len(row) < 2:
                continue
            energies.append(float(row[0]))
            counts.append(float(row[1]))
    if len(counts) < 2:
        raise ValueError("谱文件数据不足：%s" % path.name)
    return energies, counts


def rebin_area(hist, n_out):
    """直方图按面积守恒重采样，输入与输出都覆盖同一个能量范围。"""
    n_in = len(hist)
    if n_in == n_out:
        return list(hist)
    out = [0.0] * n_out
    for i in range(n_out):
        a = i * n_in / n_out
        b = (i + 1) * n_in / n_out
        j = int(math.floor(a))
        total = 0.0
        while j < n_in and j < b:
            lo = max(a, float(j))
            hi = min(b, float(j + 1))
            if hi > lo:
                total += hist[j] * (hi - lo)
            j += 1
        out[i] = total
    return out


def integrate_range(hist, a, b):
    """按连续道坐标积分直方图，边界道按覆盖比例计入。"""
    j = int(math.floor(a))
    total = 0.0
    while j < len(hist) and j < b:
        lo = max(a, float(j))
        hi = min(b, float(j + 1))
        if hi > lo:
            total += hist[j] * (hi - lo)
        j += 1
    return total


def pedestal_template(measured, kev_per_ch):
    """按能量等价把实测噪声峰搬到输出网格，形状归一到峰值为 1。

    输出道宽 0.5 keV，实测道宽约 0.118 keV，一个输出道覆盖约 4.2 个实测道。
    积分按面积守恒，噪声峰因此落在输出谱第 4 至 24 道，对应约 2 至 12 keV。
    """
    start = next(i for i, v in enumerate(measured) if v > 0)
    tail_plateau = statistics.median(
        measured[PEDESTAL_PLATEAU_FROM:PEDESTAL_TAIL_CHANNEL])
    core = [0.0] * len(measured)
    for i in range(start, min(PEDESTAL_TAIL_CHANNEL, len(measured))):
        core[i] = max(0.0, float(measured[i]) - tail_plateau)
    step = BIN_KEV / kev_per_ch
    reb = [integrate_range(core, i * step, (i + 1) * step)
           for i in range(N_CHANNELS)]
    peak = max(reb)
    if peak <= 0:
        raise ValueError("实测谱中没有提取到 pedestal 噪声峰")
    shape = [v / peak for v in reb]
    measured_peak = max(measured[:PEDESTAL_TAIL_CHANNEL])
    return shape, measured_peak, start, tail_plateau


def background_template():
    """连续本底形状，低能端峰值为 1，随能量按指数缓降到常数平台。"""
    norm = BACKGROUND_CONST + BACKGROUND_EXP_AMP
    out = []
    for i in range(N_CHANNELS):
        energy = (i + 0.5) * BIN_KEV
        value = BACKGROUND_CONST + BACKGROUND_EXP_AMP * math.exp(
            -energy / BACKGROUND_EXP_SCALE_KEV)
        out.append(value / norm)
    return out


def poisson_sample(lam, rng):
    """泊松抽样。小均值用乘积法，大均值用高斯近似，结果为非负整数。"""
    if lam <= 0:
        return 0
    if lam < 30:
        limit = math.exp(-lam)
        k, p = 0, 1.0
        while p > limit:
            k += 1
            p *= rng.random()
        return k - 1
    value = rng.gauss(lam, math.sqrt(lam))
    return max(0, int(round(value)))


def write_spe(path, counts, name, group, source, meta, measured_at,
              is_background=False):
    """按 GammaSense 的 SPE 段落结构写文件，CRLF 换行，数据每行一个计数。"""
    stamp = measured_at.strftime("%m/%d/%Y %H:%M:%S")
    lines = [
        "$SPEC_ID:",
        ("GammaSense 模拟谱 %s，6000 道，0.5 keV 每道，10000 Bq，含多道采集基线"
         % name),
        "$SPEC_REM:",
        "DET# CZT",
        "DETDESC# %s" % name,
        "AP# GammaSense 1.0",
        "NCHAN# %d" % len(counts),
        "BINKEV# %.6f" % BIN_KEV,
        "OFFSETKEV# 0.000000",
        "SOURCE# %s" % source,
        "CATEGORY# %s" % group,
        "BASELINE# Imdetek.Spe",
        "ACTIVITY_BQ# %.2f" % SOURCE_ACTIVITY_BQ,
        "AM241_PEAK_CHANNEL# %.2f" % meta["peak_channel"],
        "MEASURED_KEV_PER_CHANNEL# %.8f" % meta["kev_per_ch"],
        "SIGNAL_SCALE# %.8f" % meta["signal_scale"],
        "PEDESTAL_PEAK# %d" % meta["ped_peak"],
        "BACKGROUND_PEAK# %d" % meta["bg_peak"],
        "POISSON# %s" % ("on" if POISSON_NOISE else "off"),
        "SIGNAL# %s" % ("none" if is_background else "Geant4"),
        "$DATE_MEA:",
        stamp,
        "$MEAS_TIM:",
        "%.2f %.2f" % (LIVE_SECONDS, REAL_SECONDS),
        "$DATA:",
        "0 %d" % (len(counts) - 1),
    ]
    lines.extend(str(int(v)).rjust(8) for v in counts)
    lines.extend([
        "$ROI:",
        "0",
        "$PRESETS:",
        "None",
        "0",
        "0",
        "$ENER_FIT:",
        "0 1",
        "$MCA_CAL:",
        "3",
        "0.000000 %.6f 0.000000" % BIN_KEV,
        "$SHAPE_CAL:",
        "3",
        "0 0 0",
    ])
    path.write_bytes(("\r\n".join(lines) + "\r\n").encode("utf-8"))


def write_csv(path, counts):
    """两列 CSV，第一列为道中心能量，第二列为整数计数。"""
    buf = ["E_keV,counts"]
    for i, v in enumerate(counts):
        buf.append("%.6f,%d" % ((i + 0.5) * BIN_KEV, int(v)))
    path.write_text("\n".join(buf) + "\n", encoding="utf-8")


def write_template(path, pedestal, background, ped_peak, bg_peak):
    buf = ["channel,E_keV,pedestal_counts,background_counts,total_expected_counts"]
    for i in range(N_CHANNELS):
        p = pedestal[i] * ped_peak
        b = background[i] * bg_peak
        buf.append("%d,%.6f,%.3f,%.3f,%.3f"
                   % (i, (i + 0.5) * BIN_KEV, p, b, p + b))
    path.write_text("\n".join(buf) + "\n", encoding="utf-8")


def make_preview(path, name, original, with_baseline):
    """画一张原始谱与叠加基线谱的对数对比图。"""
    try:
        from PIL import Image, ImageDraw, ImageFont
    except ImportError:
        return False
    font_path = "C:/Windows/Fonts/msyh.ttc"
    try:
        f_label = ImageFont.truetype(font_path, 19)
        f_tick = ImageFont.truetype(font_path, 15)
    except OSError:
        f_label = ImageFont.load_default()
        f_tick = f_label
    width, height = 1080, 560
    left, right, top, bottom = 86, 1040, 34, 486
    image = Image.new("RGB", (width, height), (255, 255, 255))
    draw = ImageDraw.Draw(image)
    y_max = 7.0

    def px(energy):
        return left + (right - left) * energy / FULL_SCALE_KEV

    def py(value):
        v = math.log10(max(0.0, value) + 1.0) / y_max
        return bottom - (bottom - top) * min(1.0, v)

    draw.rectangle((left, top, right, bottom), outline=(176, 184, 194), width=1)
    for e in range(0, 3001, 500):
        x = px(e)
        draw.line((x, top, x, bottom), fill=(235, 238, 242))
        draw.text((x - 12, bottom + 8), str(e), font=f_tick, fill=(70, 78, 88))
    for k in range(0, int(y_max) + 1):
        y = bottom - (bottom - top) * k / y_max
        draw.line((left, y, right, y), fill=(235, 238, 242))
        draw.text((left - 46, y - 9), "1e%d" % k, font=f_tick,
                  fill=(70, 78, 88))
    draw.text((left + 410, bottom + 36), "能量 keV", font=f_label,
              fill=(40, 48, 58))
    draw.text((left - 6, 6), "计数，对数刻度", font=f_tick, fill=(40, 48, 58))

    for data, color in ((original, (166, 174, 184)),
                        (with_baseline, (36, 96, 168))):
        points = []
        for i, v in enumerate(data):
            points.append((px((i + 0.5) * BIN_KEV), py(v)))
        draw.line(points, fill=color, width=1 if color[0] > 100 else 2)

    lx, ly = left + 22, top + 16
    draw.line((lx, ly + 8, lx + 30, ly + 8), fill=(166, 174, 184), width=2)
    draw.text((lx + 38, ly), "原始模拟谱", font=f_tick, fill=(70, 78, 88))
    draw.line((lx + 160, ly + 8, lx + 190, ly + 8), fill=(36, 96, 168), width=2)
    draw.text((lx + 198, ly), "10000 Bq 定标并叠加采集基线", font=f_tick,
              fill=(70, 78, 88))
    draw.text((left + 22, top + 44), name, font=f_tick, fill=(70, 78, 88))
    image.save(path)
    return True


def main():
    measured, meas_live, meas_real, roi = read_measured_spe(MEASURED_SPE)
    if roi is None:
        raise ValueError("实测谱没有给出 59.54 keV 峰的 ROI")
    lo, hi = roi
    left = (max(0, lo - 35), lo - 5)
    right = (hi + 6, min(len(measured), hi + 36))
    base, ref_net, l_val, r_val = linear_baseline(measured, lo, hi, left, right)
    peak_ch = peak_centroid(measured, roi, base)
    kev_per_ch = AM241_PEAK_KEV / peak_ch
    time_scale = LIVE_SECONDS / meas_live
    activity_ratio = SOURCE_ACTIVITY_BQ / REFERENCE_ACTIVITY_BQ

    pedestal, measured_ped_peak, ped_start, tail_plateau = pedestal_template(
        measured, kev_per_ch)
    background = background_template()

    sources = []
    for group in GROUPS:
        folder = CSV_ROOT / group
        for path in sorted(folder.glob("*.csv")):
            energies, signal = read_signal_csv(path)
            if len(signal) != N_CHANNELS:
                signal = rebin_area(signal, N_CHANNELS)
            sources.append((group, path.stem, signal,
                            "data/export/csv/%s/%s" % (group, path.stem)))
    if not sources:
        raise FileNotFoundError("没有找到刻度谱或场景谱：%s" % CSV_ROOT)

    am = next((s for g, n, s, _ in sources
               if g == "cal" and n == PREVIEW_NAME), None)
    if am is None:
        raise FileNotFoundError("没有找到 241Am 刻度谱，无法按活度定标")
    sim_lo = int(math.floor(lo * kev_per_ch / BIN_KEV))
    sim_hi = int(math.floor(hi * kev_per_ch / BIN_KEV))
    sim_left = (max(0, sim_lo - 8), sim_lo)
    sim_right = (sim_hi + 1, min(N_CHANNELS, sim_hi + 9))
    _, sim_net, _, _ = linear_baseline(am, sim_lo, sim_hi,
                                       sim_left, sim_right)
    if sim_net <= 0:
        raise ValueError("241Am 模拟谱的 59.5 keV 净峰面积为零")
    target_net = ref_net * time_scale * activity_ratio
    signal_scale = 1.0 if SIGNAL_MODE == "keep" else target_net / sim_net

    # 噪声峰是电子学计数率，只随活时间变，与源活度无关
    ped_peak = int(round(measured_ped_peak * time_scale * PEDESTAL_SCALE))
    # 连续本底随源活度变，按实测平台折算到 0.5 keV 输出道
    plateau = statistics.median(
        measured[PEDESTAL_PLATEAU_FROM:PEDESTAL_PLATEAU_TO])
    plateau_energy = 0.5 * (PEDESTAL_PLATEAU_FROM +
                            PEDESTAL_PLATEAU_TO) * kev_per_ch
    shape_at = (BACKGROUND_CONST + BACKGROUND_EXP_AMP *
                math.exp(-plateau_energy / BACKGROUND_EXP_SCALE_KEV)
                ) / (BACKGROUND_CONST + BACKGROUND_EXP_AMP)
    plateau_per_out = plateau * (BIN_KEV / kev_per_ch) * \
        time_scale * activity_ratio
    bg_peak = int(round(plateau_per_out / shape_at * BACKGROUND_SCALE))
    baseline = [pedestal[i] * ped_peak + background[i] * bg_peak
                for i in range(N_CHANNELS)]

    meta = dict(peak_channel=peak_ch, kev_per_ch=kev_per_ch,
                signal_scale=signal_scale, ped_peak=ped_peak, bg_peak=bg_peak)
    measured_at = datetime.now()

    for group in GROUPS:
        (OUT_DIR / group).mkdir(parents=True, exist_ok=True)

    rng = random.Random(SEED)
    preview_data = {}
    for group, name, signal, source in sources:
        expected = [signal[i] * signal_scale + baseline[i]
                    for i in range(N_CHANNELS)]
        if POISSON_NOISE:
            counts = [poisson_sample(v, rng) for v in expected]
        else:
            counts = [int(round(v)) for v in expected]
        folder = OUT_DIR / group
        write_spe(folder / (name + ".Spe"), counts, name, group, source,
                  meta, measured_at)
        write_csv(folder / (name + ".csv"), counts)
        if group == "cal" and name == PREVIEW_NAME:
            preview_data = dict(original=am, result=counts)

    # 纯本底谱用独立随机序列，代表同一条件下另一次等时长本底采集
    bg_rng = random.Random(SEED + 1000)
    pure = ([poisson_sample(v, bg_rng) for v in baseline]
            if POISSON_NOISE else [int(round(v)) for v in baseline])
    write_spe(OUT_DIR / "background.Spe", pure, "background", "baseline",
              "Imdetek.Spe", meta, measured_at, is_background=True)
    write_csv(OUT_DIR / "background.csv", pure)
    write_template(OUT_DIR / "baseline_template.csv", pedestal, background,
                   ped_peak, bg_peak)

    if MAKE_PREVIEW and preview_data:
        make_preview(OUT_DIR / ("预览_%s.png" % PREVIEW_NAME), PREVIEW_NAME,
                     preview_data["original"], preview_data["result"])

    print("实测谱 %d 道，活时间 %.2f s，59.54 keV 峰质心 %.2f 道，"
          "每道 %.6f keV" % (len(measured), meas_live, peak_ch, kev_per_ch))
    print("ROI %d 至 %d 道，侧带平台 %.1f 与 %.1f counts 每道，"
          "净峰面积 %.0f counts" % (lo, hi, l_val, r_val, ref_net))
    print("信号谱对应窗口 %d 至 %d 道，净峰面积 %.0f counts，"
          "目标 %.0f counts" % (sim_lo, sim_hi, sim_net, target_net))
    print("源活度 %.0f Bq，活时间比 %.5f，信号缩放 %.6f"
          % (SOURCE_ACTIVITY_BQ, time_scale, signal_scale))
    print("pedestal 起点实测第 %d 道，噪声峰 %.0f counts，输出峰值 %d counts"
          % (ped_start, measured_ped_peak, ped_peak))
    print("平台本底 %.2f counts 每实测道，连续本底低能端 %d counts 每输出道"
          % (plateau, bg_peak))
    print("基线总量 %.0f counts，采集 %.2f s，实际 %.2f s"
          % (sum(baseline), LIVE_SECONDS, REAL_SECONDS))
    print("已写出 %d 组谱，SPE 与 CSV 各一份，另有纯本底谱与基线模板"
          % len(sources))
    print("输出目录 %s" % OUT_DIR)


if __name__ == "__main__":
    main()
