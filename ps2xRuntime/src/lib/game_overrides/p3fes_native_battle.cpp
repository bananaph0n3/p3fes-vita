#include "p3fes_native_battle.h"
#include "p3fes_native_setup.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_memory.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace p3fes_native_battle
{
namespace
{
using U = uint32_t;
using Fn = PS2Runtime::RecompiledFunction;
constexpr U cache = 0x102870, target = 0x2d32b0, table = 0x7d6f80, stride = 0x94;
Fn removeGuest, tailGuest, targetGuest;
bool verify;
struct Counts { unsigned long long native = 0, guest = 0, checked = 0, bad = 0; };
Counts removes, graphs;

template<class T = U> T read(const uint8_t *p)
{
    T v;
    std::memcpy(&v, p, sizeof v);
    return v;
}
template<class T> void put(uint8_t *p, T v) { std::memcpy(p, &v, sizeof v); }
bool valid(U p, U size) { return p >= 0x10000 && !(p & 3) && p <= PS2_RAM_SIZE - size; }

void removeHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt)
{
    if (ctx->pc != cache) return removeGuest(ram, ctx, rt);
    ++removes.native;
    const auto owner = GPR_U64(ctx, 4);
    auto *entries = ram + table;
    // Verification runs both halves of the original loop on the real table.
    std::vector<uint8_t> copy;
    auto saved = verify ? getRegU32(ctx, 31) : 0;
    if (verify)
    {
        copy.assign(entries, entries + 256*stride);
        entries = copy.data();
    }
    for (U i = 0; i < 256; ++i, entries += stride)
        if (read(entries) && uint64_t(int64_t(read<int32_t>(entries+4))) == owner)
            put(entries, 0u);
    if (verify)
    {
        do
        {
            removeGuest(ram, ctx, rt);
            if (ctx->pc != 0x1028c0) break;
            tailGuest(ram, ctx, rt);
        } while (ctx->pc == 0x102884);
        ++removes.checked;
        if (ctx->pc != saved || GPR_U64(ctx,3) || GPR_U64(ctx,5) != table + 255*stride ||
            GPR_U64(ctx,6) != table || GPR_U64(ctx,7) != 256 ||
            std::memcmp(copy.data(), ram + table, copy.size())) ++removes.bad;
        return;
    }
    SET_GPR_U32(ctx,3,0);
    SET_GPR_U32(ctx,5,table + 255*stride);
    SET_GPR_U32(ctx,6,table);
    SET_GPR_U32(ctx,7,256);
    ctx->pc = getRegU32(ctx,31);
}

struct Point { float x, y; };
Point delta(Point a, Point b) { return {FPU_SUB_S(a.x,b.x), FPU_SUB_S(a.y,b.y)}; }
Point scale(Point a, float s) { return {FPU_MUL_S(a.x,s), FPU_MUL_S(a.y,s)}; }
float dot(Point a, Point b) { return FPU_ADD_S(FPU_MUL_S(a.y,b.y), FPU_MUL_S(a.x,b.x)); }
bool lt(float a, float b) { return FPU_C_OLT_S(a,b); }
bool le(float a, float b) { return FPU_C_OLE_S(a,b); }
float coord(int16_t x) { return FPU_CVT_S_W(25*int(x)-1750); }

// 2D2EE0 counts collinear as positive. 2D2990 has a separate zero result.
int side(Point a, Point b, Point c, bool strict)
{
    auto u = delta(b,a), v = delta(c,a);
    float cross = FPU_SUB_S(FPU_MUL_S(u.x,v.y), FPU_MUL_S(u.y,v.x));
    return lt(cross,0) ? -1 : strict && le(cross,0) ? 0 : 1;
}
bool crosses(Point a, Point b, Point c, Point d, bool strict)
{
    return side(a,b,c,strict) != side(a,b,d,strict) && side(c,d,a,strict) != side(c,d,b,strict);
}

// Node addresses are guest addresses. Work in a private copy so malformed
// lists, overfull adjacency arrays and RW error paths can fall back cleanly.
constexpr U step = 0x130;
struct Node
{
    Point pos, mid;
    U link;
    float distance, clearance;
    U pad[5], edges[32];
    float costs[32];
};
static_assert(sizeof(Node) == step);
struct Block
{
    U address;
    Node nodes[4];
};
struct Graph
{
    U base, flags, count = 0;
    float limit, threshold;
    Point directions[4];
    std::vector<Block> blocks;
    std::array<U,128> links{};
    Node extra[6];
    U last = 0;
    U errorSlot = 0;
    bool zeroLength = false;
    U addr(unsigned i) const
    {
        return i < count*4 ? blocks[i/4].address + 8 + step*(i%4) : base + 0x2d0 + step*(i-count*4);
    }
    Node &node(unsigned i) { return i < count*4 ? blocks[i/4].nodes[i%4] : extra[i-count*4]; }
    float length(Point v) { return ps2FpuSqrt(flags,dot(v,v)); }
    Point unit(Point v, float len)
    {
        if (le(len,0)) { zeroLength = true; return scale(v,len); }
        return scale(v,ps2FpuDivide(flags,1.f,len));
    }
    // 2D2C10 tests perimeter edges and previously constructed links.
    bool blocked(U i, U j)
    {
        if (node(j).link == addr(i)) return true;
        Point a = node(i).pos, b = node(j).pos;
        for (U k=0; k<count*4; ++k)
        {
            U next = (k & ~3u) + ((k+1)&3);
            if (k!=i && k!=j && next!=i && next!=j &&
                crosses(node(k).pos,node(next).pos,a,b,false)) return true;
        }
        for (U k=0; k<i; ++k)
        {
            const Node &n = node(k);
            if (le(n.distance,0) || !n.link) continue;
            if (crosses(n.pos,node(links[k]).pos,a,b,false)) return true;
        }
        return false;
    }
    // 2D25C0: midpoint visibility, including the original inside-box bypass.
    bool hidden(U i, U j)
    {
        Point a = node(i).mid, b = node(j).mid;
        for (U k=0; k<count*4; k+=4)
        {
            for (U q=k; q<k+4; ++q)
            {
                const Node &n = node(q);
                if (q==i || q==j || le(n.distance,0) || lt(length(delta(n.mid,a)),1) ||
                    lt(length(delta(n.mid,b)),1)) continue;
                if (crosses(n.pos,node(links[q]).pos,a,b,true)) return true;
            }
            auto inside = [&](Point p) {
                auto lo = node(k).pos, hi = node(k+2).pos;
                return lt(lo.x,p.x) && lt(lo.y,p.y) && !le(hi.x,p.x) && !le(hi.y,p.y);
            };
            if (inside(a) || inside(b)) continue;
            for (U q=0; q<4; ++q)
                if (crosses(node(k+q).pos,node(k+((q+1)&3)).pos,a,b,true)) return true;
        }
        return false;
    }
    bool build(uint8_t *ram, R5900Context *ctx)
    {
        U gp = getRegU32(ctx,28), sp = getRegU32(ctx,29);
        if (!valid(gp-0x4904,4) || !valid(gp-0x7d84,4) || !valid(sp-256,256)) return false;
        base = read(ram+gp-0x4904);
        if (!valid(base,0x9f0)) return false;
        flags = ctx->fcr31;
        limit = ctx->f[12];
        threshold = read<float>(ram+gp-0x7d84);
        std::memcpy(directions,ram+0x6978c0,sizeof directions);
        std::memcpy(extra,ram+base+0x2d0,sizeof extra);
        blocks.reserve(8);
        for (U p=read(ram+base+0x2cc); p; p=read(ram+p+0x4cc))
        {
            if (count==32 || !valid(p,0x4d0)) return false;
            auto &b = blocks.emplace_back();
            ++count;
            b.address = p;
            std::memcpy(b.nodes,ram+p+8,sizeof b.nodes);
        }
        auto center = [&](U k) {
            auto p = ram+blocks[k/4].address;
            return Point{coord(read<int16_t>(p)),coord(read<int16_t>(p+2))};
        };
        auto radius = [&](U k) { return read<float>(ram+blocks[k/4].address+4); };
        for (U q=0; q<4; ++q)
        {
            bool right = q==1 || q==2, top = q>=2;
            // With an empty list the guest uses the incoming stack scratch.
            const uint8_t *p = ram+sp-64+4*q;
            int x = read<int16_t>(p), y = read<int16_t>(p+2);
            float r = read<float>(p-16);
            for (U k=0; k<count; ++k)
            {
                p = ram+blocks[k].address;
                int a=read<int16_t>(p), b=read<int16_t>(p+2);
                if (!k || ((right ? a>=x : a<=x) && (top ? b>=y : b<=y)))
                    x=a, y=b, r=read<float>(p+4);
            }
            int n = FPU_CVT_W_S(FPU_ADD_S(500.f,r));
            int pad = int16_t(n/25 + (n%25 != 0));
            x = int16_t(x+(right ? pad : -pad));
            y = int16_t(y+(top ? pad : -pad));
            extra[q].pos = {coord(right ? x : std::max(x,0)),coord(top ? y : std::max(y,0))};
        }
        const U end = count*4;
        for (U i=0; i<end+4; ++i)
        {
            Node &a = node(i);
            float best=7000;
            U found=end+4;
            Point direction{};
            for (U j=0; j<(i<end ? end+4 : end); ++j)
            {
                if (i/4==j/4) continue;
                Point d=delta(node(j).pos,a.pos);
                float len=length(d);
                if (i<end)
                {
                    Point u=unit(d,len);
                    if (le(dot(u,directions[i%4]),threshold) || !lt(len,best) || blocked(i,j)) continue;
                    direction=u;
                }
                else
                {
                    if (!lt(len,best)) continue;
                    direction=unit(d,len);
                }
                found=j;
                best=len;
            }
            if (found==end+4 || (i>=end && node(found).link==addr(i)))
            {
                a.distance=-1;
                continue;
            }
            Point d=scale(direction,FPU_MUL_S(.5f,best));
            a.mid={FPU_ADD_S(a.pos.x,d.x),FPU_ADD_S(a.pos.y,d.y)};
            a.link=addr(found);
            if (i<end) links[i]=found;
            a.distance=best;
            a.clearance=i>=end ? 500.f : FPU_SUB_S(length(delta(center(i),found<end ? center(found) : node(found).pos)),
                FPU_ADD_S(radius(i),found<end ? radius(found) : 0.f));
        }
        // A zero direction calls 4C1D10(25), then 4C1C50({1,25}).
        // Only the first error is published into an empty RW error slot.
        if (zeroLength)
        {
            U p=0x960070+read(ram+gp-0x4420);
            if (!valid(p,8)) return false;
            if (!read(ram+p) && read(ram+p+4)==0x80000000u) errorSlot=p;
        }
        for (U i=0; i<end+6; ++i)
        {
            Node &a=node(i);
            U n=0;
            auto active=[&](U k) {
                return k>=end+4 || (!le(node(k).distance,0) && (k>=end || !lt(node(k).clearance,limit)));
            };
            if (active(i))
                for (U j=0; j<end+6; ++j)
                    if (i!=j && active(j) && !hidden(i,j))
                    {
                        if (n>=31) return false; // leave room for terminator
                        a.costs[n]=length(delta(a.mid,node(j).mid));
                        a.edges[n++]=addr(j);
                    }
            a.edges[n]=0;
            last=n;
        }
        return true;
    }
    bool matches(uint8_t *ram, bool commit)
    {
        bool same=true;
        auto transfer=[&](U p, const void *data, size_t bytes) {
            if (commit) std::memcpy(ram+p,data,bytes);
            else if (std::memcmp(ram+p,data,bytes)) same=false;
        };
        const U error[2]={1,25};
        if (errorSlot) transfer(errorSlot,error,sizeof error);
        transfer(base+0x2d0,extra,sizeof extra);
        for (U i=0; i<count; ++i)
            transfer(blocks[i].address+8,blocks[i].nodes,sizeof blocks[i].nodes);
        return same;
    }
};

// A generated function can yield inside a loop. In verify mode finish
// its nonblocking callees before comparing the final guest writes.
unsigned long long resumes=0;
void reference(Fn fn, uint8_t *ram,R5900Context *ctx,PS2Runtime *rt,U ret)
{
    fn(ram,ctx,rt);
    for (U n=0;ctx->pc!=ret && n<65536;++n)
    {
        if (ctx->pc<0x100000 || ctx->pc>=0x540000) break;
        auto next=rt->lookupFunction(ctx->pc);
        if (!next) break;
        ++resumes;
        next(ram,ctx,rt);
    }
}

constexpr U sortPc=0x5225f8, comparePc=0x4965a0;
Fn sortGuest;
Counts sorts;
struct Triangle
{
    U ptr, material;
    int alpha;
    uint16_t keys[4];

    int compare(const Triangle &b) const
    {
        if (material==b.material) return 0;
        if (alpha!=b.alpha) return alpha-b.alpha;
        for (int i=0; i<4; ++i)
            if (keys[i]!=b.keys[i]) return int(keys[i])-int(b.keys[i]);
        return 0;
    }
};

// Same pivot choices and equal-element swaps as 5225F8. The order among
// equal keys matters to the greedy mesh reorder that consumes this list.
bool sortTriangles(Triangle *a, int n, unsigned depth=0)
{
    if (depth>48) return false;
    auto insertion=[&] {
        for (int i=1; i<n; ++i)
            for (int j=i; j && a[j-1].compare(a[j])>0; --j)
                std::swap(a[j-1],a[j]);
    };
    if (n<7) { insertion(); return true; }
    auto median=[&](int x,int y,int z) {
        if (a[x].compare(a[y])<0)
            return a[y].compare(a[z])<0 ? y : a[x].compare(a[z])<0 ? z : x;
        return a[y].compare(a[z])>0 ? y : a[x].compare(a[z])<0 ? x : z;
    };
    int mid=n/2, left=0, right=n-1;
    if (n>40)
    {
        int d=n/8;
        left=median(0,d,2*d);
        mid=median(mid-d,mid,mid+d);
        right=median(right-2*d,right-d,right);
    }
    if (n>7) mid=median(left,mid,right);
    std::swap(a[0],a[mid]);
    int lo=1, i=1, j=n-1, hi=n-1;
    bool swapped=false;
    for (;;)
    {
        while (i<=j)
        {
            int c=a[i].compare(a[0]);
            if (c>0) break;
            if (!c) { std::swap(a[lo++],a[i]); swapped=true; }
            ++i;
        }
        while (i<=j)
        {
            int c=a[j].compare(a[0]);
            if (c<0) break;
            if (!c) { std::swap(a[hi--],a[j]); swapped=true; }
            --j;
        }
        if (i>j) break;
        std::swap(a[i++],a[j--]);
        swapped=true;
    }
    if (!swapped) { insertion(); return true; }
    int l=i-lo, r=hi-j;
    int s=std::min(lo,l);
    for (int k=0;k<s;++k) std::swap(a[k],a[i-s+k]);
    s=std::min(n-1-hi,r);
    for (int k=0;k<s;++k) std::swap(a[i+k],a[n-s+k]);
    return (l<2 || sortTriangles(a,l,depth+1)) && (r<2 || sortTriangles(a+n-r,r,depth+1));
}

bool sortMesh(uint8_t *ram,R5900Context *ctx,PS2Runtime *rt)
{
    U p=getRegU32(ctx,4), count=getRegU32(ctx,5), ret=getRegU32(ctx,31);
    if (count>65536 || !valid(p,count*4)) return false;
    static std::vector<Triangle> work;
    work.resize(count);
    for (U i=0;i<count;++i)
    {
        auto &t=work[i];
        t.ptr=read(ram+p+4*i);
        if (!valid(t.ptr,20)) return false;
        t.material=read(ram+t.ptr+8);
        if (!p3fes_native_setup::materialAlphaKey(ram,t.material,t.alpha)) return false;
        unsigned k=0;
        for (U off : {16u,18u,14u,12u}) t.keys[k++]=read<uint16_t>(ram+t.ptr+off);
    }
    if (!sortTriangles(work.data(),int(count))) return false;
    ++sorts.native;
    if (verify)
    {
        reference(sortGuest,ram,ctx,rt,ret);
        ++sorts.checked;
        bool same=ctx->pc==ret;
        for (U i=0;i<count;++i) same &= read(ram+p+4*i)==work[i].ptr;
        if (!same && ++sorts.bad<=4)
            std::fprintf(stderr,"[p3fes-battle] sort mismatch n=%u pc=%x ret=%x\n",count,ctx->pc,ret);
    }
    else
    {
        for (U i=0;i<count;++i) put(ram+p+4*i,work[i].ptr);
        ctx->pc=ret;
    }
    return true;
}

void sortHook(uint8_t *ram,R5900Context *ctx,PS2Runtime *rt)
{
    U ret=getRegU32(ctx,31);
    if (ctx->pc==sortPc && (ret==0x4987ec || ret==0x498f0c) &&
        getRegU32(ctx,6)==4 && getRegU32(ctx,7)==comparePc)
    {
        if (sortMesh(ram,ctx,rt)) return;
        ++sorts.guest;
    }
    sortGuest(ram,ctx,rt);
}

void targetHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt)
{
    Graph graph;
    if (ctx->pc!=target || !graph.build(ram,ctx))
    {
        if (verify && graphs.guest<4)
            std::fprintf(stderr,"[p3fes-battle] fallback pc=%x gp=%x sp=%x groups=%u\n",ctx->pc,getRegU32(ctx,28),getRegU32(ctx,29),graph.count);
        ++graphs.guest;
        return targetGuest(ram,ctx,rt);
    }
    ++graphs.native;
    if (verify)
    {
        U ret=getRegU32(ctx,31);
        reference(targetGuest,ram,ctx,rt,ret);
        ++graphs.checked;
        if (ctx->pc!=ret || GPR_U64(ctx,2)!=graph.last || !graph.matches(ram,false))
        {
            ++graphs.bad;
            std::fprintf(stderr,"[p3fes-battle] graph mismatch pc=%x groups=%u zero=%d v0=%u expected=%u\n",
                         ctx->pc,graph.count,graph.zeroLength,getRegU32(ctx,2),graph.last);
        }
        return;
    }
    graph.matches(ram,true);
    SET_GPR_U32(ctx,2,graph.last);
    ctx->pc=getRegU32(ctx,31);
}

