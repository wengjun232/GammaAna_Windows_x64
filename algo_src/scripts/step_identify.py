#!/usr/bin/env python3
"""阶段四：核素识别。

输入  data/peaks/<id>.csv 谱表，data/model/efficiency_fit.json 效率拟合，
      以及 config/nuclides.json 核素库
输出  data/id/<id>.json，含核素名、置信度、探测强度、匹配峰与未解释峰

除谱表外不读取原始能谱、响应矩阵或谱真值。
"""

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from specpipe import config as cfgmod, identify, io  # noqa: E402

ROOT = cfgmod.ROOT


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--scene", required=True, help="场景 id")
    ap.add_argument("--applications", default=None,
                    help="逗号分隔的应用场景标签，覆盖场景配置中的默认值")
    ap.add_argument("--all-applications", action="store_true",
                    help="不按标签筛选，使用全部核素做库规模对照")
    ap.add_argument("--out", required=True, help="输出识别结果 JSON")
    args = ap.parse_args()
    cfg = cfgmod.load_all()
    rec = cfgmod.scene_by_id(cfg, args.scene)
    if args.all_applications:
        apps = []
    elif args.applications:
        apps = [x.strip() for x in args.applications.split(",") if x.strip()]
    else:
        apps = rec.get(
            "applications",
            cfg["scenes"].get("default_applications",
                              cfg["nuclides"].get("default_applications", [])))
    peaks = io.read_peak_table(ROOT / "data/peaks" / (args.scene + ".csv"))
    eff_fit = io.read_json(ROOT / "data/model/efficiency_fit.json")
    result = identify.identify(cfg, peaks, eff_fit, applications=apps)
    result["case"] = args.scene
    result["applications"] = apps
    io.write_json(args.out, result)
    print("识别 %s 完成，谱表 %d 条峰，识别库 %d 列，应用场景标签 %s"
          % (args.scene, result["n_peaks"], result["library_size"],
             ", ".join(apps) if apps else "未筛选，全库"))
    print("  核素 %s"
          % [(x["name"], x["z"], x["strength_counts"]) for x in result["nuclides"]])
    print("  未解释峰 keV %s，最大标准化残差 %.2f，不可分辨组 %d"
          % (result["unexplained_peaks_keV"],
             result["max_standardized_residual"],
             len(result["indistinguishable_groups"])))


if __name__ == "__main__":
    main()
