"""Add thousands separators to GDP values in zh-cn.tsv.

Only rows whose value ends in '亿美元' are touched (the 29 numeric TXT_ ids
428-456 and the 29 '$xxx BLN' literal keys). English keys are not modified.
"""
from pathlib import Path

TABLE = Path(__file__).resolve().parents[1] / "assets" / "zh-cn" / "zh-cn.tsv"


def group(n):
    s = n.replace(",", "")
    neg = s.startswith("-")
    if neg:
        s = s[1:]
    out = []
    while len(s) > 3:
        out.insert(0, s[-3:])
        s = s[:-3]
    out.insert(0, s)
    return ("-" if neg else "") + ",".join(out)


def main():
    lines = TABLE.read_text(encoding="utf-8").splitlines()
    changed = 0
    out = []
    for line in lines:
        if "\t" not in line:
            out.append(line)
            continue
        key, val = line.split("\t", 1)
        if not val.endswith("亿美元"):
            out.append(line)
            continue
        num = val[:-3]  # strip 亿美元
        new_num = group(num)
        if new_num != num:
            changed += 1
            print(f"{key}\t{val} -> {new_num}亿美元")
        out.append(f"{key}\t{new_num}亿美元")
    TABLE.write_text("\n".join(out) + "\n", encoding="utf-8")
    print(f"changed {changed} rows")


if __name__ == "__main__":
    main()
