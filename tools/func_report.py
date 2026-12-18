"""Function-by-function check of the recompiled code.

Usage: func_report.py DISC.iso|.cue SYSCARD.pce RUNDIR [RUNDIR...] > report.txt
RUNDIRs come from `PCE_NATIVE=1 PCE_LOCKSTEP=1 pcerun ...`: their shadow/ovl/ folders hold, per bank version,
vcov (instructions run as native code and replayed instruction by instruction on the interpreter), icov (instructions
run on the interpreter), fcov (call / jump-table / interrupt targets) and the bank image.

A function is an entry point (static JSR/BSR target inside the bank's window, or a target seen at run time) plus
every translated instruction reachable from it without following calls. Instructions not reachable from any entry
form extra pieces named by their first address. Nothing from the game is printed except addresses."""
import os, sys, re, zlib, glob, collections
sys.path.insert(0, os.path.dirname(__file__))
from dis6280 import OP, M

here = os.path.dirname(os.path.abspath(__file__))
STOP = {'RTS', 'RTI', 'JMP', 'BRA', 'BRK'}
def ilen(op): return 1 + M[OP.get(op, ('NOP', 'imp'))[1]][0]
def bits(bm): return {i for i in range(0x2000) if bm[i >> 3] >> (i & 7) & 1}

def data_track(path):
    if not path.lower().endswith('.cue'): return open(path, 'rb').read()
    sys.exit('pass the data track (.iso) here')

def load_recipe(disc, rom):
    ovl = {}; cur = None
    for line in open(os.path.join(here, '../recipe/overlays.txt')):
        if line[0] == 'O':
            f = line.split(); cur = f[1]
            ovl[cur] = dict(bank=int(cur[:2], 16), exec=bits(bytes.fromhex(f[3])),
                            disc=bits(bytes.fromhex(f[4])) if len(f) > 4 else set(), img=bytearray(0x2000))
        elif line[0] in 'SR' and cur:
            _, o, ln, p = line.split(); o, ln, p = int(o, 16), int(ln), int(p, 16)
            ovl[cur]['img'][o:o + ln] = (disc if line[0] == 'S' else rom)[p:p + ln]
    return ovl

def window(img, code):
    votes = {}
    for i in code:
        mn, mode = OP.get(img[i], ('NOP', 'imp'))
        if mn in ('JSR', 'JMP') and mode == 'abs' and i + 2 < 0x2000:
            t = img[i + 1] | img[i + 2] << 8
            if (t & 0x1FFF) in code: votes[t & 0xE000] = votes.get(t & 0xE000, 0) + 1
    return max(votes, key=votes.get) if votes else None

def flow(img, i, win):
    """successors inside the function (no calls), and call targets"""
    mn, mode = OP.get(img[i], ('NOP', 'imp')); n = ilen(img[i]); nxt, calls = [], []
    if i + n > 0x2000: return [], []       # runs past the bank end (continues in the next bank)
    def tgt():
        return img[i + 1] | img[i + 2] << 8 if i + 2 < 0x2000 else None
    if mn == 'JSR' and mode == 'abs':
        t = tgt()
        if t is not None and win is not None and t & 0xE000 == win: calls.append(t & 0x1FFF)
    if mn == 'BSR' and i + 1 < 0x2000: calls.append(i + n + (img[i + 1] - 256 if img[i + 1] > 127 else img[i + 1]))
    if mn == 'JMP' and mode == 'abs':
        t = tgt()
        if t is not None and win is not None and t & 0xE000 == win: nxt.append(t & 0x1FFF)
    if mode == 'rel' and mn != 'BSR': nxt.append(i + n + (img[i + 1] - 256 if img[i + 1] > 127 else img[i + 1]))
    if mode == 'zrel': nxt.append(i + n + (img[i + 2] - 256 if img[i + 2] > 127 else img[i + 2]))
    if mn not in STOP: nxt.append(i + n)
    return nxt, calls

def hle_entries(rom):
    # System Card calls the player replaces with C (bios_hle.c: every jump-table entry not in passthrough[], and the
    # interrupt vectors) never run as 6280 code
    src = open(os.path.join(here, '../harness/bios_hle.c')).read()
    ncalls = len(re.findall(r'"[^"]*"', re.search(r'names\[\]\s*=\s*\{(.*?)\};', src, re.S).group(1)))
    passthru = {int(x) for x in re.search(r'passthrough\[\]\s*=\s*\{(.*?)\}', src).group(1).split(',')}
    ent = {i * 3 for i in range(ncalls) if i not in passthru}
    for i in range(5):
        ent.add((rom[0x1FF6 + i * 2] | rom[0x1FF7 + i * 2] << 8) & 0x1FFF)
    return ent

