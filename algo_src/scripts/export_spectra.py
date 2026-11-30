#!/usr/bin/env python3
"""把 data 下已生成的能谱按四种格式另存。

SPE 段落结构与实测的 GammaSense 文件一致，参考
E:/CZT_test/2026-09-01/Second_2jifangda.Spe。
脚本只读已有 CSV，不运行模拟，也不改写原始能谱。

产物放在 data/export 下，按格式分目录：Spe、csv、txt、json，
另生成 manifest.json 记录每个谱的道数、能量轴、总计数与四种文件路径。

    python3 scripts/export_spectra.py
    make export-spectra
"""

from __future__ import annotations

import argparse
import csv
import datetime as dt
import json
import math
from pathlib import Path

FORMATS = ("Spe", "csv", "txt", "json")
CRLF = "\r\n"

GROUPS = (
    ("cal", "cal", "*.csv"),
    ("scenes", "scenes", "*.csv"),
    ("Geant4sim", "Geant4sim", "*_3MeV.csv"),
)


def read_csv_spectrum(path: Path):
    energies = []
    counts = []
    with path.open("r", encoding="utf-8", errors="replace") as handle:
        for row in csv.reader(handle):
            if len(row) < 2:
                continue
            try:
                energy = float(row[-2]) if len(row) > 2 else float(row[0])
                count = float(row[-1])
            except ValueError:
                continue
            if not (math.isfinite(energy) and math.isfinite(count)):
                continue
            energies.append(energy)
            counts.append(count)
    return energies, counts


def energy_axis(energies):
    if len(energies) >= 2:
        width = energies[1] - energies[0]
        if width > 0.0:
            return energies[0] - width / 2.0, width
    return 0.0, 1.0


def count_text(value: float) -> str:
    if abs(value - round(value)) < 1e-9 and abs(value) < 1e11:
        text = str(int(round(value)))
    else:
        text = f"{value:.6f}"
    return text.rjust(8)


def read_truth(path: Path):
    if not path.is_file():
        return {}, {}
    try:
        doc = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}, {}
    components = doc.get("relative_components") or doc.get("components") or {}
    activities = doc.get("components") or {}
    return components, activities


def spe_text(meta) -> bytes:
    counts = meta["counts"]
    n = len(counts)
    lines = ["$SPEC_ID:", meta["description"], "$SPEC_REM:"]
    lines.append("DET# CZT")
    lines.append("DETDESC# " + meta["name"])
    lines.append("AP# CZT spectrum pipeline 1.1.0")
    lines.append("NCHAN# " + str(n))
    lines.append(f"BINKEV# {meta['bin_keV']:.6f}")
    lines.append(f"OFFSETKEV# {meta['offset_keV']:.6f}")
    lines.append("SOURCE# " + meta["source"])
    lines.append("CATEGORY# " + meta["category"])
    if meta["components"]:
        lines.append("COMPONENTS# " + ";".join(
            f"{k}:{v:g}" for k, v in meta["components"].items()))
    lines.append("$DATE_MEA:")
    lines.append(meta["measured_at"].strftime("%m/%d/%Y %H:%M:%S"))
    lines.append("$MEAS_TIM:")
    lines.append("0.00 0.00")
    lines.append("$DATA:")
    lines.append(f"0 {n - 1}")
    lines.extend(count_text(v) for v in counts)
    lines.append("$ROI:")
    lines.append("0")
    lines.append("$PRESETS:")
    lines.extend(("None", "0", "0"))
    lines.append("$ENER_FIT:")
    lines.append("0 1")
    lines.append("$MCA_CAL:")
    lines.append("3")
    lines.append(f"{meta['offset_keV']:.6f} {meta['bin_keV']:.6f} 0.000000")
    lines.append("$SHAPE_CAL:")
    lines.extend(("3", "0 0 0"))
    return (CRLF.join(lines) + CRLF).encode("utf-8")


def csv_text(meta) -> bytes:
    lines = ["E_keV,counts"]
    for index, value in enumerate(meta["counts"]):
        energy = meta["offset_keV"] + meta["bin_keV"] * (index + 0.5)
        lines.append(f"{energy:.6f},{value:.6f}")
    return ("\n".join(lines) + "\n").encode("utf-8")


def txt_text(meta) -> bytes:
    return ("\n".join(count_text(v) for v in meta["counts"]) + "\n").encode("utf-8")


