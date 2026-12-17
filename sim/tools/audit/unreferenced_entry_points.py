#!/usr/bin/env python3
"""Declared-and-never-called entry points: code reachable only from its own tests.

Ten of the mpls findings recorded on 2026-12-18 (M1, M4, M5, M7, M8, M9, M11, M14, M26, M30 in
sim/docs/reference-findings.md) were the same shape -- a function that exists, is well-formed, and
is called by nothing but a test. That shape is findable without reading the reference at all.

WHAT THIS IS NOT: a defect list. A simulator library legitimately exposes builders and accessors
that only tests and future callers use, and the sweep cannot tell those from a forgotten call site.
Of the 279 candidates it reported on 2026-12-18, the real signal was a cluster of log writers
(mpls `invalid_binding_object_log_write`, the three `bypass_tunnel_*`,
`single_hop_lsp_interference_log_write`) and `allocate_static_label`; the rest were public API and
test accessors. Treat the output as a triage list that narrows where to read, and confirm each
candidate against the reference's own call graph before recording anything.

Run from the repository root:  python3 -I sim/tools/audit/unreferenced_entry_points.py
"""
import re, pathlib, collections

root = pathlib.Path('sim/modules')
DECL = re.compile(r'^\s*(?:[\w:<>,\s\*&]+?\s+)?(\w+)\s*\([^;{]*\)\s*(?:const\s*)?(?:noexcept\s*)?;')
SKIP = {'if','for','while','switch','return','sizeof','static_cast','operator','explicit','assert',
        'reinterpret_cast','const_cast','dynamic_cast','decltype','constexpr','noexcept'}

prod_files, test_files = [], []
for f in list(root.rglob('*.cpp')) + list(root.rglob('*.hpp')) + list(pathlib.Path('sim/ui').rglob('*.?pp')):
    (test_files if '/tests/' in str(f) else prod_files).append(f)
prod = "\n".join(f.read_text(errors='ignore') for f in prod_files)
test = "\n".join(f.read_text(errors='ignore') for f in test_files)

# one pass over each haystack, counting every call-shaped token
CALL = re.compile(r'\b(\w+)\s*\(')
prod_n = collections.Counter(CALL.findall(prod))
test_n = collections.Counter(CALL.findall(test))

rows = []
for mod in sorted(p for p in root.iterdir() if p.is_dir()):
    inc = mod / 'include'
    if not inc.exists() or not (mod / 'src').exists():
        continue
    for h in inc.rglob('*.hpp'):
        for ln, line in enumerate(h.read_text(errors='ignore').splitlines(), 1):
            m = DECL.match(line)
            if not m: continue
            n = m.group(1)
            if n in SKIP or len(n) <= 3 or n.startswith('_'): continue
            # declaration + definition = 2 mentions with no third call site in production
            if prod_n[n] <= 2 and test_n[n] >= 1:
                rows.append((mod.name, n, str(h.relative_to('sim')), ln, prod_n[n], test_n[n]))

by_mod = collections.Counter(r[0] for r in rows)
print(f"{len(rows)} declared entry points with no production call site, across {len(by_mod)} modules\n")
for m, c in by_mod.most_common():
    print(f"  {m:14s} {c}")
print()
for m, n, h, ln, p, t in rows:
    print(f"{m:12s} {n:42s} {h}:{ln}  (prod {p}, test {t})")
