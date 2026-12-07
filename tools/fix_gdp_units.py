"""Convert GDP values from '<n> 十亿美元' to '<n*10>亿美元'.

1 billion = 10 亿, so $162.7 BLN = 1627亿美元. Chinese convention uses 亿 as
the large-number unit and omits the space between number and unit.

Both row kinds are updated: numeric TXT_ ids (428-456) and English-literal
keys ($xxx BLN), which the runtime looks up by original English text.
"""
from decimal import Decimal
from pathlib import Path

TABLE = Path(__file__).resolve().parents[1] / "assets" / "zh-cn" / "zh-cn.tsv"


def convert(raw):
    n = Decimal(raw.replace(",", "")) * 10
    if n == n.to_integral_value():
        return str(int(n))
    return format(n.normalize(), "f")


def main():
    lines = TABLE.read_text(encoding="utf-8").splitlines()
    changed = 0
    out = []
    for line in lines:
        if "\t" not in line or "十亿美元" not in line:
            out.append(line)
            continue
        key, val = line.split("\t", 1)
        raw = val.replace(" 十亿美元", "")
        new = convert(raw) + "亿美元"
        out.append(f"{key}\t{new}")
        changed += 1
        print(f"{key}\t{val} -> {new}")
    TABLE.write_text("\n".join(out) + "\n", encoding="utf-8")
    print(f"changed {changed} rows")


if __name__ == "__main__":
    main()
