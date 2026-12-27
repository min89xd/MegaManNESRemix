#!/usr/bin/env python3
"""Writes src/mm6_versions.inc: the releases of the games that are nearly the USA ones, as the few bytes that differ.
  versions.py NES_DIR WII_USA9 WII_USA10 [WII_OTHER ...]
NES_DIR: a set with the folders of "1 US - G-Q", "2 Europe - A-Z", ... (names below). WII_*: folders with game/ and dlc/ of
decrypted contents (.app). Every file of a WII_OTHER folder that the remix reads and that is not the USA one gets an entry.
A delta holds, over and over: bytes to copy, bytes to leave out, how many bytes follow, those bytes (LEB128 numbers)."""
import glob, os, re, struct, sys
ROOT = os.path.dirname(os.path.abspath(__file__)) + '/../../../'
def fnv(d):
    h = 2166136261
    for b in d: h = (h ^ b) * 16777619 & 0xFFFFFFFF
    return h
def leb(n):
    o = bytearray()
    while True:
        o.append(n & 127 | (128 if n > 127 else 0)); n >>= 7
        if not n: return bytes(o)
SHIFTS = sorted(((d, k) for d in range(41) for k in range(41) if d or k), key=lambda t: (max(t), sum(t)))
def delta(a, b):
    """a -> b"""
    ops, i, j = [], 0, 0
    while i < len(a) or j < len(b):
        s = i
        while i < len(a) and j < len(b) and a[i] == b[j]: i += 1; j += 1
        copy, i0, j0 = i - s, i, j
        if i < len(a) or j < len(b):
            for d, k in ([(d, d) for d in range(1, len(a) + 1)] if len(a) == len(b) else SHIFTS):
                x, y = a[i+d:i+d+8], b[j+k:j+k+8]
                if x == y and (len(x) == 8 or i + d + len(x) == len(a) and j + k + len(y) == len(b)): i += d; j += k; break
            else: raise ValueError(f'too different at {i:#x} {j:#x}')
        ops.append((copy, i - i0, b[j0:j]))
    out = b''.join(leb(c) + leb(d) + leb(len(t)) + t for c, d, t in ops)
    got, p = bytearray(), 0
    for c, d, t in ops: got += a[p:p+c] + t; p += c + d
    assert bytes(got) == b
    return out
def u8(d):
    root, = struct.unpack('>I', d[4:8]); n, = struct.unpack('>I', d[root+8:root+12]); names = root + 12 * n
    for i in range(1, n):
        a, off, size = struct.unpack('>III', d[root+12*i:root+12*i+12]); s = names + (a & 0xFFFFFF)
        if not a >> 24: yield d[s:d.index(b'\0', s)].decode('latin1'), d[off:off+size]
def wii(folder):
    r = {}
    for part in 'game', 'dlc':
        for f in sorted(glob.glob(f'{glob.escape(folder)}/{part}/*.app')):
            d = open(f, 'rb').read(); i = os.path.basename(f)[:2]
            if d[:4] == b'\x55\xaa\x38\x2d' and (i == '02' if part == 'game' else i > '01'):
                for name, x in u8(d): r[part + i, name] = x
    return r
NES = sys.argv[1] + '/'; REV = '4 Betas, Prototypes, Revisions/Revisions/'
USA = {1: 'Mega Man (USA)', 2: 'Mega Man 2 (USA)', 3: 'Mega Man 3 (USA)', 4: 'Mega Man 4 (USA) (Rev 1)', 5: 'Mega Man 5 (USA)', 6: 'Mega Man 6 (USA)'}
def rom(p): return open(NES + p + '.nes', 'rb').read()
image = {g: rom('1 US - G-Q/' + n) for g, n in USA.items()}
base, fixes, others, blob = [], [], [], bytearray()
for g, d in image.items(): base.append((g, d[:8], d[16:], USA[g]))
base.insert(4, (4, image[4][:8], rom(REV + 'USA/Mega Man 4 (USA)')[16:], 'Mega Man 4 (USA)'))
def fix(game, a, b, label, note):
    if any(f[1] == len(a) and f[2] == fnv(a) for f in fixes): return
    try: x = delta(a, b)
    except ValueError as e: raise SystemExit(f'{note} {label}: {e}')
    fixes.append((game, len(a), fnv(a), len(b), fnv(b), len(blob), label, note)); blob.extend(x)
