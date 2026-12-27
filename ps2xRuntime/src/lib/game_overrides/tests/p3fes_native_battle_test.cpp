// Differential test. Compile like p3fes_native_setup_test.cpp with the generated
// sources named below on the include path.
#include "H_Cdvd_CacheRemove_0x102870.cpp"
#include "h_cdvd_001028c0_0x1028c0.cpp"
#include "librwcore_babinmtx_004c1d10_0x4c1d10.cpp"
#include "librwcore_babinmtx_004c1c50_0x4c1c50.cpp"
#include "RwV2dLength_0x4c6af0.cpp"
#include "RwV2dNormalize_0x4c6b20.cpp"
#include "btlTarget_002d2990_0x2d2990.cpp"
#include "btlTarget_002d2ee0_0x2d2ee0.cpp"
#include "btlTarget_002d2c10_0x2d2c10.cpp"
#include "btlTarget_002d25c0_0x2d25c0.cpp"
#include "btlTarget_002d2f50_0x2d2f50.cpp"
#include "btlTarget_002d32b0_0x2d32b0.cpp"
#include "librpworld_bamesh_004965a0_0x4965a0.cpp"
#include "qsort_0x5225f8.cpp"
#include "../p3fes_native_setup.cpp"
#include "../p3fes_native_battle.cpp"
#include <cassert>
#include <random>

#define SLOW(BITS, TYPE) \
    TYPE ps2SlowLoad##BITS(uint8_t *, R5900Context *, PS2Runtime *, uint32_t) { std::abort(); } \
    void ps2SlowStore##BITS(uint8_t *, R5900Context *, PS2Runtime *, uint32_t, TYPE) { std::abort(); }
SLOW(8, uint8_t)
SLOW(16, uint16_t)
SLOW(32, uint32_t)
SLOW(64, uint64_t)
SLOW(128, __m128i)
bool PS2Runtime::eeCheckpointSlow(uint32_t) noexcept { return false; }
void PS2Runtime::handleBreak(uint8_t *, R5900Context *) { std::abort(); }
bool PS2Runtime::replaceFunction(uint32_t pc, RecompiledFunction fn)
{
    g_ps2RecompiledFunctionTable[(pc - g_ps2RecompiledFunctionTableBase) >> 2] = fn;
    return true;
}
PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t pc)
{
    return g_ps2RecompiledFunctionTable[(pc - g_ps2RecompiledFunctionTableBase) >> 2];
}
void ps2_stubs::memcpy(uint8_t *ram, R5900Context *ctx, PS2Runtime *)
{
    const uint32_t dst = getRegU32(ctx, 4);
    std::memcpy(ram + dst, ram + getRegU32(ctx, 5), getRegU32(ctx, 6));
    SET_GPR_U32(ctx, 2, dst);
    ctx->pc = getRegU32(ctx, 31);
}
bool PS2Runtime::dispatchGuestBranch(uint8_t *ram, R5900Context *ctx, uint32_t target, uint32_t, uint32_t ret, GuestBranchKind, const char *)
{
    auto fn = g_ps2RecompiledFunctionTable[(target - g_ps2RecompiledFunctionTableBase) >> 2];
    if (!fn) { std::printf("no function %X\n", target); std::abort(); }
    ctx->pc = target;
    fn(ram, ctx, this);
    return ctx->pc == ret;
}
const uint32_t g_ps2RecompiledFunctionTableBase = 0x100000u;
const uint32_t g_ps2RecompiledFunctionTableEnd = 0x540000u;
const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0x440000u / 4u;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[g_ps2RecompiledFunctionTableSlotCount]{};



