from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
UI = ROOT / "assets" / "zh-cn" / "ui.tsv"
VC = ROOT / "assets" / "zh-cn" / "vc.tsv"

KEEP_KEYS = {
    "%s has allied with %s",  # generic multiplayer verb, present in TD
}

PAT = re.compile(
    r"red\s*alert|allied|soviet|chrono|tesla|apocalypse|prism|tanya|yuri|kirov|"
    r"iron curtain|psi-?corps|spellbinder|sea scorpion|giant squid|sub pen|"
    r"nuke reactor|红色警戒|红警|盟军|苏军|超时空|磁暴|天启|棱镜|谭雅|尤里|基洛夫|铁幕|心灵控制|海蝎|巨乌贼|核反应堆",
    re.I,
)


def clean_ui():
    lines = UI.read_text(encoding="utf-8").splitlines(keepends=True)
    kept = []
    removed = []
    for line in lines:
        stripped = line.rstrip("\r\n")
        key = stripped.split("\t", 1)[0] if "\t" in stripped else stripped
        if PAT.search(stripped) and key not in KEEP_KEYS:
            removed.append(stripped)
            continue
        kept.append(line)
    UI.write_text("".join(kept), encoding="utf-8", newline="")
    print(f"ui.tsv: 删除 {len(removed)} 行 RA 内容")
    for line in removed:
        print("  -", line[:160])


def clean_vc_header():
    text = VC.read_text(encoding="utf-8")
    old = (
        "# English-literal keys are preferred: Tiberian Dawn and Red Alert use\n"
        "# different string table ids for the same label, so a shared table works\n"
        "# for both games. Dipthong-compressed originals are normalised before lookup.\n"
    )
    new = (
        "# English-literal keys are preferred for hard-coded UI strings.\n"
        "# The numeric TD table is authoritative; this file covers TD literals only.\n"
        "# Dipthong-compressed originals are normalised before lookup.\n"
    )
    if old not in text:
        print("vc.tsv: 头部注释未匹配，跳过")
        return
    VC.write_text(text.replace(old, new, 1), encoding="utf-8", newline="")
    print("vc.tsv: 头部注释改为 TD-only")


if __name__ == "__main__":
    clean_ui()
    clean_vc_header()
