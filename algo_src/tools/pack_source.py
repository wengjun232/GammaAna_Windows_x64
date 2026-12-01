# -*- coding: utf-8 -*-
"""把上位机完整源码打成一份可独立构建的压缩包。

压缩包内保持工程原有相对布局，解压后执行 make portable 即可产出整套
Windows 绿色版。编译产物、缓存、交付目录与仓库元数据不写入包内。
"""

import argparse
import zipfile
from pathlib import Path

ROOT_NAME = "GammaSense_源码"
EXCLUDE_DIRS = {
    "build", "build_app", "dist", "out", ".git",
    "__pycache__", ".idea", ".vscode",
}
EXCLUDE_SUFFIX = {
    ".o", ".a", ".so", ".dll", ".exe", ".pyc", ".obj",
    ".log", ".bin", ".zip", ".tar", ".gz", ".user", ".bak",
}
EXCLUDE_NAMES = {"GammaSense.pro.user"}


def collect(root):
    items = []
    for path in sorted(root.rglob("*")):
        if not path.is_file():
            continue
        rel = path.relative_to(root)
        if any(part in EXCLUDE_DIRS for part in rel.parts):
            continue
        if path.suffix.lower() in EXCLUDE_SUFFIX or path.name in EXCLUDE_NAMES:
            continue
        items.append((ROOT_NAME + "/" + rel.as_posix(), path))
    return items


def required(names):
    must = [
        "Makefile", "GammaSense.pro", "GammaSense.qrc", "GammaSense.rc",
        "main.cpp", "mainwindow.cpp", "specpipe.c", "specpipe.h",
        "build_windows_portable.sh", "build.bat",
        "models/activity.txt", "models/sp_efficiency.txt",
        "resources/GammaSense.png", "resources/GammaSense.ico",
        "resources/tabler-refresh.png", "resources/tabler-activity.png",
        "resources/lucide-axis-3d.png", "resources/lucide-save.png",
        "algo_src/Makefile", "algo_src/c_port/include/specpipe.h",
    ]
    missing = [m for m in must if m not in names]
    if "使用说明.txt" not in names and "README" not in names:
        missing.append("使用说明.txt 或 README")
    if missing:
        raise SystemExit("源码包缺少必需文件: " + ", ".join(missing))


def main():
    ap = argparse.ArgumentParser(description="打包 GammaSense 完整源码")
    ap.add_argument("--root", default=str(Path(__file__).resolve().parents[2]),
                    help="上位机工程源码根目录")
    ap.add_argument("--out", required=True, help="输出的 zip 路径")
    args = ap.parse_args()

    root = Path(args.root).resolve()
    out = Path(args.out).resolve()
    out.parent.mkdir(parents=True, exist_ok=True)

    items = collect(root)
    required({name[len(ROOT_NAME) + 1:] for name, _ in items})
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for name, path in items:
            zf.write(path, name)
    with zipfile.ZipFile(out) as zf:
        assert zf.testzip() is None

    print("已生成 %s" % out)
    print("共 %d 个文件，压缩后 %.1f KiB" % (len(items), out.stat().st_size / 1024.0))


if __name__ == "__main__":
    main()
