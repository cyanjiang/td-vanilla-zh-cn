#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""清理语言包中 TD 中不存在的字符串（严格模式）。
- ui.tsv: 删除 audit 判定 MISS 的行（保留注释/空行）
- local.json: 删除 audit 判定 MISS 的 trans key，保持 JSON 结构
- td.tsv / vc.tsv: TD 专用表，不动
自动备份到 backup/pre-tdclean/。
用 --local-only 只处理 local.json（ui.tsv 已清理过时避免二次误删）。"""
import os
import sys
import json
import shutil

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
A = os.path.join(ROOT, 'assets', 'zh-cn')
BAK = os.path.join(ROOT, 'backup', 'pre-tdclean')
AUDIT_UI = os.path.join(ROOT, 'extracted_text', 'ui_baseline_audit.json')
AUDIT_LJ = os.path.join(ROOT, 'extracted_text', 'localjson_baseline_audit.json')
LOCAL_ONLY = '--local-only' in sys.argv

os.makedirs(BAK, exist_ok=True)


def backup(name):
    src = os.path.join(A, name)
    dst = os.path.join(BAK, name)
    if not os.path.exists(dst):
        shutil.copy2(src, dst)
        print('backup ->', dst)
    else:
        print('backup exists ->', dst)


# ---------- ui.tsv ----------
if not LOCAL_ONLY:
    backup('ui.tsv')
    ui_rows = json.load(open(AUDIT_UI, encoding='utf-8'))
    keep_lines = {r['line'] for r in ui_rows if r['hit']}
    src = os.path.join(A, 'ui.tsv')
    out_lines = []
    for ln, line in enumerate(open(src, encoding='utf-8'), 1):
        if line.startswith('#') or not line.strip() or '\t' not in line:
            out_lines.append(line.rstrip('\n'))
            continue
        if ln in keep_lines:
            out_lines.append(line.rstrip('\n'))
    removed_ui = sum(1 for r in ui_rows if not r['hit'])
    open(src, 'w', encoding='utf-8').write('\n'.join(out_lines) + '\n')
    print('ui.tsv: kept', len(keep_lines), 'removed', removed_ui)

# ---------- local.json ----------
backup('local.json')
lj_rows = json.load(open(AUDIT_LJ, encoding='utf-8'))
drop_paths = {r['path'] for r in lj_rows if not r['hit']}
d = json.load(open(os.path.join(A, 'local.json'), encoding='utf-8'))
removed_lj = 0


def prune(o, path):
    global removed_lj
    if isinstance(o, dict):
        for k in list(o.keys()):
            np = path + '/' + str(k)
            if np in drop_paths:
                del o[k]
                removed_lj += 1
            else:
                prune(o[k], np)
    elif isinstance(o, list):
        for i, v in enumerate(o):
            prune(v, path + '[' + str(i) + ']')


prune(d, '')
json.dump(d, open(os.path.join(A, 'local.json'), 'w', encoding='utf-8'),
          ensure_ascii=False, indent=2)
print('local.json: removed', removed_lj, 'keys')
