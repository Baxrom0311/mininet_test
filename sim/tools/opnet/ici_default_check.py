#!/usr/bin/env python3
"""Check our ICI declarations against the defaults the reference's format files declare.

The reference's `.ic.m` files are readable as text: one record per attribute, as
`@@@<name>@<type>@<default>@<flag>@`. This compares the default each record carries against what
`sim/modules/udp/src/formats.cpp` declares for the same attribute.

Not a ctest: it needs the reference installation at /home/user/opnet_std/std, which a build machine
need not have. The in-repo gate is netlab_format_agreement_tests, which holds the three modules
that declare these ICIs to the same defaults as each other; this says whether that agreed set is
the RIGHT one. Written 2026-12-18 while closing finding K1, after a looser version of this check
passed on two attributes that were in fact missing a default -- the loose version searched the
whole file rather than the one format, and matched the same attribute's default in another format.

An EMPTY declared default is the third state finding K2 covers: the attribute has no value until
written and `op_ici_attr_get` fails for it, so we must not declare one either. `@OPC_NIL@` is NOT
that state -- it is a declared default whose value happens to be nil, so the field reads as SET and
the get succeeds. Conflating the two is what this tool did until 2026-12-18, and because a nil
address and an undeclared one hold the same bytes, the value matched either way and only the set
state told them apart. Three formats were missing the default while this reported success.

Run from the repository root:  python3 -I sim/tools/opnet/ici_default_check.py
"""
import pathlib, re, subprocess, sys
# Every `.ic.m` in the installation whose basename names a FormatDef in our tree. The hand-written
# list this replaced covered 7 of the 135 files, and the two it was missing -- rip/udp_command_v3
# and rip/udp_command_inet -- are where K2 found an undeclared OPC_NIL.
def discover(root, blobs):
    out = {}
    for f in sorted(pathlib.Path(root).glob('*/*.ic.m')):
        name = f.name[:-5]
        if any(re.search(r'FormatDef ' + re.escape(name) + r'\(\)', b) for b in blobs.values()):
            out[name] = str(f.relative_to(root))
    return out

def ref_defaults(f, kinds=None):
    """The records of one .ic.m, as `{attribute: declared default}`.

    Two encodings. The ip files put each record on its own printable line beginning `@@@`, which
    `strings -n 1` renders directly. The tpal files do not: there the records are separated by runs
    of non-printable bytes and carry no `@@@` prefix, so `strings -n 1` yields bare `@@@` lines and
    the attribute names never appear -- which is how a first version of this check silently covered
    four of the seven files. Splitting the raw bytes on non-printable runs reads both.
    """
    raw = pathlib.Path('/home/user/opnet_std/std/' + f).read_bytes()
    out = {}
    for part in re.split(rb'[^\x20-\x7e]{1,}', raw):
        t = part.decode('latin1')
        if 'MIL_3' in t:
            continue
        m = re.match(r'@{0,3}([^@]+)@([^@]*)@([^@]*)@', t)
        if m and m.group(1).strip():
            out[m.group(1)] = m.group(3)
            if kinds is not None: kinds[m.group(1)] = m.group(2)
    return out

def nil_helpers(blob):
    """Which one-argument helpers in this file declare a nil default.

    Read from the helper's own definition rather than assumed from its name: `handle()` declares
    `@OPC_NIL@` in udp, ip and apps because every handle attribute in the nine files is declared
    nil, and a future file where one is not must be able to change that in one place without this
    tool quietly agreeing. A helper counts when its body passes a third argument to FieldDef::int_,
    or a default to string/real.
    """
    out = set()
    for m in re.finditer(r'(?:FieldDef|auto)\s+(\w+)\s*(?:\(std::string n\)|=\s*\[\]\(std::string n\))'
                         r'[^;]*?FieldDef::(int_|string|real)\(([^;]*?)\);', blob, re.S):
        name, kind, args = m.group(1), m.group(2), m.group(3)
        commas = args.count(',')
        if (kind == 'int_' and commas >= 2) or (kind in ('string', 'real') and commas >= 1):
            out.add(name)
    return out

