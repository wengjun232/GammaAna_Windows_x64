"""配置加载与只读访问。

所有可调参数集中在 config 目录，模块内不写死阈值。ROOT 由本文件位置推导，
Makefile 与 Windows 入口都从项目根目录调用，路径不依赖当前工作目录。
"""

from pathlib import Path

import numpy as np

from . import io

ROOT = Path(__file__).resolve().parent.parent
CONFIG_DIR = ROOT / "config"


def load(name):
    """按短名加载 config/<name>.json。"""
    return io.read_json(CONFIG_DIR / (name + ".json"))


def load_all():
    return dict(
        pipeline=load("pipeline"),
        nuclides=load("nuclides"),
        calibration=load("calibration"),
        scenes=load("scenes"),
        geant4=load("geant4"),
    )


def energy_axis(cfg):
    p = cfg["pipeline"]["energy_axis"]
    b = float(p["bin_keV"])
    n = int(p["n_channels"])
    return float(p["min_keV"]) + (np.arange(n) + 0.5) * b


def bin_keV(cfg):
    return float(cfg["pipeline"]["energy_axis"]["bin_keV"])


def n_channels(cfg):
    return int(cfg["pipeline"]["energy_axis"]["n_channels"])


def lines_of(library, name):
    """返回核素的库线，元素为能量 keV 与每衰变光子数。"""
    return [(float(e), float(i) / 100.0)
            for e, i in library[name]["lines"]]


def gamma_library(cfg):
    """谱导入与刻度使用的完整库，强度已换算成每衰变光子数。"""
    lib = cfg["nuclides"]["library"]
    return {name: lines_of(lib, name) for name in lib}


def axis_max_keV(cfg):
    """能量轴上限，绘图与核验共用，避免各处写死道数。"""
    p = cfg["pipeline"]["energy_axis"]
    return float(p["min_keV"]) + float(p["bin_keV"]) * int(p["n_channels"])


def mca_scale_factor(cfg):
    """导入谱统一乘的多道计数缩放系数。"""
    return float(cfg["geant4"]["mca_scale_factor"])


def channel_of(E, cfg):
    """能量 keV 换成从 0 起算的道址，供能谱绘图使用。"""
    p = cfg["pipeline"]["energy_axis"]
    return (np.asarray(E, float) - float(p["min_keV"])) / float(p["bin_keV"])


def input_bin_keV(cfg):
    """外部 Geant4 谱的道宽，与多道输出道宽分开保存。"""
    return float(cfg["geant4"]["bin_keV"])


def identification_library(cfg, applications=None):
    """识别库。

    按应用场景标签取核素子集，并剔除共享线、明确排除的库线、低于提峰
    门槛的线与超出能量轴的线。applications 为 None 时取配置中的默认标签
    组；传入空列表表示不按标签筛选。过滤后无可用线的核素不进入矩阵。
    """
    src = cfg["nuclides"]
    lib = src["library"]
    exclude = src.get("identification_exclude", {})
    shared = set(float(x) for x in src.get("shared_lines_keV", []))
    cutoff = float(src.get("low_energy_cutoff_keV", 0.0))
    emax = axis_max_keV(cfg)
    tags = (src.get("default_applications") if applications is None
            else applications)
    wanted = set(tags) if tags else None
    out = {}
    for name, rec in lib.items():
        if wanted is not None and not wanted.intersection(rec.get("applications", [])):
            continue
        drop = set(float(x) for x in exclude.get(name, []))
        lines = [(float(e), float(i) / 100.0) for e, i in rec["lines"]
                 if float(e) not in drop
                 and float(e) not in shared
                 and float(e) >= cutoff
                 and float(e) <= emax]
        if lines:
            out[name] = lines
    return out


def geant4_dir(cfg):
    """外部 Geant4 谱目录，由配置给出，不随工作目录变化。"""
    return ROOT / cfg["geant4"]["spectra_dir"]


def geant4_name(cfg, nuclide):
    """库内核素名换成 Geant4 导出文件名前缀。"""
    m = cfg["geant4"]["nuclide_map"]
    if nuclide not in m:
        raise KeyError("外部谱映射中没有 %s" % nuclide)
    return m[nuclide]


def geant4_spectrum_path(cfg, nuclide):
    g = cfg["geant4"]
    return geant4_dir(cfg) / (geant4_name(cfg, nuclide) + g["variant"])


def geant4_meta_path(cfg, nuclide):
    g = cfg["geant4"]
    return geant4_dir(cfg) / (geant4_name(cfg, nuclide) + g["meta_suffix"])


def geant4_efficiency_path(cfg):
    return geant4_dir(cfg) / cfg["geant4"]["efficiency_file"]


def calibration_spectra(cfg):
    return cfg["calibration"]["spectra"]


def calibration_by_id(cfg, sid):
    for rec in calibration_spectra(cfg):
        if rec["id"] == sid:
            return rec
    raise KeyError("刻度清单中没有 %s" % sid)


def scenes(cfg):
    return cfg["scenes"]["scenes"]


def scene_by_id(cfg, sid):
    for rec in scenes(cfg):
        if rec["id"] == sid:
            return rec
    raise KeyError("场景清单中没有 %s" % sid)


def id_list(cfg):
    return [r["id"] for r in scenes(cfg)]


def cal_id_list(cfg):
    return [r["id"] for r in calibration_spectra(cfg)]
