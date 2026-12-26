"""Add what lockstep runs executed outside any translation to the recipe: new bank versions and extra instructions.
Usage: recipe_merge.py DATA_ISO SYSCARD.pce RECIPE RUNDIR...   (RUNDIR/shadow/ovl from PCE_LOCKSTEP=1 runs)"""
import sys,os,glob,zlib,collections
T=os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0,T)
from dis6280 import OP,M
from discover import discover
def ilen(o): return 1+M[OP.get(o,('NOP','imp'))[1]][0]
def bits(b): return {i for i in range(0x2000) if b[i>>3]>>(i&7)&1}
def pack(s):
    b=bytearray(1024)
    for i in s: b[i>>3]|=1<<(i&7)
    return bytes(b)
VOL=collections.defaultdict(set)
for l in open(os.path.join(T,'volatile.txt')):
    l=l.split('#')[0].strip()
    if l: b,r=l.split(':'); o,n=(r.split('+')+['1'])[:2]; VOL[int(b,16)]|=set(range(int(o,16),int(o,16)+int(n)))
disc=open(sys.argv[1],'rb').read(); rom=open(sys.argv[2],'rb').read()[-0x40000:]
recipe=sys.argv[3]; head=[]; ent={}; order=[]
for l in open(recipe).read().split('\n'):
    f=l.split()
    if not f: continue
    if f[0]=='O': cur=f[1]; order.append(cur); ent[cur]=dict(bank=int(cur[:2],16),ex=bits(bytes.fromhex(f[3])),ds=bits(bytes.fromhex(f[4])) if len(f)>4 else set(),img=bytearray(0x2000),have=set(),lines=[l],new=False,dirty=False)
    elif f[0] in 'SR':
        o,n,p=int(f[1],16),int(f[2]),int(f[3],16); e=ent[cur]; e['img'][o:o+n]=(disc if f[0]=='S' else rom)[p:p+n]; e['have']|=set(range(o,o+n)); e['lines'].append(l)
    else: head.append(l)
def span(img,s,b): return {k for i in s for k in range(i,min(i+ilen(img[i]),0x2000))}-(VOL[b] if b!=0xF8 else set())
for q,e in ent.items(): e['key']=q; e['sp']=span(e['img'],e['ex'],e['bank'])
obs={}; full_img={}; together={}
for r in sys.argv[4:]:
    if glob.glob(r+'/shadow/ovl/icov_FF_*.bin') or glob.glob(r+'/shadow/ovl/cov_FF_*.bin'): print('skipped, ran into bank FF:',r); continue
    for f in glob.glob(r+'/shadow/ovl/bank_*.bin'): full_img.setdefault(os.path.basename(f)[5:-4],open(f,'rb').read()); together.setdefault(r,set()).add(os.path.basename(f)[5:-4])
    for f in glob.glob(r+'/shadow/ovl/icov_*.bin'):
        ic=bits(open(f,'rb').read())
        if not ic: continue
        k=os.path.basename(f)[5:-4]; d=os.path.dirname(f)
        if k not in obs: obs[k]=[set(),set(),open(f'{d}/bank_{k}.bin','rb').read()]
        obs[k][0]|=ic; obs[k][1]|=bits(open(f'{d}/cov_{k}.bin','rb').read())
def same(a,b,s): return all(a[i]==b[i] for i in s)
added=0
for k,(ic,cv,img) in sorted(obs.items(),key=lambda t:-len(t[1][1])):
    b=int(k[:2],16)
    # every translation whose code bytes match this image; the player uses the exact one, else the largest
    ms=[ent[q] for q in order if ent[q]['bank']==b and same(img,ent[q]['img'],ent[q]['sp'])] if b>=0x68 and b<0x88 else []
    use=set(cv if b>=0x68 and b<0x88 else ic)
    for e in ms: use|=e['ex']
    full=span(img,use,b); hit=ent.get(k)
    if hit is None and ms:
        e=max(ms,key=lambda e:len(e['sp'])); real=e['img'] if e['new'] else full_img.get(e['key'])
        if real is not None and same(img,real,full): hit=e
    if hit is None:
        hit=ent[k]=dict(bank=b,ex=set(),ds=set(),img=bytearray(img),new=True,dirty=True,sp=set(),key=k); order.append(k)
    elif not hit['new']: hit['full']=full_img[hit['key']]; hit['img']=bytearray(hit['full'])
    n0=len(hit['ex']); hit['ex']|=use; hit['dirty']=hit['dirty'] or len(hit['ex'])>n0; hit['sp']|=full; added+=len(hit['ex'])-n0
