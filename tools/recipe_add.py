"""Add instructions seen at run time to existing recipe entries (no full rebuild needed).
Usage: recipe_add.py DATA_ISO SYSCARD.pce KEY BANK_IMAGE OFFSET[,OFFSET...] [KEY BANK_IMAGE OFFSETS ...]
BANK_IMAGE is the bank dump a trace run wrote for KEY (run/ovl/bank_KEY.bin). The entry's executed bitmap gets the
new offsets, static discovery runs again over the full image, and its segments and CRC are recomputed."""
import sys, os, zlib
sys.path.insert(0, os.path.dirname(__file__))
from dis6280 import OP, M
from discover import discover
here = os.path.dirname(os.path.abspath(__file__))
VOL = {}
for line in open(os.path.join(here, 'volatile.txt')):
    line = line.split('#')[0].strip()
    if not line: continue
    b, rest = line.split(':'); o, n = (rest.split('+') + ['1'])[:2]
    VOL.setdefault(int(b, 16), set()).update(range(int(o, 16), int(o, 16) + int(n)))
disc = open(sys.argv[1], 'rb').read(); rom = open(sys.argv[2], 'rb').read()[-0x40000:]
recipe = os.path.join(here, '../recipe/overlays.txt')
lines = open(recipe).read().split('\n')
args = sys.argv[3:]
for j in range(0, len(args), 3):
    key, imgp, offs = args[j:j + 3]
    bank = int(key[:2], 16); code = open(imgp, 'rb').read()
    i0 = next(i for i, l in enumerate(lines) if l.startswith(f'O {key} '))
    i1 = i0 + 1
    while i1 < len(lines) and lines[i1][:1] in ('S', 'R'): i1 += 1
    cov = bytearray(bytes.fromhex(lines[i0].split()[3]))
    for o in offs.split(','):
        o = int(o, 16); cov[o >> 3] |= 1 << (o & 7)
    dsc = discover(code, cov, () if bank == 0xF8 else VOL.get(bank, ()))
    need = bytearray(0x2000)
    for i in range(0x2000):
        if (cov[i >> 3] | dsc[i >> 3]) >> (i & 7) & 1:
            n = 1 + M[OP.get(code[i], ('NOP', 'imp'))[1]][0]
            for k in range(i, min(i + n, 0x2000)): need[k] = 1
    src = rom if bank < 0x20 else disc; tag = 'R' if bank < 0x20 else 'S'
    segs = []; i = 0
    while i < 0x2000:
        if not need[i]: i += 1; continue
        k = i
        while k < 0x2000 and need[k]: k += 1
        stack = [(i, k)]
        while stack:
            x, y = stack.pop()
            p = src.find(code[x:y])
            if p >= 0: segs.append((x, y - x, p))
            elif y - x > 1: m = (x + y) // 2; stack += [(m, y), (x, m)]
            else: sys.exit(f'{key}: byte {x:04X} not found in the source image')
        i = k
    segs.sort()
    crc = zlib.crc32(bytes(code[i] if need[i] else 0 for i in range(0x2000)))
    new = [f'O {key} {crc:08x} {bytes(cov).hex()} {dsc.hex()}'] + [f'{tag} {o:04x} {n} {p:x}' for o, n, p in segs]
    lines[i0:i1] = new
    print(key, 'executed', sum(bin(x).count('1') for x in cov), 'discovered', sum(bin(x).count('1') for x in dsc), 'segments', len(segs))
open(recipe, 'w').write('\n'.join(lines))
