#!/usr/bin/env python3
"""Writes p3fes_native_floors_code.inc: the plan of a random Tartarus floor as plain C++, so that new floors load faster.

  floor_plan_code.py <folder with the recompiler's .cpp files> <p3fes_native_floors_code.inc>

It is made from your own SLUS_216.21 like the rest of the recompiled code, so the result is not part of the repository.
build_vita_release.sh runs it. One local variable per register, a plain jump per branch.
"""
import re, sys
R = sys.argv[1].rstrip('/') + '/'
F=[('RpRandom_0x488f30',0x488f30,'random'),('k_field_001bab60_0x1bab60',0x1bab60,'blockShape'),('k_dungeon_001bb090_0x1bb090',0x1bb090,'placeBlock'),
   ('k_dungeon_001bc630_0x1bc630',0x1bc630,'blockFits'),('k_dungeon_001bcac0_0x1bcac0',0x1bcac0,'growFrom'),('k_dungeon_001bd450_0x1bd450',0x1bd450,'makeFloor')]
N='zero at v0 v1 a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 s0 s1 s2 s3 s4 s5 s6 s7 t8 t9 k0 k1 gp sp fp ra'.split()
names={a:n for _,a,n in F}
saved={16,17,18,19,20,21,22,23,30,31}
out=[]
def gen(fn,start,name):
    W={}
    for l in open(R+fn+'.cpp'):
        m=re.match(r'\s*// 0x([0-9a-f]+): 0x([0-9a-f]+)\s',l)
        if m: W[int(m[1],16)]=int(m[2],16)
    end=max(W)
    # function ends with its last jr ra + delay slot
    last=max(a for a in W if W[a]==0x03E00008); end=last+4
    used=set(); body={}; targets=set()
    def g(r):
        if r==0: return '0ull'
        used.add(r); return N[r]
    def s(r,e):
        if r==0: return ''
        used.add(r); return '%s = %s;'%(N[r],e)
    def sx(e): return 'sx(%s)'%e
    def one(a,w):
        if w==0: return ''
        op=w>>26; rs=w>>21&31; rt=w>>16&31; rd=w>>11&31; sh=w>>6&31; fu=w&63; im=w&0xffff; si=im-0x10000 if im&0x8000 else im
        adr=lambda:'static_cast<uint32_t>(%s + %d)'%(g(rs),si) if si>=0 else 'static_cast<uint32_t>(%s - %d)'%(g(rs),-si)
        stack = rs==29 and rt in saved
        if op==0:
            if fu==0x21: return s(rd,sx('%s + %s'%(g(rs),g(rt))))
            if fu==0x23: return s(rd,sx('%s - %s'%(g(rs),g(rt))))
            if fu==0x2d: return s(rd,g(rs) if rt==0 else '%s + %s'%(g(rs),g(rt)))
            if fu==0x24: return s(rd,'%s & %s'%(g(rs),g(rt)))
            if fu==0x25: return s(rd,'%s | %s'%(g(rs),g(rt)))
            if fu==0x26: return s(rd,'%s ^ %s'%(g(rs),g(rt)))
            if fu==0x2a: return s(rd,'static_cast<int64_t>(%s) < static_cast<int64_t>(%s)'%(g(rs),g(rt)))
            if fu==0x2b: return s(rd,'%s < %s'%(g(rs),g(rt)))
            if fu==0: return s(rd,sx('%s << %d'%(g(rt),sh)))
            if fu==2: return s(rd,sx('static_cast<uint32_t>(%s) >> %d'%(g(rt),sh)))
            if fu==3: return s(rd,'static_cast<int64_t>(static_cast<int32_t>(%s) >> %d)'%(g(rt),sh))
            if fu==4: return s(rd,sx('static_cast<uint32_t>(%s) << (%s & 31u)'%(g(rt),g(rs))))
            if fu==0x3c: return s(rd,'%s << %d'%(g(rt),sh+32))
            if fu==0x3e: return s(rd,'%s >> %d'%(g(rt),sh+32))
            if fu==0x3f: return s(rd,'static_cast<uint64_t>(static_cast<int64_t>(%s) >> %d)'%(g(rt),sh+32))
            if fu==0x18:
                return s(rd,sx('static_cast<uint32_t>(%s) * static_cast<uint32_t>(%s)'%(g(rs),g(rt)))) # the low word; hi is not read
            if fu==0x1b: return 'rest = divide(%s, %s);'%(g(rs),g(rt))
            if fu==0x10: return s(rd,'rest')
        if op==9: return s(rt,'%d'%si+'ull' if rs==0 and si>=0 else sx('%s + %d'%(g(rs),si) if si>=0 else '%s - %d'%(g(rs),-si)))
        if op==0xa: return s(rt,'static_cast<int64_t>(%s) < %d'%(g(rs),si))
        if op==0xb: return s(rt,'%s < static_cast<uint64_t>(int64_t{%d})'%(g(rs),si))
        if op==0xc: return s(rt,'%s & %du'%(g(rs),im))
        if op==0xd: return s(rt,'%s | %du'%(g(rs),im))
        if op==0xf: return s(rt,sx('0x%Xu'%(im<<16)))
        if op in (0x1e,0x37,0x1f,0x3f) and stack: return '' # the host's own stack keeps these
        if op==0x20: return s(rt,'static_cast<uint64_t>(int64_t{m.get<int8_t>(%s)})'%adr())
        if op==0x21: return s(rt,'static_cast<uint64_t>(int64_t{m.get<int16_t>(%s)})'%adr())
        if op==0x23: return s(rt,'static_cast<uint64_t>(int64_t{m.get<int32_t>(%s)})'%adr())
        if op==0x24: return s(rt,'m.get<uint8_t>(%s)'%adr())
        if op==0x25: return s(rt,'m.get<uint16_t>(%s)'%adr())
        if op==0x28: return 'm.put(%s, static_cast<uint8_t>(%s));'%(adr(),g(rt))
        if op==0x29: return 'm.put(%s, static_cast<uint16_t>(%s));'%(adr(),g(rt))
        if op==0x2b: return 'm.put(%s, static_cast<uint32_t>(%s));'%(adr(),g(rt))
        if op==0x1f and rs==29: return 'm.put(%s, %s);'%(adr(),g(rt))      # sq of a temporary: only 64 bits are ever used
        if op==0x1e and rs==29: return s(rt,'m.get<uint64_t>(%s)'%adr())
        raise SystemExit('%s %x: %08x op %x fu %x'%(name,a,w,op,fu))
    def cond(w,a):
        op=w>>26; rs=w>>21&31; rt=w>>16&31; im=w&0xffff; si=im-0x10000 if im&0x8000 else im; t=a+4+4*si
        if op==4: return ('' if rs==rt else '%s == %s'%(g(rs),g(rt))),t
        if op==5: return '%s != %s'%(g(rs),g(rt)),t
        if op==7: return 'static_cast<int64_t>(%s) > 0'%g(rs),t
        if op==6: return 'static_cast<int64_t>(%s) <= 0'%g(rs),t
        if op==1 and rt==0: return 'static_cast<int64_t>(%s) < 0'%g(rs),t
        if op==1 and rt==1: return 'static_cast<int64_t>(%s) >= 0'%g(rs),t
        return None
    a=start; lines=[]
    while a<=end:
        w=W.get(a,0); c=cond(w,a) if w else None
        if c:
            d=one(a+4,W.get(a+4,0)); targets.add(c[1])
            if c[0]=='': lines.append((a,'%s goto L%X;'%(d,c[1])))
            elif d: lines.append((a,'taken = %s; %s if (taken) goto L%X;'%(c[0],d,c[1])))
            else: lines.append((a,'if (%s) goto L%X;'%(c[0],c[1])))
            delay=a+4; a+=8; lines.append((delay,None)); continue
        if w==0x03E00008:
            d=one(a+4,W.get(a+4,0)); lines.append((a,(d+' ' if d else '')+'return v0;')); used.add(2); a+=8; continue
        if w>>26==3:
            t=(w&0x3ffffff)<<2; d=one(a+4,W.get(a+4,0))
            if t==0x1B9120: used.add(2); e='v0 = kField;'
            elif t==0x19D3F0: e=''
            elif t==0x17D800: used.update((2,28)); e='v0 = static_cast<uint64_t>(int64_t{m.get<int32_t>(static_cast<uint32_t>(gp - 0x4D4C))});'
            elif t==0x521408: used.update((2,4,5,6)); e='m.fill(static_cast<uint32_t>(a0), static_cast<uint8_t>(a1), static_cast<uint32_t>(a2)); v0 = a0;'
            else:
                used.update((2,4,5,6,7,8,28,29)); e='v0 = %s(m, gp, sp, a0, a1, a2, a3, t0);'%names[t]
            lines.append((a,(d+' '+e).strip())); a+=8; continue
        lines.append((a,one(a,w))); a+=4
    # the unused way: only what is reached is written; labels where needed
    dele={x for x,l in lines if l is None}
    assert not (targets & dele),name
    assert all(start<=t<=end for t in targets)
    params=[4,5,6,7,8]
    loc=[N[r] for r in sorted(used) if r not in params+[28,29,0]]
    pr='static uint64_t %s(const Memory &m, uint64_t gp, uint64_t sp, %s)'%(name,', '.join('uint64_t '+N[r] for r in params))
    txt=[pr,'{']
    txt.append('    uint64_t %s;'%', '.join(x+' = 0u' for x in loc))
    s_='\n'.join(l or '' for _,l in lines)
    if 'taken' in s_: txt.append('    bool taken;')
    if 'rest' in s_: txt.append('    uint64_t rest = 0u;')
    for r in (4,5,6,7,8,28,29):
        if r not in used: txt.append('    (void)%s;'%N[r])
    for a,l in lines:
        if a in targets: txt.append('L%X:'%a)
        if l: txt.append('    '+l)
        elif a in targets: txt.append('    ;')
    txt.append('}')
    out.append('\n'.join(txt))
for f in F: gen(*f)
HEAD = '''// Written by a script from the instructions of the six functions (one local variable per register, a plain jump per branch).
// Included by p3fes_native_floors.cpp only.

'''
open(sys.argv[2], 'w').write(HEAD + '\n\n'.join(out) + '\n')
