// Host test: hierarchy, sectors and mesh setup. Build from the repository root with RECOMP set to the
// folder of the generated code: see p3fes_native_adx_decode_test.cpp for the flags, with -include for
// librphanim_rphanim_00465930, _00466720, librwcore_baframe_004cb270, RwFrameForAllChildren, librtanim_rtanim_004bca00, _004bcb20.
// Also -include generated 4965a0, 4967a0, 521250 and 5225f8 sources.
#include "../p3fes_native_setup.cpp"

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
const uint32_t g_ps2RecompiledFunctionTableBase = 0x400000u;
const uint32_t g_ps2RecompiledFunctionTableEnd = 0x540000u;
const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0x140000u / 4u;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[g_ps2RecompiledFunctionTableSlotCount]{};
static unsigned g_triangles = 0;
// The area sum of one matching triangle: only counted here.
void librtanim_rtanim_004bc830_0x4bc830(uint8_t *ram, R5900Context *ctx, PS2Runtime *)
{
    ++g_triangles;
    const uint32_t data = getRegU32(ctx, 9);
    uint32_t n;
    std::memcpy(&n, ram + data + 0x10u, 4u);
    n = n * 31u + getRegU32(ctx, 6) + 7u * getRegU32(ctx, 7) + 13u * getRegU32(ctx, 8);
    std::memcpy(ram + data + 0x10u, &n, 4u);
    ctx->pc = getRegU32(ctx, 31);
}

// Record calls in guest RAM. Poison freed buffers after snapshotting their contents.
constexpr uint32_t trace = 0xA0000, bitsAddr = 0xB0000, copyAddr = 0xC0000;
static void allocator(uint8_t *ram, R5900Context *ctx, PS2Runtime *)
{
    using namespace p3fes_native_setup;
    const unsigned i = r32(ram, trace), arg = getRegU32(ctx, 4);
    if (i >= 4) std::abort();
    w32(ram, trace, i + 1);
    const uint32_t record = trace + 16 + i * 16;
    w32(ram, record, ctx->pc);
    w32(ram, record + 4, arg);
    w32(ram, record + 8, getRegU32(ctx, 31));
    if (ctx->pc == 0x500000)
    {
        w32(ram, record + 12, getRegU32(ctx, 5));
        const uint32_t result = r32(ram, trace + 4) == i + 1 ? 0 : i ? copyAddr : bitsAddr;
        SET_GPR_U32(ctx, 2, result);
    }
    else
    {
        const unsigned size = r32(ram, trace + (arg == bitsAddr ? 20 : 36));
        if ((arg != bitsAddr && arg != copyAddr) || size > 16384) std::abort();
        std::memcpy(ram + arg + 0x4000, ram + arg, size);
        std::memset(ram + arg, 0xCD, size);
    }
    ctx->pc = getRegU32(ctx, 31);
}