ALL=os.environ.get('RONDO_ALL')   # search every version again, not only those with new recordings
if ALL:
    for q in order:
        e=ent[q]
        if e['bank']==0xF8: continue   # work RAM: a later dump no longer holds the code
        if q in full_img:
            e['dirty']=True
            if not e['new']: e['old']=bytes(e['img']); e['full']=full_img[q]; e['img']=bytearray(full_img[q])
        else: print(q,'has no full image: kept as it is')
def build(k,entries=()):
    e=ent[k]; b=e['bank']; img=bytes(e['img']) if e['new'] else bytes(e['full']); vol=() if b==0xF8 else VOL[b]
    seeds=set()
    if e['new'] or ALL:
        used=set(span(img,e['ex'],0xF8))
        for q in order:
            o=ent[q]
            if o['bank']!=b or q==k: continue
            for i in o['ex']-e['ex']-seeds:
                r=range(i,min(i+ilen(img[i]),0x2000))
                if i+len(r)<=0x2000 and img[i]==o['img'][i] and all(img[j]==o['img'][j] and j not in used and j not in vol for j in r): seeds.add(i); used|=set(r)
    e['out']=set(); ds=bits(discover(img,pack(e['ex']|seeds),vol,sorted(entries),e['out']))|seeds
    if not e['new'] and not ALL: ds|=e['ds']-e['ex']
    if ALL and not e['new']:       # earlier finds that do not clash with recorded code
        used=span(img,e['ex'],0xF8)
        for i in sorted(e['ds']-ds-e['ex']):
            r=set(range(i,min(i+ilen(img[i]),0x2000)))
            if img[i]==e['old'][i] and not r&used: ds.add(i)
    e['known']=e['ex']|ds
    need=span(img,e['ex']|ds,0xF8); src=rom if b<0x20 else disc; tag='R' if b<0x20 else 'S'; segs=[]; miss=[]; i=0
    while i<0x2000:
        if i not in need: i+=1; continue
        j=i
        while j<0x2000 and j in need: j+=1
        st=[(i,j)]
        while st:
            x,y=st.pop(); p=src.find(img[x:y])
            if p>=0: segs.append((x,y-x,p))
            elif y-x>1: m=(x+y)//2; st+=[(m,y),(x,m)]
            else: miss.append(x)
        i=j
    segs.sort(); crc=zlib.crc32(bytes(img[i] if i in need else 0 for i in range(0x2000)))
    e['lines']=[f"O {k} {crc:08x} {pack(e['ex']).hex()} {pack(ds).hex()}"]+[f'{tag} {o:04x} {n} {p:x}' for o,n,p in segs]
    print(k,'NEW' if e['new'] else 'extended','executed',len(e['ex']),'seeded',len(seeds),'discovered',len(ds),'segments',len(segs),'missing',len(miss))
for k in order:
    if ent[k]['dirty']: build(k)
# routines entered from another bank: every bank version seen in the same run in the window the address belongs to
if ALL:
    entries={}
    for round_ in range(4):
        votes={}
        for k in order:
            for x in ent[k].get('out',()):
                if isinstance(x,tuple) and x[1] is not None: votes.setdefault(ent[k]['bank'],[]).append(x[1])
        win={b:max(set(v),key=v.count) for b,v in votes.items()}; again=set()
        for k in order:
            addrs=[x for x in ent[k].get('out',()) if isinstance(x,int) and 0x4000<=x<0xE000]
            near=set().union(*[ks for ks in together.values() if k in ks]) if addrs else ()
            for a in addrs:
                c=[q for q in near if q in ent and 'out' in ent[q] and win.get(ent[q]['bank'])==a&0xE000]
                if any((a&0x1FFF) in ent[q]['known'] for q in c): continue
                for q in c:
                    if (a&0x1FFF) not in entries.setdefault(q,set()): entries[q].add(a&0x1FFF); again.add(q)
        print('round',round_,'versions with new entries from other banks',len(again))
        if not again: break
        for k in sorted(again): build(k,entries[k])
order.sort(); open(recipe,'w',newline='\n').write('\n'.join(head+[l for k in order for l in ent[k]['lines']])+'\n')
print('observations',len(obs),'instructions added',added,'versions',len(order))
