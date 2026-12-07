from pathlib import Path
from collections import Counter
import re

OUT = Path(r"D:\Users\ChenJiang\.workbuddy\projects\d-Users-ChenJiang-WorkBuddy-2026-12-06-09-08-24\06b6b513-0ab2-4763-9c31-52eed38b9e29\tool-results\chatcmpl-tool-a047e05194c53067-6177f165.txt")

groups = Counter()
for line in OUT.read_text(encoding="utf-8", errors="ignore").splitlines():
    if not line.startswith("D:\\"):
        continue
    m = re.match(r"^(.*?):\d+:", line)
    if not m:
        continue
    path = m.group(1)
    parts = Path(path).parts
    try:
        i = parts.index("cnc95-i18n")
        rel = parts[i + 1:]
    except ValueError:
        rel = ("<game>",)
    key = "\\".join(rel[:2]) if len(rel) > 1 else (rel[0] if rel else "<game>")
    groups[key] += 1

for key, n in groups.most_common():
    print(f"{n:5d}  {key}")
