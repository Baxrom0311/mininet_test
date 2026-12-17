#!/usr/bin/env python3
"""Reference overlap inventory (sim/CONTRACT.md).

CHANGED 2026-12-18: this was a clean-room gate, and the clean-room rule has been lifted -- the
reference's source may now be read, copied and adapted. So a non-zero count is no longer a
failure. The tool keeps its whole job except the verdict: it tells you WHAT of ours overlaps the
reference word for word, and the contract asks that such overlap be *declared* (a provenance
header on a copied file, a comment above an adapted function), not that there be none of it.
Run it to find undeclared overlap, not to prove the count is zero.

Reports every window of text we ship that also occurs, word for word, in the reference model's
sources. It is a tool, not a unit test: the reference tree is passed in as an argument.

    python3 sim/tools/opnet/cleanroom_scan.py ~/opnet_std/std/ospf \
        --allow sim/tools/opnet/cleanroom_allow_ospf.txt \
        sim/docs/spec-ospf.md sim/docs/ospf.md sim/modules/ospf

Comparison is on a normalised word stream (case folded, punctuation collapsed), so turning a
`%s` into a `{}`, re-wrapping a line or changing punctuation does not hide a copy.

Not every overlap is a violation. Statistic names, attribute names, enumeration/constant names,
state and transition names and KP names are *interface*: the contract requires reproducing them
exactly, and runs of them collide by construction. Those windows are listed in the allow file
and are then not reported, so a clean run means "no new overlap". Re-generate the allow file with
`--write-allow` only after reading every line it adds and satisfying yourself that each one is an
identifier run and not a sentence.
"""
import argparse
import os
import re
import sys


def words(text: str) -> list[str]:
    return re.sub(r"[^a-z0-9]+", " ", text.lower()).split()


def collect(paths: list[str], exts: tuple[str, ...] | None) -> list[str]:
    out: list[str] = []
    for p in paths:
        if os.path.isfile(p):
            out.append(p)
            continue
        for root, _dirs, files in os.walk(p):
            for n in sorted(files):
                if exts is None or n.endswith(exts):
                    out.append(os.path.join(root, n))
    return sorted(out)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("reference", help="directory holding the reference sources (read-only)")
    ap.add_argument("targets", nargs="+", help="our files or directories to scan")
    ap.add_argument("--window", type=int, default=7, help="window length in words")
    ap.add_argument("--allow", help="file of accepted (identifier) windows, one per line")
    ap.add_argument("--write-allow", action="store_true",
                    help="rewrite the allow file from this run's findings instead of reporting them")
    args = ap.parse_args()

    ref_windows: set[tuple[str, ...]] = set()
    for fn in collect([args.reference], None):
        try:
            txt = open(fn, encoding="utf-8", errors="ignore").read()
        except OSError:
            continue
        w = words(txt)
        for i in range(max(0, len(w) - args.window + 1)):
            ref_windows.add(tuple(w[i:i + args.window]))

    allowed: set[str] = set()
    if args.allow and os.path.exists(args.allow) and not args.write_allow:
        with open(args.allow, encoding="utf-8") as fh:
            allowed = {ln.strip() for ln in fh if ln.strip() and not ln.startswith("#")}

    found: list[tuple[str, int, str]] = []
    for fn in collect(args.targets, (".md", ".cpp", ".hpp", ".h", ".c", ".py")):
        if args.allow and os.path.abspath(fn) == os.path.abspath(args.allow):
            continue
        for ln, line in enumerate(open(fn, encoding="utf-8", errors="ignore"), 1):
            w = words(line)
            for i in range(max(0, len(w) - args.window + 1)):
                win = " ".join(w[i:i + args.window])
                if tuple(w[i:i + args.window]) in ref_windows and win not in allowed:
                    found.append((fn, ln, win))

    if args.write_allow:
        if not args.allow:
            print("--write-allow needs --allow", file=sys.stderr)
            return 2
        with open(args.allow, "w", encoding="utf-8") as fh:
            fh.write("# Windows that collide with the reference model because they are IDENTIFIERS\n"
                     "# (statistic, attribute, constant, enumeration, state, transition and KP names),\n"
                     "# which sim/CONTRACT.md requires us to reproduce exactly. Regenerated with\n"
                     "# sim/tools/opnet/cleanroom_scan.py --write-allow; read every added line first.\n")
            for win in sorted({w for _f, _l, w in found}):
                fh.write(win + "\n")
        print(f"wrote {args.allow}: {len({w for _f, _l, w in found})} window(s)")
        return 0

    for fn, ln, win in found:
        print(f"{fn}:{ln}: {win}")
    print(f"{len(found)} unaccepted overlapping window(s)")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