def main():
    disc = data_track(sys.argv[1]); rom = open(sys.argv[2], 'rb').read()[-0x40000:]
    rec = load_recipe(disc, rom)
    hle = hle_entries(rom)
    agg = {k: dict(v=set(), i=set(), f=set(), x=set(), runs=set()) for k in rec}
    unmapped = collections.Counter(); unmapped_i = collections.Counter()
    fails = []
    for rd in sys.argv[3:]:
        name = os.path.basename(rd.rstrip('/'))
        d = os.path.join(rd, 'shadow/ovl')
        keys = {f[-15:-4] for f in glob.glob(d + '/bank_*.bin')} | {f[-15:-4] for f in glob.glob(d + '/tcov_*.bin')}
        for key in sorted(keys):
            bank = int(key[:2], 16); bf = f'{d}/bank_{key}.bin'
            def rb(kind):
                p = f'{d}/{kind}_{key}.bin'
                return bits(open(p, 'rb').read()) if os.path.exists(p) else set()
            v, ic, fc = rb('tcov'), rb('icov'), rb('fcov')
            x = v | ic
            if not x and not fc: continue
            if v and key in rec:            # checked native instructions belong to exactly this translation
                agg[key]['v'] |= v; agg[key]['x'] |= v; agg[key]['runs'].add(name)
            v = set(); x = ic
            if not x and not fc: continue
            tgt = key if key in rec else None
            if tgt is None and os.path.exists(bf):
                img = open(bf, 'rb').read(); best, bn = None, 0
                for k, o in rec.items():
                    if o['bank'] != bank: continue
                    cm = o['exec'] | o['disc']
                    ok = sum(1 for a in cm if img[a] == o['img'][a])
                    if cm and ok >= 0.98 * len(cm) and ok > bn: best, bn = k, ok
                tgt = best
            if tgt is None:
                unmapped[key] += len(x); unmapped_i[key] += len(ic); continue
            a = agg[tgt]; a['v'] |= v; a['i'] |= ic; a['f'] |= fc; a['x'] |= x
            if x: a['runs'].add(name)
        log = os.path.join(rd, 'done')
        if os.path.exists(log):
            for l in open(log):
                if l.startswith('LOCKSTEP'): fails.append((name, l.strip()))

    rows = []; tot = collections.Counter(); uniq = {}
    for k, o in sorted(rec.items()):
        img = o['img']; code = o['exec'] | o['disc']
        win = window(img, o['exec'])
        a = agg[k]
        entries = set(a['f'] & code)
        for i in code:
            _, calls = flow(img, i, win)
            entries.update(t for t in calls if t in code)
        # pieces never reached from any entry get their own entry
        reach_any = set()
        def reach(e):
            seen, st = set(), [e]
            while st:
                i = st.pop()
                if i in seen or i not in code: continue
                seen.add(i)
                nxt, _ = flow(img, i, win)
                st.extend(nxt)
            return seen
        fsets = {}
        for e in sorted(entries):
            fsets[e] = reach(e); reach_any |= fsets[e]
        for i in sorted(code):
            if i not in reach_any:
                fsets[i] = reach(i); reach_any |= fsets[i]
        for e, body in sorted(fsets.items()):
            n = len(body); ex = body & a['x']; vv = body & a['v']; ii = body & a['i']
            if o['bank'] == 0 and e in hle and not ex: st = 'HLE'
            elif ii: st = 'INTERPRETED'
            elif not ex: st = 'NOT-RUN' if body & o['exec'] else 'STATIC-ONLY'
            elif vv >= body: st = 'FULL'
            else: st = 'PARTIAL'
            logical = f'{win + e:04X}' if win is not None else '----'
            rows.append((k, e, logical, n, len(body & o['exec']), len(body & o['disc']), len(ex), len(vv), len(ii), st, e in a['f']))
            sig = (o['bank'], e, b''.join(bytes(img[i:i + ilen(img[i])]) for i in sorted(body)))
            uniq.setdefault(sig, []).append((st, len(vv), n))
            tot[st] += 1
    # untranslated instructions that ran
    untrans = collections.Counter()
    for k, o in rec.items():
        extra = agg[k]['x'] - (o['exec'] | o['disc'])
        if extra: untrans[k] = len(extra)

    print('FUNCTION-BY-FUNCTION CHECK')
    print(f'runs: {len(sys.argv) - 3}   bank versions in recipe: {len(rec)}   functions/pieces: {len(rows)}')
    for s in ('FULL', 'PARTIAL', 'NOT-RUN', 'STATIC-ONLY', 'INTERPRETED', 'HLE'): print(f'  {s:12s} {tot[s]}')
    ninstr = sum(len(o["exec"] | o["disc"]) for o in rec.values())
    nv = sum(len(agg[k]['v'] & (rec[k]['exec'] | rec[k]['disc'])) for k in rec)
    nx = sum(len(agg[k]['x'] & (rec[k]['exec'] | rec[k]['disc'])) for k in rec)
    rank = {'FULL': 5, 'PARTIAL': 4, 'HLE': 3, 'INTERPRETED': 2, 'NOT-RUN': 1, 'STATIC-ONLY': 0}
    ut = collections.Counter()
    for sig, lst in uniq.items():
        best = max(lst, key=lambda t: (rank[t[0]], t[1]))
        ut[best[0]] += 1
    print(f'distinct functions (same entry and bytes in several bank versions counted once): {len(uniq)}')
    for st in ('FULL', 'PARTIAL', 'NOT-RUN', 'STATIC-ONLY', 'INTERPRETED', 'HLE'): print(f'  {st:12s} {ut[st]}')
    print(f'translated instructions: {ninstr}   ran in these tests: {nx}   checked as native: {nv}')
    print(f'lockstep failures: {len(fails)}')
    for n, l in fails[:20]: print('   ', n, l)
    print(f'instructions run outside any translation: {sum(untrans.values())} in recipe banks, {sum(unmapped.values())} in unknown bank versions')
    for k, n in unmapped.most_common(20): print(f'    unknown version {k}: {n} instructions run ({unmapped_i[k]} interpreted)')
    for k, n in untrans.most_common(20): print(f'    {k}: {n} untranslated instructions ran')
    print()
    print('bank_version      entry  logical  instrs  recorded  discovered  ran  native-checked  interpreted  status  (entry seen)')
    for r in rows:
        print(f'{r[0]:15s}  {r[1]:04X}   {r[2]:>5s}   {r[3]:6d}  {r[4]:8d}  {r[5]:10d}  {r[6]:4d}  {r[7]:14d}  {r[8]:11d}  {r[9]}{"  *" if r[10] else ""}')

main()
