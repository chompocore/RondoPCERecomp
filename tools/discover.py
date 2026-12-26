"""Static code discovery: from the instructions recorded as executed, follow untaken branch targets and the
fall-through paths after them, and the entries of jump tables, so code that no test run happened to reach is translated too.

A discovered instruction must not overlap any recorded instruction (the decoding stops when it would), and it is
translated with a live check of its own bytes, so a wrong guess can never run as native code: if the bytes are not
what was translated, the interpreter takes over. Discovered bytes are not marked as code for self-modifying-code
detection, so data the game writes is never mistaken for patched code. Discovered instructions may overlap each other, so
a wrong guess never hides a right one."""
import os, sys
sys.path.insert(0, os.path.dirname(__file__))
from dis6280 import OP, M

STOP = {'RTS', 'RTI', 'JMP', 'BRA', 'BRK'}

def ilen(op):
    return 1 + M[OP.get(op, ('NOP', 'imp'))[1]][0]

def discover(code, cov, volatile=(), entries=(), outside=None):
    """code: 8 KB bank image, cov: 1 KB bitmap of recorded instruction starts. Returns a 1 KB bitmap of new starts.
    entries: offsets other banks are known to enter at. outside: a set that receives the window this bank runs in, as
    ('win', address), and every address this bank enters in other windows."""
    rec = [i for i in range(0x2000) if cov[i >> 3] >> (i & 7) & 1]
    owner = bytearray(0x2000)            # 1: byte of a recorded instruction, 2: its first byte
    for i in rec:
        n = ilen(code[i])
        for k in range(i, min(i + n, 0x2000)): owner[k] = max(owner[k], 1)
        owner[i] = 2
    # which 8 KB window the bank runs in: calls that were executed inside the bank must land on
    # recorded instructions, while calls to a neighbouring bank only do so by chance
    starts = set(rec); votes = {}; total = {}
    for i in rec:
        mn, mode = OP.get(code[i], ('NOP', 'imp'))
        if mn in ('JSR', 'JMP') and mode == 'abs' and i + 2 < 0x2000:
            t = code[i + 1] | code[i + 2] << 8
            total.setdefault(t & 0xE000, set()).add(t)
            if (t & 0x1FFF) in starts: votes.setdefault(t & 0xE000, set()).add(t)
    win = max(votes, key=lambda w: len(votes[w]) ** 2 / len(total[w])) if votes else None
    found = set(); used = bytearray(owner)
    def targets(i):
        mn, mode = OP.get(code[i], ('NOP', 'imp')); n = ilen(code[i]); out = []
        if mn in ('JSR', 'JMP') and mode == 'abs' and win is not None and i + 2 < 0x2000:
            t = code[i + 1] | code[i + 2] << 8
            if t & 0xE000 == win: out.append(t & 0x1FFF)
            elif outside is not None: outside.add(t)
        if mode == 'rel' and i + 1 < 0x2000:
            out.append(i + n + (code[i + 1] - 256 if code[i + 1] > 127 else code[i + 1]))
        elif mode == 'zrel' and i + 2 < 0x2000:
            out.append(i + n + (code[i + 2] - 256 if code[i + 2] > 127 else code[i + 2]))
        if mn not in STOP: out.append(i + n)
        return out
    def follow(work):
        while work:
            i = work.pop()
            if not 0 <= i < 0x2000 or owner[i] == 2 or i in found: continue
            op = code[i]
            if op not in OP or op in (0x00, 0xFB): continue   # not an opcode, BRK or the trap opcode
            n = ilen(op)
            if i + n > 0x2000 or any(owner[k] for k in range(i, i + n)) or any(k in volatile for k in range(i, i + n)):
                continue                                       # would overlap recorded code or patched bytes
            found.add(i)
            for k in range(i, i + n): used[k] = 1
            used[i] = 2
            work += targets(i)
    if outside is not None: outside.add(('win', win))
    follow([t for i in rec for t in targets(i)])
    follow(list(entries))
    # jump tables: LDA table,Y / STA zz / LDA table+1,Y / STA zz+1 / JMP (zz), the push / RTS form of it, and
    # JMP (table,X). Entries are read up to known code, the first routine the table points to, or a value that
    # cannot be a routine's address.
    def table(i):
        w = lambda k: code[k] | code[k + 1] << 8
        op = code[i]
        if op == 0x7C and i + 3 <= 0x2000: return w(i + 1), w(i + 1) + 1, 0
        if op not in (0xB9, 0xBD) or i + 13 > 0x2000: return None
        if code[i + 3] == 0x85 and code[i + 5] == op and code[i + 8] == 0x85:
            z1, z2 = code[i + 4], code[i + 9]; first, second = w(i + 1), w(i + 6)
            if abs(z1 - z2) != 1: return None
            for k in range(i + 10, min(i + 20, 0x1FFE)):   # the jump follows, perhaps after a few other instructions
                if code[k] == 0x6C and w(k + 1) == 0x2000 + min(z1, z2):
                    return (first, second, 0) if z1 < z2 else (second, first, 0)
            return None
        if code[i + 3] == 0x48 and code[i + 4] == op and code[i + 7] == 0x48 and code[i + 8] == 0x60:
            return w(i + 5), w(i + 1), 1                   # high byte pushed first; RTS adds one
        return None
    done = set()
    while win is not None:
        new = []
        for i in sorted((starts | found) - done):
            done.add(i); t = table(i)
            if not t: continue
            lo, hi, add = t
            if lo & 0xE000 != win or hi & 0xE000 != win: continue
            lo &= 0x1FFF; hi &= 0x1FFF
            step = 2 if hi == lo + 1 else 1; end = 0x2000 if step == 2 else hi if hi > lo else 0x2000
            for n in range(128):
                x, y = lo + n * step, hi + n * step
                if x >= end or y >= 0x2000 or used[x] or used[y]: break
                a = (code[x] | code[y] << 8) + add
                if not 0x4000 <= a < 0x10000: break
                if a & 0xE000 != win:                      # a routine in another bank
                    if outside is not None: outside.add(a)
                    continue
                a &= 0x1FFF; new.append(a)
                if step == 2 and a > lo: end = min(end, a)
        if not new: break
        follow(new)
    bm = bytearray(1024)
    for i in found: bm[i >> 3] |= 1 << (i & 7)
    return bytes(bm)
