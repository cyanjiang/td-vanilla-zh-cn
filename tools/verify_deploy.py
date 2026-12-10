from pathlib import Path
import hashlib
import re

GAME = Path(r"D:\Games\RTS\WestWood\C&C95")
PROJ = Path(__file__).resolve().parents[1]

STRONG_RA = re.compile(
    r"red\s*alert|soviet|chrono|tesla|apocalypse|prism|tanya|yuri|kirov|"
    r"iron curtain|psi-?corps|spellbinder|sub pen|shock trooper|"
    r"红色警戒|红警|盟军|苏军|超时空|磁暴|天启|棱镜|谭雅|尤里|基洛夫|铁幕|心灵控制",
    re.I,
)


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest().upper()


def main():
    ok = True

    print("=== SHA256SUMS ===")
    sums = GAME / "SHA256SUMS.txt"
    for line in sums.read_text(encoding="ascii").splitlines():
        if not line.strip():
            continue
        expected, rel = line.split(None, 1)
        rel = rel.strip()
        path = GAME / rel.replace("\\", "/")
        actual = sha256(path)
        status = "OK" if actual == expected.upper() else "FAIL"
        if status == "FAIL":
            ok = False
        print(f"{status} {rel} {actual}")

    print("\n=== 内嵌 DLL ===")
    dll = (PROJ / "launcher" / "vc_i18n_inject.dll").read_bytes()
    exe = (GAME / "td_launcher.exe").read_bytes()
    pos = exe.find(dll)
    if pos >= 0:
        print(f"OK 启动器内嵌 DLL 偏移 0x{pos:X} ({len(dll)} bytes)")
    else:
        ok = False
        print("FAIL 启动器未找到与当前 DLL 完全一致的字节序列")

    print("\n=== 合并表 zh-cn.tsv ===")
    zh = GAME / "i18n" / "zh-cn" / "zh-cn.tsv"
    text = zh.read_text(encoding="utf-8")
    expected_lines = [
        "328\t号码:",
        "601\t瞄准闪光对所有人可见",
        "603\t允许收起建造厂",
        "604\t采用更智能的自卫逻辑",
        "610\t允许在迫近威胁时撤离",
        "BROTHERHOOD OF NOD\tNOD 兄弟会",
        "NOD BUGGY\tNOD 越野车",
        "NOD PROGRESSION\tNOD 战线推进",
        "NOD:\tNOD：",
        "NOD\tNOD",
        "428\t1,627亿美元",
        "430\t11,310亿美元",
        "$162.7 BLN\t1,627亿美元",
    ]
    for line in expected_lines:
        hit = line in text
        print(("OK  " if hit else "FAIL") + " zh-cn.tsv " + line)
        ok &= hit

    ra_hits = [line for line in text.splitlines() if STRONG_RA.search(line)]
    if ra_hits:
        ok = False
        print(f"FAIL zh-cn.tsv 残留 RA 条目 {len(ra_hits)}")
        for line in ra_hits[:10]:
            print("  ", line[:160])
    else:
        print("OK  zh-cn.tsv 无 RA 残留")

    legacy = [
        GAME / "i18n" / "zh-cn" / n
        for n in ("td.tsv", "ui.tsv", "vc.tsv", "local.json")
    ]
    left = [p.name for p in legacy if p.exists()]
    if left:
        ok = False
        print("FAIL 旧表未清理: " + ", ".join(left))
    else:
        print("OK  旧表 td/ui/vc/local 已清理")

    print("\n=== FMV 字幕（单文件 SRT，独立于字串表）===")
    fmv = GAME / "i18n" / "zh-cn" / "subtitles" / "fmv_zh-cn.srt"
    if not fmv.exists():
        ok = False
        print("FAIL fmv_zh-cn.srt 未部署")
    else:
        lines = fmv.read_text(encoding="utf-8").splitlines()
        movies = sum(1 for line in lines if line.startswith("NOTE movie="))
        cues = sum(1 for line in lines if " --> " in line)
        if movies and cues:
            print(f"OK  fmv_zh-cn.srt 已部署 {movies} 部影片 / {cues} 条字幕")
        else:
            ok = False
            print("FAIL fmv_zh-cn.srt 内容为空或格式错误")
    old_tsv = GAME / "i18n" / "zh-cn" / "fmv_zh-cn.tsv"
    if old_tsv.exists():
        ok = False
        print("FAIL 旧 fmv_zh-cn.tsv 未清理: " + str(old_tsv))
    else:
        print("OK  旧 fmv_zh-cn.tsv 已清理")

    print("\nVERIFY_" + ("OK" if ok else "FAIL"))


if __name__ == "__main__":
    main()