def json_text(meta) -> bytes:
    doc = {
        "format": "CZT spectrum",
        "version": 1,
        "name": meta["name"],
        "category": meta["category"],
        "source": meta["source"],
        "description": meta["description"],
        "measured_at": meta["measured_at"].isoformat(timespec="seconds"),
        "live_seconds": 0.0,
        "real_seconds": 0.0,
        "n_channels": len(meta["counts"]),
        "offset_keV": meta["offset_keV"],
        "bin_keV": meta["bin_keV"],
        "total_counts": sum(meta["counts"]),
        "components": meta["components"],
        "activities": meta["activities"],
        "rois": [],
        "counts": meta["counts"],
    }
    return (json.dumps(doc, ensure_ascii=False, indent=2) + "\n").encode("utf-8")


WRITERS = {
    "Spe": spe_text,
    "csv": csv_text,
    "txt": txt_text,
    "json": json_text,
}


def export_one(path: Path, category: str, root: Path, out: Path, formats):
    energies, counts = read_csv_spectrum(path)
    if len(counts) < 2:
        return None
    offset_keV, bin_keV = energy_axis(energies)
    truth_path = path.with_suffix(".truth.json")
    components, activities = read_truth(truth_path)
    if not components and category == "Geant4sim":
        meta_path = path.parent / (path.name.split("_")[0] + ".meta.json")
        if meta_path.is_file():
            try:
                doc = json.loads(meta_path.read_text(encoding="utf-8"))
                components = doc.get("components", {})
            except (OSError, ValueError):
                components = {}

    stamp = dt.datetime.fromtimestamp(path.stat().st_mtime)
    name = path.stem
    meta = {
        "name": name,
        "category": category,
        "source": path.relative_to(root).as_posix(),
        "description": (
            f"Simulated {category} spectrum {name}, {len(counts)} channels, "
            f"{bin_keV:g} keV/channel"
        ),
        "measured_at": stamp,
        "offset_keV": offset_keV,
        "bin_keV": bin_keV,
        "components": components,
        "activities": activities,
        "counts": counts,
    }

    written = {}
    for fmt in formats:
        target = out / fmt / category / f"{name}.{fmt}"
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(WRITERS[fmt](meta))
        written[fmt] = target.relative_to(root).as_posix()

    return {
        "name": name,
        "category": category,
        "source": meta["source"],
        "description": meta["description"],
        "n_channels": len(counts),
        "offset_keV": offset_keV,
        "bin_keV": bin_keV,
        "total_counts": sum(counts),
        "components": components,
        "files": written,
    }


def main():
    parser = argparse.ArgumentParser(description="导出已生成的能谱为多种格式")
    parser.add_argument("--root", default=str(Path(__file__).resolve().parents[1]),
                        help="项目根目录，默认取脚本上级目录")
    parser.add_argument("--out", default="",
                        help="输出目录，默认为 <root>/data/export")
    parser.add_argument("--formats", default=",".join(FORMATS),
                        help="逗号分隔的格式列表，默认 Spe,csv,txt,json")
    parser.add_argument("--no-geant4", action="store_true",
                        help="不导出 Geant4 的 <核素>_3MeV.csv 输入谱")
    args = parser.parse_args()

    root = Path(args.root).resolve()
    out = Path(args.out).resolve() if args.out else root / "data" / "export"
    out.mkdir(parents=True, exist_ok=True)
    formats = tuple(f.strip() for f in args.formats.split(",") if f.strip())
    unknown = [f for f in formats if f not in WRITERS]
    if unknown:
        raise SystemExit("不支持的格式：" + ",".join(unknown))

    entries = []
    for category, subdir, pattern in GROUPS:
        if category == "Geant4sim" and args.no_geant4:
            continue
        source_dir = root / "data" / subdir
        if not source_dir.is_dir():
            continue
        for path in sorted(source_dir.glob(pattern)):
            entry = export_one(path, category, root, out, formats)
            if entry:
                entries.append(entry)

    manifest = {
        "format": "CZT spectrum export manifest",
        "version": 1,
        "generated_at": dt.datetime.now().isoformat(timespec="seconds"),
        "reference_spe": "E:/CZT_test/2026-09-01/Second_2jifangda.Spe",
        "formats": list(formats),
        "n_spectra": len(entries),
        "spectra": entries,
    }
    (out / "manifest.json").write_text(
        json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    by_group = {}
    for entry in entries:
        by_group[entry["category"]] = by_group.get(entry["category"], 0) + 1
    print(f"导出 {len(entries)} 个谱，格式 {','.join(formats)}")
    for key in sorted(by_group):
        print(f"  {key}: {by_group[key]}")
    print(f"输出目录 {out}")


if __name__ == "__main__":
    main()