int main()
{
    using namespace p3fes_native_battle;
    alignas(PS2Runtime) static uint8_t storage[sizeof(PS2Runtime)];
    auto *rt = reinterpret_cast<PS2Runtime *>(storage);
    std::vector<uint8_t> memory(PS2_RAM_SIZE);
    auto ram=memory.data();
    std::mt19937 rng(28);
    removeGuest=H_Cdvd_CacheRemove_0x102870;
    tailGuest=h_cdvd_001028c0_0x1028c0;
    targetGuest=btlTarget_002d32b0_0x2d32b0;
    auto bind=[&](U a,Fn fn){rt->replaceFunction(a,fn);};
    bind(0x4c1d10,librwcore_babinmtx_004c1d10_0x4c1d10);
    bind(0x4c1c50,librwcore_babinmtx_004c1c50_0x4c1c50);
    bind(0x4c6af0,RwV2dLength_0x4c6af0);
    bind(0x4c6b20,RwV2dNormalize_0x4c6b20);
    bind(0x2d2990,btlTarget_002d2990_0x2d2990);
    bind(0x2d2ee0,btlTarget_002d2ee0_0x2d2ee0);
    bind(0x2d2c10,btlTarget_002d2c10_0x2d2c10);
    bind(0x2d25c0,btlTarget_002d25c0_0x2d25c0);
    bind(0x2d2f50,btlTarget_002d2f50_0x2d2f50);
    verify=true;
    constexpr U gp=0x780000, base=0x900000;
    for (U it=0; it<2200; ++it)
    {
        R5900Context c{};
        SET_GPR_U32(&c,31,0x101010);
        SET_GPR_U32(&c,28,gp);
        SET_GPR_U32(&c,29,0x1800000);
        U owner=rng();
        SET_GPR_S32(&c,4,int32_t(owner));
        for (U i=0; i<256; ++i)
        {
            auto p=ram+table+stride*i;
            put(p,it%10==0 ? 0u : it%10==1 ? 1u : U(rng()%3));
            put(p+4,it%10==1 || rng()%2 ? owner : U(rng()));
        }
        c.pc=cache;
        auto native=c;
        std::array<uint8_t,256*stride> saved, expected;
        std::memcpy(saved.data(),ram+table,saved.size());
        verify=false;
        removeHook(ram,&native,rt);
        std::memcpy(expected.data(),ram+table,expected.size());
        std::memcpy(ram+table,saved.data(),saved.size());
        verify=true;
        removeHook(ram,&c,rt);
        assert(!std::memcmp(expected.data(),ram+table,expected.size()));
        assert(native.pc==c.pc && !std::memcmp(native.r,c.r,sizeof c.r));
        assert(!removes.bad);
        std::memset(ram+base,0,0x9000);
        std::memset(ram+0x1800000-256,0,256);
        put(ram+gp-0x4904,base);
        put(ram+gp-0x7d84,float(int(rng()%201)-100)/100);
        U count=it==1 ? 1 : it==2 ? 2 : it%19==0 ? 0 : 1+rng()%8;
        U link=base+0x2cc;
        auto pos=[&](){return float(int(rng()%3200)-1600)+.25f;};
        for (U k=0; k<count; ++k)
        {
            U p=base+0x1000+k*0x500;
            put(ram+link,p);
            link=p+0x4cc;
            int16_t x=10+rng()%120,y=10+rng()%120;
            put(ram+p,x);
            put(ram+p+2,y);
            put(ram+p+4,float(rng()%200));
            for (U q=0; q<4; ++q)
            {
                Point v{coord(x)+(q==1||q==2?60.f:-60.f)+float(k),coord(y)+(q>=2?60.f:-60.f)};
                if (it%2) v={pos(),pos()};
                put(ram+p+8+step*q,v);
            }
        }
        for (U q=0;q<4;++q)
            put(ram+0x6978c0+8*q,Point{q==1||q==2?.707f:-.707f,q>=2?.707f:-.707f});
        put(ram+base+0x798,Point{pos(),pos()});
        put(ram+base+0x8c8,Point{pos(),pos()});
        if (it==2)
        {
            put(ram+0x960070,0u);
            put(ram+0x960074,0x80000000u);
            put(ram+base+0x1508,read<Point>(ram+base+0x1008));
        }
        if (it==1)
        {
            // A wall across the only direct path. All four corners are
            // beyond the 7000-unit search range, leaving no free route.
            U p=base+0x1000;
            put(ram+p,int16_t(70));
            put(ram+p+2,int16_t(70));
            put(ram+p+4,0.f);
            for (U q=0;q<4;++q)
                put(ram+p+8+step*q,Point{q==1||q==2?12000.f:-12000.f,q>=2?12000.f:-12000.f});
            put(ram+base+0x798,Point{-15000.f,0});
            put(ram+base+0x8c8,Point{15000.f,0});
        }
        c.f[12]=it%7 ? float(rng()%500) : 10000.f;
        c.pc=target;
        Graph predicted;
        assert(predicted.build(ram,&c));
        if (it==1) assert(predicted.last==0);
        if (it==2) assert(predicted.errorSlot==0x960070);
        // Run the actual commit path too, from the identical graph.
        std::array<uint8_t,0x9000> initial, committed;
        std::memcpy(initial.data(),ram+base,initial.size());
        native=c;
        verify=false;
        targetHook(ram,&native,rt);
        std::memcpy(committed.data(),ram+base,committed.size());
        std::memcpy(ram+base,initial.data(),initial.size());
        if (it==2) { put(ram+0x960070,0u); put(ram+0x960074,0x80000000u); }
        verify=true;
        targetHook(ram,&c,rt);
        assert(native.pc==c.pc && GPR_U64(&native,2)==GPR_U64(&c,2));
        for (int reg=16; reg<32; ++reg)
            assert(!std::memcmp(&native.r[reg], &c.r[reg], sizeof c.r[reg]));
        assert(!std::memcmp(native.f+20,c.f+20,12*sizeof(float)));
        assert(!std::memcmp(committed.data(),ram+base,committed.size()));
        if (graphs.bad)
        {
            std::printf("bad graph %u n=%u v0=%u expected=%u pc=%x\n",it,count,getRegU32(&c,2),predicted.last,c.pc);
            for (U i=0;i<count*4+6;++i)
                for (U j=0;j<step;j+=4)
                {
                    U a=read(reinterpret_cast<uint8_t*>(&predicted.node(i))+j), b=read(ram+predicted.addr(i)+j);
                    if (a!=b) { std::printf("node %u +%x native %x guest %x\n",i,j,a,b); break; }
                }
            return 1;
        }
    }
    bind(comparePc,librpworld_bamesh_004965a0_0x4965a0);
    sortGuest=qsort_0x5225f8;
    bind(sortPc,sortHook);
    for (U it=0;it<2500;++it)
    {
        R5900Context c{};
        U n=it<64 ? it : it%5==0 ? 1000 : rng()%240;
        for (U i=0;i<n;++i)
        {
            U p=0x30000+20*i,m=0x40000+128*i;
            put(ram+0x20000+4*i,p);
            put(ram+p+8,it%7==0 ? 0x40000u : it%5==0 ? U(0x40000+128*(i%4)) : m);
            ram[m+7]=rng()%2 ? 255 : 0;
            put(ram+m,U(rng()%2 ? m+16 : 0));
            put(ram+m+16,m+32);
            ram[m+32+35]=rng()%16;
            for (U off:{12,14,16,18}) put(ram+p+off,uint16_t(it%9==0 ? 0 : rng()%3));
        }
        c.pc=sortPc;
        SET_GPR_U32(&c,4,0x20000);
        SET_GPR_U32(&c,5,n);
        SET_GPR_U32(&c,6,4);
        SET_GPR_U32(&c,7,comparePc);
        SET_GPR_U32(&c,29,0x1800000);
        SET_GPR_U32(&c,31,0x4987ec);
        std::vector<U> slots(n), sorted(n);
        if (n) std::memcpy(slots.data(),ram+0x20000,n*4);
        auto native=c;
        verify=false;
        sortHook(ram,&native,rt);
        if (n)
        {
            std::memcpy(sorted.data(),ram+0x20000,n*4);
            std::memcpy(ram+0x20000,slots.data(),n*4);
        }
        verify=true;
        sortHook(ram,&c,rt);
        assert(native.pc==c.pc && (!n || !std::memcmp(sorted.data(),ram+0x20000,n*4)));
        if (sorts.bad) { std::printf("sort bad %u n=%u pc=%x\n",it,n,c.pc); return 1; }
    }
    assert(sorts.checked==2500);
    logCounters();
    assert(graphs.checked>=2000);
}
