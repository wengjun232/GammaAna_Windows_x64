#!/usr/bin/env python3
"""把开发态源码合并成单头文件与单源文件形式。

生成的三个文件放在 c_port/single 下：specpipe.h 与 include/specpipe.h 内容
一致，specpipe.c 是全部实现的单个翻译单元，specpipe.pri 供 qmake 工程引用。
修改实现应改 src 下对应文件，再运行本脚本重建，不要直接改生成结果。
"""

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src"
INC = ROOT / "include"
OUT = ROOT / "single"

HEADER = INC / "specpipe.h"
INTERNAL = SRC / "sp_internal.h"
TABLES = SRC / "sp_nuclides_data.h"
SOURCE_NAMES = [
    "sp_core.c",
    "sp_module.c",
    "sp_calibration.c",
    "sp_deconvolve.c",
    "sp_identify.c",
]

PRI_TEXT = """# Qt5 工程用 qmake 时，在 .pro 文件里加入 include(路径/specpipe.pri)。
# 该形式把实现作为单个 C 源文件加入工程，不链接预编译库。
# 库源码按 C11 编写，此处不改工程的 C 标准设置，避免影响其他源文件。

INCLUDEPATH += $$PWD
HEADERS += $$PWD/specpipe.h
SOURCES += $$PWD/specpipe.c

win32-msvc* {
    # MSVC 不需要单独的数学库参数
} else {
    LIBS += -lm
}
"""


def read(path):
    return path.read_text(encoding="utf-8")


def strip_includes(text, extra_skip=()):
    """去掉包含指令与头文件保护，保留其余正文。"""
    out = []
    for line in text.splitlines():
        s = line.strip()
        if s.startswith("#include"):
            continue
        if s in extra_skip:
            continue
        out.append(line)
    return "\n".join(out).strip("\n") + "\n"


def version_string(text):
    m = re.search(r'^#define\s+SP_VERSION_STRING\s+"([^"]+)"', text, re.M)
    if not m:
        raise SystemExit("公开头文件里找不到 SP_VERSION_STRING")
    return m.group(1)


def check_duplicates(bodies):
    """合并后同名宏与同名静态函数会互相冲突，生成前先拦住。"""
    macros = {}
    statics = {}
    for name, text in bodies:
        for m in re.finditer(r"^\s*#define\s+([A-Za-z_]\w*)", text, re.M):
            key = m.group(1)
            if key in macros and macros[key] != name:
                raise SystemExit("宏 %s 在 %s 与 %s 重复定义" % (key, macros[key], name))
            macros[key] = name
        for m in re.finditer(r"^\s*static\s+[^;{]*?\b([A-Za-z_]\w*)\s*\(",
                             text, re.M):
            key = m.group(1)
            if key in statics and statics[key] != name:
                raise SystemExit("静态函数 %s 在 %s 与 %s 重名" % (key, statics[key], name))
            statics[key] = name
    return len(macros), len(statics)


def build():
    header = read(HEADER)
    ver = version_string(header)
    internal = strip_includes(
        read(INTERNAL),
        {"#ifndef SP_INTERNAL_H", "#define SP_INTERNAL_H",
         "#endif /* SP_INTERNAL_H */"})
    tables = strip_includes(read(TABLES))
    bodies = [(name, strip_includes(read(SRC / name))) for name in SOURCE_NAMES]
    n_macro, n_static = check_duplicates(bodies)

    intro = (
        "/* specpipe.c，由 tools/amalgamate.py 合并生成，版本 %s。\n"
        "   本文件与同目录的 specpipe.h 构成完整实现，加入工程直接编译即可，\n"
        "   不依赖 CMake，也不链接 libspecpipe。它与静态库、共享库形式只能选\n"
        "   一种使用，同时编入同一程序会造成重复定义。\n"
        "   修改实现请改 src 下对应文件，再运行 tools/amalgamate.py 重建。\n"
        "   代码使用 C11，只依赖标准库与数学库。\n"
        "*/\n\n" % ver)

    parts = [
        intro,
        '#include "specpipe.h"\n',
        "#include <math.h>\n#include <stdlib.h>\n#include <string.h>\n#include <stdio.h>\n\n",
        "/* ---------------- 内部共享声明，取自 src/sp_internal.h ---------------- */\n\n",
        internal, "\n",
        "/* ---------------- 内置核素线表，取自 src/sp_nuclides_data.h ----------- */\n\n",
        tables, "\n",
    ]
    for name, body in bodies:
        parts.append("/* ---------------- src/%s ---------------- */\n\n" % name)
        parts.append(body)
        parts.append("\n")
    source = "".join(parts)

    return {"specpipe.h": header, "specpipe.c": source, "specpipe.pri": PRI_TEXT}, \
           (n_macro, n_static, len(source.splitlines()))


def write_lf(path, text):
    with path.open("w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def main():
    ap = argparse.ArgumentParser(description="生成单头文件与单源文件形式")
    ap.add_argument("--check", action="store_true",
                    help="只校验 single 目录与当前源码是否一致，不写文件")
    args = ap.parse_args()

    files, stats = build()
    if args.check:
        bad = []
        for name, text in files.items():
            p = OUT / name
            if not p.exists() or read(p) != text:
                bad.append(name)
        if bad:
            print("以下生成结果已过期，请重新运行 tools/amalgamate.py：", ", ".join(bad))
            return 1
        print("single 目录与开发态源码一致")
        return 0

    OUT.mkdir(parents=True, exist_ok=True)
    for name, text in files.items():
        write_lf(OUT / name, text)
    print("已生成 %s 下 3 个文件" % OUT)
    print("宏 %d 个，静态函数 %d 个，specpipe.c 共 %d 行" % stats)
    for name in files:
        print("  %-14s %8d 字节" % (name, (OUT / name).stat().st_size))
    return 0


if __name__ == "__main__":
    sys.exit(main())