for g in range(1, 7):
    n = 'Mega Man' + (f' {g}' if g > 1 else '')
    if g < 6: fix(g, rom(REV + f'USA/{n} (USA) (Virtual Console)')[16:], image[g][16:], 'Virtual Console', n)
    fix(g, rom(REV + f'USA/{n} (World) (Mega Man Legacy Collection)' + (' (Unl)' if g > 4 else ''))[16:], image[g][16:], 'Legacy Collection', n)
seen = set()
for region, pats in ('European', ['2 Europe - A-Z/Europe A-M/Mega Man*', REV + 'Europe/Mega Man*']), ('Japanese', ['2 Japan - A-Z/Japan P-S/Rockman*', REV + 'Japan/Rockman*']):
    for p in pats:
        for f in sorted(glob.glob(NES + p + '.nes')):
            m = re.match(r'(?:Mega Man|Rockman)(?: (\d))? ', os.path.basename(f)); d = open(f, 'rb').read()[16:]; g = int(m[1] or 1)
            if len(d) == len(image[g]) - 16 and fnv(d) not in seen: seen.add(fnv(d)); others.append((g, len(d), fnv(d), region, os.path.basename(f)[:-4]))
src = ''.join(open(f, encoding='utf-8', errors='replace').read() for f in glob.glob(ROOT + 'src/*.[ch]'))
read = set(re.findall(r'"/?(\w+\.(?:bin|brsar))"', src))
usa = {9: wii(sys.argv[2]), 10: wii(sys.argv[3])}
for folder in sys.argv[4:]:
    w = wii(folder); game = 9 if any(n == 'rockman9.brsar' for _, n in w) else 10
    for k in sorted(w):
        if (k[1] in read or re.fullmatch(r'st[01][0-9a-f]\.bin', k[1])) and usa[game].get(k) != w[k]:
            fix(game, w[k], usa[game][k], '', f'{k[0]} {k[1]}, {os.path.basename(os.path.normpath(folder))}')
o = ['/* Written by tools/crossover/versions/versions.py; read by mm6_versions.c. */',
     'static const struct { uint8_t game, head[8]; uint32_t size, fnv; } k_base[] = {   /* the games the remix is made for: header, program and picture data */']
o += [f'    {{{g}, {{{", ".join(f"0x{x:02X}" for x in h)}}}, {len(d)}, 0x{fnv(d):08X}u}},   /* {n} */' for g, h, d, n in base] + ['};']
o += ['static const struct { uint8_t game; uint32_t from_size, from, size, fnv; uint16_t delta; const char *label; } k_fix[] = {   /* nearly the same: back to the USA bytes */']
o += [f'    {{{g}, {a}, 0x{b:08X}u, {c}, 0x{d:08X}u, {e}, "{l}"}},   /* {n} */' for g, a, b, c, d, e, l, n in fixes] + ['};']
o += ['static const struct { uint8_t game; uint32_t size, fnv; const char *label; } k_other[] = {   /* known, and not usable: their data lies elsewhere */']
o += [f'    {{{g}, {a}, 0x{b:08X}u, "{l}"}},   /* {n} */' for g, a, b, l, n in others] + ['};', 'static const uint8_t k_delta[] = {']
o += ['    ' + ', '.join(str(x) for x in blob[i:i+32]) + ',' for i in range(0, len(blob), 32)] + ['};']
open(ROOT + 'src/mm6_versions.inc', 'w', newline='\n').write('\n'.join(o) + '\n')
print(len(fixes), 'fixes,', len(others), 'others,', len(blob), 'bytes of deltas')
