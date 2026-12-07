"""Merge the four zh-cn string tables into one zh-cn.tsv.

Load-order semantics are preserved by insertion order: later entries override
earlier ones for the same key, matching the old runtime order
local.json -> ui.tsv -> vc.tsv. Numeric TXT_ ids are written in a separate
section; both kinds live in one file and the loader routes them to by_id /
by_text by key shape.
"""
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "assets" / "zh-cn"
OUT = SRC / "zh-cn.tsv"


def read_tsv(path):
    rows = []
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("#") or "\t" not in line:
            continue
        k, v = line.split("\t", 1)
        if k and v:
            rows.append((k, v))
    return rows


def read_json_trans(path):
    data = json.loads(path.read_text(encoding="utf-8"))
    out = []

    def walk(obj):
        if isinstance(obj, dict):
            for k, v in obj.items():
                if k == "trans" and isinstance(v, dict):
                    out.extend(v.items())
                else:
                    walk(v)
        elif isinstance(obj, list):
            for v in obj:
                walk(v)

    walk(data)
    return out


def main():
    local = read_json_trans(SRC / "local.json")
    ui = read_tsv(SRC / "ui.tsv")
    vc = read_tsv(SRC / "vc.tsv")
    td = read_tsv(SRC / "td.tsv")

    # Ordered dict: later assignment overwrites value but keeps first position.
    # Runtime only cares about final value, so order in file is cosmetic.
    merged = {}
    for k, v in local + ui + vc:
        merged[k] = v

    text_keys = [k for k in merged if not k.isdigit()]
    id_rows = [(k, v) for k, v in td if k.isdigit()]

    header = [
        "# 命令与征服： Tiberian Dawn 简体中文字符串表（合并版）",
        "# 格式: <英文原文或数字 TXT_ id>\\t中文",
        "# 数字 id 由 TXT_ 字符串表按 id 查找；英文原文由运行时文本查找使用。",
        "# 合并来源: local.json + ui.tsv + vc.tsv + td.tsv（按原加载顺序覆盖）",
        "# 手工覆盖条目位于文件末尾，修改后无需重新生成。",
        "",
        "# ---- 数字 TXT_ id ----",
    ]
    lines = header + [f"{k}\t{v}" for k, v in id_rows]
    lines += ["", "# ---- 英文原文（运行时文本查找） ----"]
    lines += [f"{k}\t{v}" for k, v in merged.items() if k in text_keys]

    OUT.write_text("\n".join(lines) + "\n", encoding="utf-8")

    print(f"merged -> {OUT}")
    print(f"  numeric ids: {len(id_rows)}")
    print(f"  text keys  : {len(text_keys)} (local {len(local)} + ui {len(ui)} + vc {len(vc)} deduped)")
    print(f"  total rows : {len(id_rows) + len(text_keys)}")


if __name__ == "__main__":
    main()
