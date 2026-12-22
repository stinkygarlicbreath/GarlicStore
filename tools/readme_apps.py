#!/usr/bin/env python3
"""Write the apps with their screenshots into README.md (between the APPS marks), from store.json. Run after build_store.py."""
import html, json, os
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
A, B = "<!-- APPS -->", "<!-- /APPS -->"
out = []
for a in json.load(open(os.path.join(ROOT, "store.json"), encoding="utf-8"))["apps"]:
    n, e = html.escape(a["name"]), html.escape
    out.append(f'### <img src="{a["icon"]}" width="36" height="36" align="center" alt=""> {n}\n')
    out.append(f'{a["summary"]}  \n*{a["category"]} · v{a["version"]} · by {a["author"]}* · [Download]({a["download"]})\n')
    out.append("<p>\n" + "\n".join(f'  <img src="{s}" width="270" alt="{n} screenshot {i}">' for i, s in enumerate(a["screenshots"], 1)) + "\n</p>\n")
p = os.path.join(ROOT, "README.md")
s = open(p, encoding="utf-8").read()
if A not in s:
    s = s.replace("## Install Garlic Store", f"## The apps\n\n{A}\n{B}\n\n## Install Garlic Store", 1)
i, j = s.index(A) + len(A), s.index(B)
open(p, "w", encoding="utf-8").write(s[:i] + "\n" + "\n".join(out) + s[j:])
