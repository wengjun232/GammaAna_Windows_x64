#!/usr/bin/env python3
"""从 config/nuclides.json 生成 C 库的内置核素线表。

生成物 src/sp_nuclides_data.h 只含静态常量数组，C 库不依赖 JSON 解析，
Qt5 程序启动时无需读取配置文件。配置改动后重跑本脚本即可。
"""

import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT.parent / "config" / "nuclides.json"
OUT = ROOT / "src" / "sp_nuclides_data.h"


def cstr(s):
    return '"%s"' % s.replace("\\", "\\\\").replace('"', '\\"')


def cnum(v):
    return "%.10g" % float(v)


def main():
    d = json.loads(SRC.read_text(encoding="utf-8"))
    lib = d["library"]
    names = sorted(lib)
    lines_out = []
    entries = []
    for i, name in enumerate(names):
        rec = lib[name]
        pairs = []
        for e, inten in rec["lines"]:
            pairs.extend([cnum(e), cnum(float(inten) / 100.0)])
        lines_out.append("static const double sp_lines_%d[] = {%s};"
                         % (i, ", ".join(pairs)))
        apps = rec.get("applications", [])
        lines_out.append("static const char *const sp_apps_%d[] = {%s};"
                         % (i, ", ".join(cstr(a) for a in apps)))
        entries.append("    {%s, %d, sp_lines_%d, sp_apps_%d, %d}"
                       % (cstr(name), len(rec["lines"]), i, i, len(apps)))

    shared = d.get("shared_lines_keV", [])
    excl = d.get("identification_exclude", {})
    excl_lines = []
    excl_entries = []
    for i, (name, es) in enumerate(sorted(excl.items())):
        excl_lines.append("static const double sp_exclude_%d[] = {%s};"
                          % (i, ", ".join(cnum(e) for e in es)))
        excl_entries.append("    {%s, %d, sp_exclude_%d}"
                            % (cstr(name), len(es), i))
    defaults = d.get("default_applications", [])

    text = []
    text.append("/* 由 tools/gen_tables.py 生成，不要手工修改。 */")
    text.append('#include "sp_internal.h"')
    text.append("")
    text.extend(lines_out)
    text.append("")
    text.append("const sp_lib_entry_t sp_lib_entries[] = {")
    text.append(",\n".join(entries))
    text.append("};")
    text.append("const int sp_lib_entries_count = %d;" % len(entries))
    text.append("")
    text.append("const double sp_shared_lines_keV[] = {%s};"
                % ", ".join(cnum(e) for e in shared))
    text.append("const int sp_shared_lines_count = %d;" % len(shared))
    text.append("")
    text.extend(excl_lines)
    text.append("const sp_exclude_entry_t sp_exclude_entries[] = {")
    text.append(",\n".join(excl_entries))
    text.append("};")
    text.append("const int sp_exclude_entries_count = %d;" % len(excl_entries))
    text.append("")
    text.append("const char *const sp_default_applications[] = {%s};"
                % ", ".join(cstr(a) for a in defaults))
    text.append("const int sp_default_applications_count = %d;" % len(defaults))
    text.append("")

    OUT.write_text("\n".join(text), encoding="utf-8")
    print("已写出 %s，%d 个核素，%d 条线"
          % (OUT, len(names), sum(len(lib[n]["lines"]) for n in names)))


if __name__ == "__main__":
    main()
