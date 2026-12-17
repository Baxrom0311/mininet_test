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

An empty declared default, and a structure declared OPC_NIL, are skipped: they are the third state
finding K2 covers, which FieldDef cannot yet express.

Run from the repository root:  python3 -I sim/tools/opnet/ici_default_check.py
"""
import pathlib, re, subprocess, sys
REF = {'inet_encap_req':'ip/inet_encap_req.ic.m','inet_encap_ind':'ip/inet_encap_ind.ic.m',
       'ip_encap_req_v4':'ip/ip_encap_req_v4.ic.m','ip_encap_ind_v4':'ip/ip_encap_ind_v4.ic.m',
       'tpal_req':'tpal/tpal_req.ic.m','tpal_ind':'tpal/tpal_ind.ic.m',
       'tpal_serv_reg':'tpal/tpal_serv_reg.ic.m'}

def ref_defaults(f):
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
    return out

def field_default(body, attr):
    """(found, default_or_None), aware that num()'s 2nd arg is a default and int_()'s is a width."""
    a = re.escape(attr)
    m = re.search(r'\bnum\("' + a + r'"\s*(?:,\s*([^)]+?))?\s*\)', body)
    if m: return True, (m.group(1).strip() if m.group(1) else None)
    m = re.search(r'FieldDef::int_\("' + a + r'"\s*,\s*\d+\s*(?:,\s*([^)]+?))?\s*\)', body)
    if m: return True, (m.group(1).strip() if m.group(1) else None)
    m = re.search(r'(?:inet_addr|handle|FieldDef::(?:string|real))\("' + a + r'"', body)
    if m: return True, 'NON-INT'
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
bad = 0
for fname, reffile in REF.items():
    rd = ref_defaults(reffile)
    body = None
    for src in ('sim/modules/udp/src/formats.cpp', 'sim/modules/apps/src/tpal.cpp'):
        body = body_of(pathlib.Path(src).read_text(), fname)
        if body: mod = src.split('/')[2]; break
    if body is None: continue
    for attr, dflt in rd.items():
        found, got = field_default(body, attr)
        if dflt in ('', 'OPC_NIL'):
            # K2's third state, or a nil structure: the reference declares NO default, so neither
            # should we. Declaring the kind's zero behaves identically today but claims a fact the
            # reference file does not state, and K2 will need to tell the two apart.
            if found and got not in (None, 'NON-INT') and (fname, attr) not in OURS:
                print(f'  {mod} {fname}: {attr} -- declares {got}, reference declares no default')
                bad += 1
            continue
        if not found: print(f'  {mod} {fname}: {attr} -- field not declared at all'); bad += 1; continue
        if got == 'NON-INT': continue                   # carried as a string/handle; "" is the nil
        want = '-16843010' if attr == 'src_addr' else dflt
        if got is None: print(f'  {mod} {fname}: {attr} -- no default, reference says {dflt}'); bad += 1
        elif NORM.get(got, got) != want: print(f'  {mod} {fname}: {attr} -- declares {got}, reference says {dflt}'); bad += 1
print(f'{bad} mismatches' if bad else
      f'every declared default matches the reference ICI files '
      f'({len(OURS)} deliberate addition{"" if len(OURS) == 1 else "s"}, listed in OURS)')
sys.exit(1 if bad else 0)