// 0x2A46E0 moves the fight's camera, once a frame after 0x286540 has coloured the fighters. Fighters are hidden by flags: 2 while
// the camera shows someone else alone (0x2A3E80), 1 when they are so near that they would fill the picture (0x2A4330); 4 overrules
// both. 0x286540 then takes 28 of 255 from their alpha every frame, and gives it back afterwards. So when the camera jumped back
// from a close-up, the enemy was missing at first and needed nine frames to come back. Now whoever was hidden is there at once
// after a jump; without a jump he still fades in. P3FES_CLOSE_UNITS=0 leaves it as it was.
constexpr U moveCamera=0x2a46e0;
Fn cameraGuest;
unsigned long long shownAtOnce, cameraJumps;
void cameraHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt)
{
    static float before[3];
    static U hidden[16];
    const U back=getRegU32(ctx,31), gp=getRegU32(ctx,28);
    const bool whole=ctx->pc==moveCamera;
    cameraGuest(ram,ctx,rt);
    if (!whole) return;
    for (U steps=0; ctx->pc!=back; ++steps)
    {
        if (steps>=20000 || !rt->hasFunction(ctx->pc)) return;
        rt->lookupFunction(ctx->pc)(ram,ctx,rt);
    }
    const auto word=[&](U a) { U v; std::memcpy(&v,ram+a,4); return v; };
    const auto good=[](U a, U size) { return a>=0x1000 && a%4==0 && a<=PS2_RAM_SIZE-size; };
    const U fight=word(gp-0x4904);
    if (!good(fight,0x160)) return;
    static U lastFight;
    if (fight!=lastFight) { lastFight=fight; std::memset(hidden,0,sizeof hidden); }
    float now[3], far=0;
    std::memcpy(now,ram+fight+0xbc,12);
    for (int i=0;i<3;++i) { far+=(now[i]-before[i])*(now[i]-before[i]); before[i]=now[i]; }
    static U sinceJump;
    if (far>100.0f*100.0f) { sinceJump=0; ++cameraJumps; }
    else ++sinceJump;
    const bool jumped=sinceJump<=2;
    for (U side=0;side<2;++side)
        for (U unit=word(fight+0x150+8*side), n=0; good(unit,0xa38) && n<16; unit=word(unit+0xa34), ++n)
        {
            U *slot=nullptr, *free=nullptr;
            for (U &h : hidden)
                if (h==unit) slot=&h;
                else if (!h) free=&h;
            const U flags=ram[unit];
            if ((flags&3) && !(flags&4))
            {
                if (!slot && free) *free=unit;
                continue;
            }
            if (!slot) continue;
            uint8_t &alpha=ram[unit+0x37];
            if (jumped && alpha<255)
            {
                alpha=255;
                ram[unit+0x98]|=4;
                // The model has got its colour for this frame already.
                const uint8_t whole=uint8_t(255.0f*(ram[unit+0x33]/255.0f)*(ram[unit+0x3f]/255.0f)*(ram[unit+0x43]/255.0f)+0.5f);
                if (const U model=word(unit+0x9f4); good(model,0xd4)) ram[unit+0x51]=ram[model+0xd3]=whole;
                ++shownAtOnce;
            }
            if (alpha==255) *slot=0;
        }
}
}

