#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""清理 Red Alert / Tiberian Sun / Firestorm 内容，只保留 Tiberian Dawn。

策略：
  - TD 白名单：conquer.eng + mission.ini + conquer.h TXT_* + vc.tsv 前81行。
  - ui.tsv / local.json：删除命中 RA/TS 强特征词且不在白名单的条目。
  - vc.tsv：删除第 82 行起（RA 简报/任务名/Full RA sweep/Runtime sweep）。
  - ra.tsv：整体删除（纯 RA 表）。
默认只预览，--apply 才写回。
"""
import os, re, json, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
A = os.path.join(ROOT, "assets", "zh-cn")
EX = os.path.join(ROOT, "extracted_text")
APPLY = "--apply" in sys.argv


def build_td_whitelist():
    td = set()
    eng = open(os.path.join(EX, "conquer_cclocal.eng"), "rb").read()
    st = eng.find(b"%3d.%02d")
    for p in eng[st:].split(b"\x00"):
        s = p.decode("latin1").strip()
        if s and all(32 <= ord(c) < 127 for c in s):
            td.add(s); td.add(s.lower())
    mi = open(os.path.join(EX, "mission_plaintext.txt"), encoding="utf-8", errors="replace").read()
    secs = {}; cur = None
    for line in mi.splitlines():
        line = line.strip(); m = re.match(r"^\[([^\]]+)\]", line)
        if m: cur = m.group(1); secs[cur] = []; continue
        m = re.match(r"^(\d+)=(.*)", line)
        if m and cur: secs[cur].append(m.group(2).strip())
    for v in secs.values():
        if v: s = " ".join(v); td.add(s); td.add(s.lower())
    h = open("D:/Users/ChenJiang/WorkBuddy/2026-11-15-23-12-32/Vanilla-Conquer/tiberiandawn/conquer.h", encoding="utf-8", errors="replace").read()
    for m in re.finditer(r"#define\s+TXT_\w+\s+\d+\s*//\s*(.*)", h):
        s = m.group(1).strip()
        if s: td.add(s); td.add(s.lower())
    # vc.tsv 的 TD 段（前 81 行）
    vc = open(os.path.join(A, "vc.tsv"), encoding="utf-8").read().splitlines()
    for line in vc[:81]:
        if "\t" in line and not line.startswith("#"):
            k = line.split("\t", 1)[0]; td.add(k); td.add(k.lower())
    return td


# RA/TS 强特征专有名词：TD 战斗中绝不会出现。
# 注意：mammoth mark / gate / allied / greece / visceroid 在 TD 中也会出现，
# 已被 TD 白名单保护，故此处不列为强特征（避免误删）。
RA_TS = re.compile(
    r"\b(tanya|stalin|chronosphere|iron curtain|tesla|einstein|volkov|"
    r"kosygin|kozygin|yuri|apocalypse|prism|kirov|sarin|"
    r"tratos|tacitus|firestorm|tiberian sun|cabal|"
    r"soviet|soviets|allies|mig|yaks?|volga|elba|"
    r"laser fencing|yakov|stavros|bykov|nadya|dugan|chrono|flak track|"
    r"grizzly|psychic|mind control|chronotank|chronosphere)\b", re.I)
# TD 特征词：出现这些词的长文本一律保护（即使也含 RA 词）
TD_HINT = re.compile(
    r"\b(gdi|nod|kane|moebius|delphi|tiberium|temple|obelisk|ion cannon|"
    r"sam|mcv|orca|hassan|philadelphia|holy ground|crystals|brotherhood|"
    r"sudan|corinth|templar)\b", re.I)
# 附加：local.json 的 TS/FS 分组名
TS_GROUPS = {"ts_mission", "ts_tutorial", "fs_mission", "fs_tutorial"}


def main():
    td = build_td_whitelist()
    print(f"TD 白名单: {len(td)} 条")

    # ---------- vc.tsv ----------
    vc_path = os.path.join(A, "vc.tsv")
    lines = open(vc_path, encoding="utf-8").read().splitlines()
    keep = lines[:81]
    removed_vc = len(lines) - 81
    print(f"\n[vc.tsv] 保留前 81 行(TD), 删除 {removed_vc} 行(RA)")

    # ---------- ui.tsv ----------
    ui_path = os.path.join(A, "ui.tsv")
    ui_lines = open(ui_path, encoding="utf-8").read().splitlines()
    ui_keep, ui_del = [], []
    for ln in ui_lines:
        if not ln or ln.startswith("#") or "\t" not in ln:
            ui_keep.append(ln); continue
        k, v = ln.split("\t", 1)
        kl = k.strip().lower()
        if kl in td:
            ui_keep.append(ln); continue
        if TD_HINT.search(k):
            # 含 TD 特征词（GDI/Nod/Kane/...）→ 一定是 TD 简报，保护
            ui_keep.append(ln); continue
        if RA_TS.search(k):
            ui_del.append((k, v, "ra_ts_kw")); continue
        # 长文本简报(含 \r/\n/@@ 且 key>80)：已逐条审核 102 条全为 RA/TS
        if len(k) > 80 and ("\\r" in k or "\\n" in k or "@@" in k or "\\r" in v or "\\n" in v or "@@" in v):
            ui_del.append((k, v, "long_brief")); continue
        ui_keep.append(ln)
    print(f"[ui.tsv] 总 {len(ui_lines)} 行, 删除 {len(ui_del)} 条(RA/TS), 保留 {len(ui_keep)}")
    from collections import Counter
    print("  删除原因:", dict(Counter(r for _, _, r in ui_del)))
    print("  --- 待删样本(前 25) ---")
    for k, v, r in ui_del[:25]:
        print(f"    [{r}] {k[:70]!r}")

    # ---------- local.json ----------
    lj_path = os.path.join(A, "local.json")
    data = json.load(open(lj_path, encoding="utf-8"))
    lj_del = []
    # 删除 TS/FS 分组
    groups = data.get("groups", [])
    data["groups"] = [g for g in groups if g.get("name") not in TS_GROUPS]
    for g in groups:
        if g.get("name") in TS_GROUPS:
            lj_del.append((f"GROUP:{g['name']}", "", "ts_fs_group"))
    # 递归删除 trans 字典里的 RA/TS 条目
    def clean_trans(o, path=""):
        if isinstance(o, dict):
            for k in list(o.keys()):
                v = o[k]
                if isinstance(v, str):
                    kl = k.strip().lower()
                    if kl in td or TD_HINT.search(k):
                        continue  # TD 白名单或 TD 特征词 → 保护
                    if RA_TS.search(k):
                        lj_del.append((k, v, path + "/ra_ts_kw")); del o[k]; continue
                    if len(k) > 80 and ("\\r" in k or "\\n" in k or "@@" in k):
                        lj_del.append((k, v, path + "/long_brief")); del o[k]; continue
                else:
                    clean_trans(v, path + "/" + str(k))
        elif isinstance(o, list):
            for it in o: clean_trans(it, path)
    clean_trans(data)
    print(f"\n[local.json] 删除 {len(lj_del)} 条")
    print("  删除原因:", dict(Counter(r.split('/')[-1] for _, _, r in lj_del)))
    for k, v, r in lj_del[:15]:
        print(f"    [{r}] {k[:70]!r}")

    # ---------- ra.tsv ----------
    ra_path = os.path.join(A, "ra.tsv")
    print(f"\n[ra.tsv] 删除整个文件 ({sum(1 for _ in open(ra_path,encoding='utf-8'))} 行)")

    if not APPLY:
        print("\n*** 预览模式，未写回。加 --apply 应用 ***")
        return

    # ---------- 写回 ----------
    open(vc_path, "w", encoding="utf-8", newline="\n").write("\n".join(keep) + "\n")
    print("已写回 vc.tsv")
    open(ui_path, "w", encoding="utf-8", newline="\n").write("\n".join(ui_keep) + "\n")
    print("已写回 ui.tsv")
    json.dump(data, open(lj_path, "w", encoding="utf-8"), ensure_ascii=False, indent=4)
    print("已写回 local.json")
    os.remove(ra_path)
    print("已删除 ra.tsv")
    # 保存删除清单供审计
    with open(os.path.join(EX, "audit", "ra_removed.txt"), "w", encoding="utf-8") as f:
        f.write("=== vc.tsv 删除(第82行起) ===\n")
        for ln in lines[81:]: f.write(ln + "\n")
        f.write("\n=== ui.tsv 删除 ===\n")
        for k, v, r in ui_del: f.write(f"[{r}] {k}\t{v}\n")
        f.write("\n=== local.json 删除 ===\n")
        for k, v, r in lj_del: f.write(f"[{r}] {k}\t{v}\n")
    print("删除清单已存 extracted_text/audit/ra_removed.txt")


if __name__ == "__main__":
    main()