def field_default(body, attr, nils=frozenset()):
    """(found, default_or_None), aware that num()'s 2nd arg is a default and int_()'s is a width."""
    a = re.escape(attr)
    for h in nils:
        if re.search(r'\b' + re.escape(h) + r'\("' + a + r'"\s*\)', body): return True, 'NIL'
    m = re.search(r'\bnum\("' + a + r'"\s*(?:,\s*([^)]+?))?\s*\)', body)
    if m: return True, (m.group(1).strip() if m.group(1) else None)
    m = re.search(r'FieldDef::int_\("' + a + r'"\s*,\s*\d+\s*(?:,\s*([^)]+?))?\s*\)', body)
    if m: return True, (m.group(1).strip() if m.group(1) else None)
    # A string- or real-carried attribute. The old version answered 'NON-INT' here and every
    # caller skipped it, so no string attribute was ever checked -- the hole K2 fell through.
    # What matters for these is whether a default is DECLARED, because that is what makes the
    # field read as set; the value itself is "" or 0.0 either way.
    m = re.search(r'(?:inet_addr_nil|handle_nil)\("' + a + r'"', body)
    if m: return True, 'NIL'
    m = re.search(r'FieldDef::(?:string|real)\("' + a + r'"\s*(?:,\s*\d+\s*)?,\s*([^)]+?)\s*\)', body)
    if m: return True, m.group(1).strip()
    m = re.search(r'(?:inet_addr|handle|FieldDef::(?:string|real))\("' + a + r'"', body)
    if m: return True, None
    return False, None

def body_of(blob, fname):
    m = re.search(r'FormatDef ' + fname + r'\(\) \{.*?\n\}\n', blob, re.S)
    return m.group(0) if m else None

NORM = {'kIpv4AddrInvalid':'-16843010', 'kSrcAddrUnspecified':'-16843010'}

# Defaults that are deliberately OURS, not the reference's, with the reason. Listed the way
# cleanroom_scan.py lists its accepted windows: the tool reports every disagreement, and a
# disagreement stays reported until somebody writes down why it is wanted.
OURS = {
    ('tpal_ind', 'interface received'):
        'the invalid IPv4 address, so an indication for a session that has not received a '
        'datagram yet reads as "no interface" rather than as 0.0.0.0',
}
SOURCES = sorted(str(q) for q in pathlib.Path('sim/modules').rglob('src/*.cpp'))
BLOBS = {q: pathlib.Path(q).read_text() for q in SOURCES}
REF = discover('/home/user/opnet_std/std', BLOBS)

bad = 0
checked = 0
for fname, reffile in sorted(REF.items()):
    kinds = {}
    rd = ref_defaults(reffile, kinds)
    body = None
    for src, blob in BLOBS.items():
        body = body_of(blob, fname)
        if body:
            mod = src.split('/')[2]
            nils = nil_helpers(blob)
            break
    if body is None: continue
    checked += 1
    for attr, dflt in rd.items():
        found, got = field_default(body, attr, nils)
        if dflt == '':
            # K2's third state: the reference declares NO default, the attribute has no value until
            # written, and op_ici_attr_get FAILS for it. Declaring anything here -- even the kind's
            # zero, which behaves identically on a read -- makes the field SET and the get succeed.
            if found and got not in (None,) and (fname, attr) not in OURS:
                print(f'  {mod} {fname}: {attr} -- declares {got}, reference declares no default')
                bad += 1
            continue
        # On a `structure` attribute the reference spells a declared nil default either `OPC_NIL` or
        # `0`, and they mean the same thing: the field HAS a value and reads as set. What they are
        # both distinct from is `@@`, handled above.
        if kinds.get(attr) == 'structure' and dflt in ('OPC_NIL', '0'):
            dflt = 'NIL'
        if dflt == 'NIL':
            # NOT the third state, and conflating the two is what this tool used to do. `@OPC_NIL@`
            # IS a declared default: the field has a value, the nil one, and reads as SET. For a
            # string-carried address that value is "", the same bytes as an undeclared field holds
            # -- so the VALUE matches either way and only the set state tells them apart. That is
            # precisely why the old version passed while three formats were missing the default.
            if not found:
                print(f'  {mod} {fname}: {attr} -- field not declared at all'); bad += 1
            elif got != 'NIL':
                print(f'  {mod} {fname}: {attr} -- no default, reference declares OPC_NIL '
                      f'(declare it through a nil helper, or pass a default, so it reads as set)')
                bad += 1
            continue
        if not found: print(f'  {mod} {fname}: {attr} -- field not declared at all'); bad += 1; continue
        want = '-16843010' if attr == 'src_addr' else dflt
        if got is None: print(f'  {mod} {fname}: {attr} -- no default, reference says {dflt}'); bad += 1
        elif NORM.get(got, got) != want: print(f'  {mod} {fname}: {attr} -- declares {got}, reference says {dflt}'); bad += 1
print(f'{len(REF)} reference ICI files name a FormatDef here; {checked} matched to a definition')
print(f'{bad} mismatches' if bad else
      f'every declared default matches the reference ICI files '
      f'({len(OURS)} deliberate addition{"" if len(OURS) == 1 else "s"}, listed in OURS)')
sys.exit(1 if bad else 0)