bool install(PS2Runtime &runtime)
{
    const char *mode=std::getenv("P3FES_NATIVE_BATTLE");
    if (mode && *mode=='0') return false;
    verify=mode && !std::strcmp(mode,"verify");
    auto bind=[&](U addr, Fn hook, Fn &original) {
        auto fn=runtime.lookupFunction(addr);
        if (!fn || fn==hook) return fn!=nullptr;
        original=fn;
        return runtime.replaceFunction(addr,hook);
    };
    tailGuest=runtime.lookupFunction(0x1028c0);
    if (const char *option=std::getenv("P3FES_CLOSE_UNITS"); !option || *option!='0')
        bind(moveCamera,cameraHook,cameraGuest);
    return tailGuest && bind(cache,removeHook,removeGuest) && bind(target,targetHook,targetGuest) &&
           bind(sortPc,sortHook,sortGuest);
}

void logCounters()
{
    auto log=[](const char *name, Counts c) {
        std::fprintf(stderr,"[p3fes-battle] %s native=%llu guest=%llu checked=%llu bad=%llu\n",
                     name,c.native,c.guest,c.checked,c.bad);
    };
    log("remove",removes);
    log("graph",graphs);
    log("sort",sorts);
    std::fprintf(stderr,"[p3fes-battle] camera jumps=%llu hidden fighters there at once=%llu\n",cameraJumps,shownAtOnce);
    if (verify && resumes) std::fprintf(stderr,"[p3fes-battle] resumed=%llu\n",resumes);
}
}
