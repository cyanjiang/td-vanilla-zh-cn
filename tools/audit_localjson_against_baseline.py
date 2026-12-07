#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""比对 local.json 的英文 key 是否在 TD 基准中。"""
import os
import re
import json

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
A = os.path.join(ROOT, 'assets', 'zh-cn')
BASE = json.load(open(os.path.join(ROOT, 'extracted_text', 'td_baseline.json'), encoding='utf-8'))


def norm(s):
    s = s.strip().strip('"')
    s = ''.join(c for c in s if c in '\r\n\t' or ord(c) >= 32)
    s = s.replace('\u2019', "'").replace('\u2018', "'")
    s = re.sub(r'\s+', ' ', s).lower().strip()
    return s


bn = set()
for s in BASE:
    n = norm(s)
    if n:
        bn.add(n)
btext = '\n'.join(bn)

d = json.load(open(os.path.join(A, 'local.json'), encoding='utf-8'))
out = []


def walk(o, path, group):
    if isinstance(o, dict):
        for k, v in o.items():
            np = path + '/' + str(k)
            if isinstance(v, (dict, list)):
                walk(v, np, group)
            elif isinstance(v, str):
                nk = norm(k)
                hit = nk in bn or (len(nk) >= 12 and nk in btext)
                out.append({'path': np, 'group': group, 'key': k, 'zh': v, 'hit': hit})


# use real JSON paths so prune() can match exactly
walk(d.get('default', {}), '/default', 'default')
for gi, g in enumerate(d.get('groups', [])):
    name = g.get('name', '?')
    walk(g.get('trans', {}), '/groups[' + str(gi) + ']/trans', name)
# top prop
if isinstance(d.get('prop'), dict):
    walk(d['prop'], '/prop', 'prop')

hit = [r for r in out if r['hit']]
miss = [r for r in out if not r['hit']]
json.dump(out, open(os.path.join(ROOT, 'extracted_text', 'localjson_baseline_audit.json'), 'w', encoding='utf-8'),
          ensure_ascii=False, indent=1)
print('local.json total:', len(out))
print('HIT:', len(hit), ' MISS:', len(miss))
from collections import Counter
print('MISS by group:', dict(Counter(r['group'] for r in miss)))
print('\n--- MISS 样例 ---')
for r in miss[:60]:
    print(r['group'], repr(r['key'][:55]), '=>', repr(r['zh'][:35]))
