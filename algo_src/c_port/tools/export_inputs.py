#!/usr/bin/env python3
"""从 Python 流水线产物导出 C 测试用的纯文本输入。

C 库不解析 JSON 与 npy。本脚本把 6000 道谱转成道址与 count 两列文本，
并导出源强、期望识别结果与效率系数，供 tests/test_pipeline.c 对标。
在 WSL 主项目目录下运行本脚本，源文件路径自动定位。
"""

import csv
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "tests" / "data"

if Path("/home/wengjun/postdoc/czt_spectrum_pipeline").exists():
    SRC = Path("/home/wengjun/postdoc/czt_spectrum_pipeline")
else:
    SRC = ROOT.parent

CAL = SRC / "data" / "cal"
SCENES = SRC / "data" / "scenes"
IDS = SRC / "data" / "id"
MODEL = SRC / "data" / "model"
CFG = SRC / "config" / "calibration.json"


def read_spectrum(path):
    rows = []
    with path.open(newline="", encoding="utf-8") as f:
        rd = csv.DictReader(f)
        for r in rd:
            rows.append((float(r["E_keV"]), float(r["counts"])))
    return rows


def write_spectrum(path, rows, bin_keV=0.5):
    with path.open("w", encoding="utf-8") as f:
        for i, (e, c) in enumerate(rows):
            ch = int(round(e / bin_keV - 0.5))
            f.write("%d %.6f\n" % (ch, c))


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    cfg = json.loads(CFG.read_text(encoding="utf-8"))
    specs = cfg["spectra"]
    acts = []
    for rec in specs:
        sid = rec["id"]
        name = rec["nuclide"]
        rows = read_spectrum(CAL / (sid + ".csv"))
        write_spectrum(OUT / ("cal_%s.txt" % sid), rows)
        truth = json.loads((CAL / (sid + ".truth.json")).read_text(encoding="utf-8"))
        act = float(truth["components"][name])
        acts.append("%s %.6f" % (name, act))
        print("刻度谱 %-10s %-8s %5d 道  源强 %.1f" % (sid, name, len(rows), act))
    (OUT / "activity.txt").write_text("\n".join(acts) + "\n", encoding="utf-8")

    for sid in ("mix_all", "mix_wide", "single_241Am"):
        rows = read_spectrum(SCENES / (sid + ".csv"))
        write_spectrum(OUT / ("scene_%s.txt" % sid), rows)
        result = json.loads((IDS / (sid + ".json")).read_text(encoding="utf-8"))
        names = sorted(x["name"] for x in result["nuclides"])
        (OUT / ("expected_%s.txt" % sid)).write_text(
            "\n".join(names) + "\n", encoding="utf-8")
        print("场景谱 %-10s %5d 道  期望核素 %s"
              % (sid, len(rows), ",".join(names)))

    eff = json.loads((MODEL / "efficiency_fit.json").read_text(encoding="utf-8"))
    coeff = eff["logE_poly"]
    (OUT / "sp_efficiency.txt").write_text(
        "%.10g %.17g %.17g %.17g %.17g\n"
        % (eff["E_ref_keV"], *coeff), encoding="utf-8")
    print("效率系数已导出")
    print("输入目录 %s" % OUT)


if __name__ == "__main__":
    sys.exit(main())