int main()
{
    using namespace p3fes_native_setup;
    auto bind = [](uint32_t a, PS2Runtime::RecompiledFunction fn) { g_ps2RecompiledFunctionTable[(a - 0x400000u) / 4u] = fn; };
    bind(0x465930, librphanim_rphanim_00465930_0x465930);
    bind(0x466720, librphanim_rphanim_00466720_0x466720);
    bind(0x4CB270, librwcore_baframe_004cb270_0x4cb270);
    bind(0x4CB6E0, RwFrameForAllChildren_0x4cb6e0);
    bind(0x4BCA00, librtanim_rtanim_004bca00_0x4bca00);
    bind(0x4BCB20, librtanim_rtanim_004bcb20_0x4bcb20);
    bind(0x4BC830, librtanim_rtanim_004bc830_0x4bc830);
    bind(kCompare, librpworld_bamesh_004965a0_0x4965a0);
    bind(kReorder, librpworld_bamesh_004967a0_0x4967a0);
    bind(0x500000, allocator);
    bind(0x500004, allocator);
    bind(0x521250, memcpy_0x521250);
    bind(0x5225F8, qsort_0x5225f8);
    std::mt19937 random(3);
    alignas(PS2Runtime) static uint8_t storage[sizeof(PS2Runtime)];
    auto *runtime = reinterpret_cast<PS2Runtime *>(storage);
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    const uint32_t gp = 0x7D2CF0u, sp = 0x1F00000u, hierarchy = 0x20000u, nodes = 0x21000u, frames = 0x40000u;
    g_attach = librphanim_rphanim_00465930_0x465930;
    g_mipmap = librtanim_rtanim_004bca00_0x4bca00;
    if (!install(*runtime)) return 1;
    const auto same = [&](R5900Context &x, R5900Context &y, const char *what, unsigned round, bool full = false) {
        if (!full) std::copy(a.begin() + sp - 0x8000, a.begin() + sp, b.begin() + sp - 0x8000);
        if (a != b || x.pc != y.pc || getRegU32(&x, 2) != getRegU32(&y, 2) ||
            (full && std::memcmp(x.r + 2, y.r + 2, 16)) ||
            std::memcmp(x.r + 16, y.r + 16, 128) || std::memcmp(x.r + 28, y.r + 28, 64))
        {
            std::printf("MISMATCH %s round %u at %zX v0 %X/%X\n", what, round,
                        size_t(std::mismatch(a.begin(), a.end(), b.begin()).first - a.begin()), getRegU32(&x, 2), getRegU32(&y, 2));
            std::exit(1);
        }
    };
    constexpr uint32_t slots = 0x21000, mesh = 0x22000, indices = 0x23000;
    w32(a.data(), kAlloc, 0x500000);
    w32(a.data(), kFree, 0x500004);
    // Do not run the guest's infinite loop for an already consumed triangle.
    // Instead check the exact state at the fallback boundary.
    const auto saved = g_reorder;
    g_reorder = [](uint8_t *, R5900Context *, PS2Runtime *) {};
    for (unsigned kind = 0; kind < 4; ++kind)
    {
        w32(a.data(), mesh, kind == 0 ? PS2_RAM_SIZE - 4 : kind == 1 ? mesh : indices);
        w32(a.data(), mesh + 4, kind == 2 ? 5 : 3);
        std::memset(a.data() + indices, 0xFF, 6);
        b = a;
        R5900Context x{};
        SET_GPR_U32(&x, 29, sp);
        SET_GPR_U32(&x, 4, mesh);
        x.pc = kReorder;
        R5900Context y = x;
        reorderHook(b.data(), &y, runtime);
        if (g_meshCounts.guest != kind + 1 || a != b || std::memcmp(x.r, y.r, sizeof(x.r)) || x.pc != y.pc)
            return 4;
    }
    g_reorder = saved;
    for (unsigned round = 0; round < 1700; ++round)
    {
        R5900Context initial{};
        for (int i = 1; i < 32; ++i) initial.r[i] = _mm_set_epi32(random(), random(), random(), random());
        SET_GPR_U32(&initial, 29, sp);
        SET_GPR_U32(&initial, 31, 0x123450);
        const unsigned count = 2 + random() % 48;
        for (unsigned i = 0; i < count; ++i)
        {
            const uint32_t tri = 0x30000 + i * 20, mat = 0x40000 + i * 128;
            w32(a.data(), slots + i * 4, tri);
            w32(a.data(), tri + 8, round % 7 == 0 ? 0x40000 : random() % 6 ? mat : 0);
            w32(a.data(), mat, random() % 2 ? mat + 16 : 0);
            w32(a.data(), mat + 16, mat + 32);
            a[mat + 7] = random() % 3 ? 255 : 128;
            a[mat + 32 + 35] = uint8_t(random());
            for (unsigned off = 12; off < 20; off += 2)
            {
                const uint16_t key = round % 5 ? random() % 4 : 0;
                std::memcpy(a.data() + tri + off, &key, 2);
            }
        }
        b = a;
        R5900Context x = initial;
        x.pc = kCompare;
        SET_GPR_U32(&x, 4, slots);
        SET_GPR_U32(&x, 5, slots + 4);
        R5900Context y = x;
        g_compare(a.data(), &x, runtime);
        runtime->lookupFunction(kCompare)(b.data(), &y, runtime);
        same(x, y, "compare", round, true);
        x = initial;
        x.pc = 0x5225F8;
        SET_GPR_U32(&x, 4, slots);
        SET_GPR_U32(&x, 5, count);
        SET_GPR_U32(&x, 6, 4);
        SET_GPR_U32(&x, 7, kCompare);
        y = x;
        bind(kCompare, g_compare);
        qsort_0x5225f8(a.data(), &x, runtime);
        bind(kCompare, compareHook);
        const auto before = g_sortCounts.hits;
        qsort_0x5225f8(b.data(), &y, runtime);
        if (before == g_sortCounts.hits) return 2;
        same(x, y, "qsort", round, true);

        const unsigned n = 3 * (1 + random() % 80);
        w32(a.data(), mesh, indices);
        w32(a.data(), mesh + 4, n);
        w32(a.data(), trace, 0);
        w32(a.data(), trace + 4, round % 20 < 2 ? round % 20 + 1 : 0);
        std::memset(a.data() + bitsAddr, 0xA5, 8196);
        for (unsigned i = 0; i < n; ++i)
        {
            uint16_t v = random() % (1 + round % 60);
            if (!i && round % 3 == 0) v = 65535;
            if (!i && round % 3 == 1) v = 65001 + random() % 534;
            std::memcpy(a.data() + indices + 2 * i, &v, 2);
        }
        b = a;
        x = initial;
        x.pc = kReorder;
        SET_GPR_U32(&x, 4, mesh);
        y = x;
        g_reorder(a.data(), &x, runtime);
        runtime->lookupFunction(kReorder)(b.data(), &y, runtime);
        same(x, y, "reorder", round, true);
    }
    logCounters();
    if (g_meshCounts.hits != 1700 || g_sortCounts.guest) return 3;
    std::puts("PASS 1700 compares, 1700 indirect qsorts, 1700 reorders including 85 failures per allocation, 4 guards");
    for (unsigned round = 0; round < 1500; ++round)
    {
        for (uint32_t i = 0x20000u; i < 0x90000u; ++i) a[i] = uint8_t(random());
        const uint32_t count = round % 50 == 0 ? 0u : 1u + random() % 150u, n = 1u + random() % 160u, plugin = 0xB0u, range = 1u + random() % 200u;
        w32(a.data(), gp - 0x45C0u, plugin);
        w32(a.data(), hierarchy + 4u, count);
        w32(a.data(), hierarchy + 0x10u, nodes);
        for (uint32_t i = 0; i < count; ++i) w32(a.data(), nodes + 16u * i, random() % range);
        const auto at = [&](uint32_t i) { return frames + 0x100u * i; };
        // a random tree: every frame hangs below an earlier one, first in its list of children
        for (uint32_t i = 0; i < n; ++i)
        {
            w32(a.data(), at(i) + 0x98u, 0u);
            w32(a.data(), at(i) + 0x9Cu, i == 0 && round % 2 ? at(n) : 0u); // a sibling of the top frame must stay out
            w32(a.data(), at(i) + 0xA0u, round % 3 ? at(0) : at(n + 1u));
            w32(a.data(), at(i) + plugin, random() % range);
            if (i)
            {
                const uint32_t parent = at(round % 5 ? random() % i : i - 1u);
                w32(a.data(), at(i) + 0x9Cu, r32(a.data(), parent + 0x98u));
                w32(a.data(), parent + 0x98u, at(i));
            }
        }
        if (round % 4 == 0) a[at(round % 3 ? 0 : n + 1u) + 3u] &= ~3u;
        const uint32_t other = 0x30000u;
        w32(a.data(), kDirtyList, round % 7 ? kDirtyList : other);
        w32(a.data(), kDirtyList + 4u, round % 7 ? kDirtyList : other);
        w32(a.data(), other, kDirtyList);
        w32(a.data(), other + 4u, kDirtyList);
        b = a;
        R5900Context x{};
        for (int i = 16; i < 24; ++i) SET_GPR_U32(&x, i, random());
        SET_GPR_U32(&x, 4, frames);
        SET_GPR_U32(&x, 5, hierarchy);
        SET_GPR_U32(&x, 28, gp);
        SET_GPR_U32(&x, 29, sp);
        SET_GPR_U32(&x, 31, 0x123450u);
        x.pc = kAttach;
        R5900Context y = x;
        g_attach(a.data(), &x, runtime);
        attachHook(b.data(), &y, runtime);
        same(x, y, "attach", round);
    }
    for (unsigned round = 0; round < 1500; ++round)
    {
        const uint32_t sector = 0x20000u, data = 0x20100u, world = 0x20200u, materials = 0x20300u, triangles = 0x30000u, first = 0x28000u;
        const uint32_t kinds = 1u + random() % 40u, count = round % 40 ? random() % 900u : 0u;
        w32(a.data(), sector + 4u, triangles);
        w32(a.data(), sector + 0x84u, count | random() << 16);
        w32(a.data(), data + 4u, world);
        w32(a.data(), data + 8u, 0x1000u + random() % 60u);
        w32(a.data(), data + 0x10u, 0u);
        w32(a.data(), data + 0x18u, kIsTexture);
        w32(a.data(), world + 0x10u, materials);
        for (uint32_t i = 0; i < kinds; ++i) { w32(a.data(), materials + 4u * i, first + 16u * i); w32(a.data(), first + 16u * i, 0x1000u + random() % 60u); }
        for (uint32_t i = 0; i < count; ++i) { w32(a.data(), triangles + 8u * i, random()); w32(a.data(), triangles + 8u * i + 4u, (random() & 0xFFFFu) | (random() % kinds) << 16); }
        b = a;
        R5900Context x{};
        for (int i = 16; i < 24; ++i) SET_GPR_U32(&x, i, random());
        SET_GPR_U32(&x, 4, sector);
        SET_GPR_U32(&x, 5, data);
        SET_GPR_U32(&x, 28, gp);
        SET_GPR_U32(&x, 29, sp);
        SET_GPR_U32(&x, 31, 0x123450u);
        x.pc = kMipmapSector;
        R5900Context y = x;
        g_mipmap(a.data(), &x, runtime);
        mipmapHook(b.data(), &y, runtime);
        same(x, y, "mipmap", round);
    }
    std::printf("PASS attach native=%llu guest=%llu, sectors skipped=%llu guest=%llu, matching triangles %u\n", g_attached, g_attachGuest,
                g_sectorsSkipped, g_sectorsGuest, g_triangles);
}
