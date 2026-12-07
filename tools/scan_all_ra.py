from pathlib import Path
import re

PROJ = Path(__file__).resolve().parents[1]
GAME = Path(r"D:\SteamLibrary\steamapps\common\Command & Conquer")

# Strong faction/unit/campaign markers that do not belong to Tiberian Dawn.
STRONG = re.compile(
    r"red[ _-]?alert|"
    r"\b(allied|allies|soviet|soviets)\b|"
    r"\bchrono\w*|"
    r"\btesla\b|shock[ _-]?trooper|"
    r"\bapocalypse\b|\bprism\b|\btanya\b|\byuri\b|\bkirov\b|"
    r"iron[ _-]?curtain|psi-?corps|spellbinder|sea[ _-]?scorpion|giant[ _-]?squid|"
    r"sub[ _-]?pen|nuke(lear)?[ _-]?reactor|"
    r"yuri.s[ _-]?revenge|"
    r"红色警戒|红警|盟军|苏军|超时空|磁暴|天启|棱镜|谭雅|尤里|基洛夫|铁幕|心灵控制|海蝎|巨乌贼|核反应堆",
    re.I,
)

# Maintenance tools: they intentionally mention RA to detect/remove it.
TOOL_NAMES = re.compile(r"clean_ra|find_ra|scan_all_ra|summarize_ra_scan|apply_td_polish|verify_deploy|mix_extract", re.I)

# Generic TD language: "allied with", "useful allies", "与 X 结盟". Not a faction.
WHITELIST = re.compile(
    r"has allied with|allied with|useful allies|useful ally|与\s*.{1,20}\s*结盟|盟友",
    re.I,
)

TEXT_EXT = {".tsv", ".json", ".txt", ".cpp", ".h", ".rc", ".bat", ".py", ".md", ".ini", ".log", ".eng"}
SKIP_EXT = {".mix", ".vqa", ".vqp", ".wav", ".mp3", ".png", ".jpg", ".jpeg", ".gif", ".zip", ".7z"}
SKIP_DIRS = {".git", "__pycache__", "xcc", "mix_all"}
# Original Steam game docs / TD binaries, not part of this translation project.
IGNORE_FILES = {
    "gplv3_ea_additional_terms.txt", "readme.txt", "readme.wri",
    "covert_readme.txt", "covert_readme.wri", "ipxemu readme.txt",
    "c&c95.exe", "vanillatd.exe", "game.dat", "td_raw.txt",
}
MAX_BIN = 4 * 1024 * 1024


def ascii_runs(data, min_len=4):
    out = []
    cur = bytearray()
    for b in data:
        if 32 <= b < 127:
            cur.append(b)
        else:
            if len(cur) >= min_len:
                out.append(cur.decode("ascii", "ignore"))
            cur.clear()
    if len(cur) >= min_len:
        out.append(cur.decode("ascii", "ignore"))
    return out


def candidates(line):
    if not STRONG.search(line):
        return False
    if WHITELIST.search(line) and not re.search(
        r"allied (tech|naval|units|structures|communications|water|helicopter)|the allies|亚?盟军|苏军",
        line,
        re.I,
    ):
        return False
    return True


def main():
    roots = [PROJ, GAME]
    hits = []
    for root in roots:
        for path in root.rglob("*"):
            if not path.is_file():
                continue
            rel = path.relative_to(root)
            if any(part in SKIP_DIRS for part in rel.parts):
                continue
            if path.name.lower() in IGNORE_FILES or TOOL_NAMES.search(path.name):
                continue
            suffix = path.suffix.lower()
            if suffix in SKIP_EXT:
                continue
            if suffix in TEXT_EXT:
                try:
                    lines = path.read_text(encoding="utf-8", errors="ignore").splitlines()
                except Exception:
                    continue
                for i, line in enumerate(lines, 1):
                    if candidates(line):
                        hits.append((str(path), i, line[:240]))
            elif path.stat().st_size <= MAX_BIN:
                # Binary: look at printable strings only.
                for s in ascii_runs(path.read_bytes()):
                    if candidates(s):
                        hits.append((str(path), 0, s[:240]))

    print(f"=== 强 RA 特征命中 {len(hits)} 处 ===")
    for path, line, text in hits:
        print(f"{path}:{line}: {text}")

    print("\n=== 含 ra 字样的工具/文件名 ===")
    for root in (PROJ, GAME):
        for path in root.rglob("*"):
            if path.is_file() and TOOL_NAMES.search(path.name):
                print(path)


if __name__ == "__main__":
    main()
