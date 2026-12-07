from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
FILES = [
    ROOT / "assets" / "zh-cn" / "ui.tsv",
    ROOT / "assets" / "zh-cn" / "local.json",
    ROOT / "assets" / "zh-cn" / "vc.tsv",
    ROOT / "assets" / "zh-cn" / "td.tsv",
]

PAT = re.compile(
    r"red\s*alert|allied|soviet|chrono|tesla|apocalypse|prism|tanya|yuri|kirov|"
    r"iron curtain|psi-?corps|spellbinder|sea scorpion|giant squid|sub pen|"
    r"nuke reactor|红色警戒|红警|盟军|苏军|超时空|磁暴|天启|棱镜|谭雅|尤里|基洛夫|铁幕|心灵控制|海蝎|巨乌贼|核反应堆",
    re.I,
)


def main():
    total = 0
    for path in FILES:
        hits = []
        for i, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            if PAT.search(line):
                hits.append((i, line))
        if hits:
            print(f"\n=== {path.relative_to(ROOT)}: {len(hits)} ===")
            for i, line in hits:
                print(f"{i}: {line[:400]}")
            total += len(hits)
    print(f"\nTOTAL {total}")


if __name__ == "__main__":
    main()
