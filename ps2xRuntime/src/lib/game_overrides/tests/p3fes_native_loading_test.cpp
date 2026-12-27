// Host test: allocator, texture and compressed animation loading against generated guest code. Build with
// -include for the generated H_Malloc, DIntr, 50d3f0 and bpTexCreateTmxRaster, flags as in p3fes_native_setup_test.cpp.
#include "../p3fes_native_loading.cpp"
#include "RpHAnimCompressedKeyFrameStreamRead_0x4f8560.cpp"
#include "librwcore_babinary_004c1850_0x4c1850.cpp"
#include "librwcore_babinary_004c18b0_0x4c18b0.cpp"
#include "RwStreamReadInt16_0x4c1910.cpp"
#include "RwStreamRead_0x4c5250.cpp"
#include "memcpy_0x521250.cpp"
#include "librwcore_babinmtx_004c1d10_0x4c1d10.cpp"
#include "librwcore_babinmtx_004c1c50_0x4c1c50.cpp"

#include <random>
#include <vector>

#define SLOW(BITS, TYPE) \
    TYPE ps2SlowLoad##BITS(uint8_t *, R5900Context *, PS2Runtime *, uint32_t) { std::abort(); } \
    void ps2SlowStore##BITS(uint8_t *, R5900Context *, PS2Runtime *, uint32_t, TYPE) { std::abort(); }
SLOW(8, uint8_t)
SLOW(16, uint16_t)
SLOW(32, uint32_t)
SLOW(64, uint64_t)
SLOW(128, __m128i)
// The generated 521250 entry delegates to the runtime libc stub.
void ps2_stubs::memcpy(uint8_t *ram, R5900Context *ctx, PS2Runtime *)
{
    const uint32_t dst = getRegU32(ctx, 4);
    std::memcpy(ram + dst, ram + getRegU32(ctx, 5), getRegU32(ctx, 6));
    SET_GPR_U32(ctx, 2, dst);
    ctx->pc = getRegU32(ctx, 31);
}
constexpr uint32_t kBase = 0x100000u, kEnd = 0x540000u;
const uint32_t g_ps2RecompiledFunctionTableBase = kBase, g_ps2RecompiledFunctionTableEnd = kEnd;
const uint32_t g_ps2RecompiledFunctionTableSlotCount = (kEnd - kBase) / 4u;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[(kEnd - kBase) / 4u]{};
bool PS2Runtime::eeCheckpointSlow(uint32_t) noexcept { return false; }
void PS2Runtime::handleBreak(uint8_t *, R5900Context *) { std::abort(); }
void PS2Runtime::handleTrap(uint8_t *, R5900Context *) { std::abort(); }
bool PS2Runtime::replaceFunction(uint32_t pc, RecompiledFunction fn) { g_ps2RecompiledFunctionTable[(pc - kBase) >> 2] = fn; return true; }
PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t pc) { return g_ps2RecompiledFunctionTable[(pc - kBase) >> 2]; }
bool PS2Runtime::dispatchGuestBranch(uint8_t *ram, R5900Context *ctx, uint32_t target, uint32_t, uint32_t ret, GuestBranchKind, const char *)
{
    auto fn = g_ps2RecompiledFunctionTable[(target - kBase) >> 2];
    if (!fn) { std::printf("no function %X\n", target); std::abort(); }
    ctx->pc = target;
    fn(ram, ctx, this);
    return ctx->pc == ret;
}
struct Stop {}; // the guest's error paths: a full table, no memory
void librtquat_rtquat_004c03d0_0x4c03d0(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); }
void librtquat_rtquat_004c06b0_0x4c06b0(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); }
static void stop(uint8_t *, R5900Context *, PS2Runtime *) { throw Stop{}; }
void printf_0x5225a8(uint8_t *, R5900Context *, PS2Runtime *) { throw Stop{}; }
void K_Assert_0x19d3f0(uint8_t *, R5900Context *, PS2Runtime *) { throw Stop{}; }
void kwlnTaskPrintTrees_0x1948b0(uint8_t *, R5900Context *, PS2Runtime *) { throw Stop{}; }

// The raster functions: every call and its arguments go to a trace in guest RAM, a lock answers with the address in `trace`.
constexpr uint32_t trace = 0xA0000u;
static void raster(uint8_t *ram, R5900Context *ctx, PS2Runtime *)
{
    using namespace p3fes_native_loading;
    const uint32_t n = r32(ram, trace);
    w32(ram, trace, n + 1u);
    const uint32_t at = trace + 64u + 32u * n;
    w32(ram, at, ctx->pc);
    w32(ram, at + 4u, getRegU32(ctx, 4));
    w32(ram, at + 8u, getRegU32(ctx, 31));
    if (ctx->pc == kCreate || ctx->pc == kLock || ctx->pc == kLockPalette) w32(ram, at + 12u, getRegU32(ctx, 5));
    if (ctx->pc == kCreate || ctx->pc == kLock) w32(ram, at + 16u, getRegU32(ctx, 6));
    if (ctx->pc == kCreate) w32(ram, at + 20u, getRegU32(ctx, 7));
    SET_GPR_U32(ctx, 2, ctx->pc == kCreate ? 0x123450u : ctx->pc == kLockPalette ? r32(ram, trace + 4u) : ctx->pc == kLock ? r32(ram, trace + 8u) : 0x77u);
    ctx->pc = getRegU32(ctx, 31);
}
void RwRasterCreate_0x4ce0f0(uint8_t *a, R5900Context *b, PS2Runtime *c) { raster(a, b, c); }
void RwRasterLockPalette_0x4cdf30(uint8_t *a, R5900Context *b, PS2Runtime *c) { raster(a, b, c); }
void RwRasterUnlockPalette_0x4cde40(uint8_t *a, R5900Context *b, PS2Runtime *c) { raster(a, b, c); }
void RwRasterLock_0x4ce200(uint8_t *a, R5900Context *b, PS2Runtime *c) { raster(a, b, c); }
void RwRasterUnlock_0x4cde00(uint8_t *a, R5900Context *b, PS2Runtime *c) { raster(a, b, c); }

int main()
{
    using namespace p3fes_native_loading;
    auto bind = [](uint32_t a, PS2Runtime::RecompiledFunction fn) { g_ps2RecompiledFunctionTable[(a - kBase) / 4u] = fn; };
    bind(kMalloc, H_Malloc_0x191af0);
    bind(kKeyRead, RpHAnimCompressedKeyFrameStreamRead_0x4f8560);
    bind(0x4c1850, librwcore_babinary_004c1850_0x4c1850);
    bind(0x4c18b0, librwcore_babinary_004c18b0_0x4c18b0);
    bind(0x4c1910, RwStreamReadInt16_0x4c1910);
    bind(0x4c5250, RwStreamRead_0x4c5250);
    bind(0x521250, memcpy_0x521250);
    bind(0x4c1d10, librwcore_babinmtx_004c1d10_0x4c1d10);
    bind(0x4c1c50, librwcore_babinmtx_004c1c50_0x4c1c50);
    bind(kTmxRaster, bpTexCreateTmxRaster_0x21ec40);
    bind(0x50D3A0, DIntr_0x50d3a0);
    bind(0x50D3F0, libkernl_diei_0050d3f0_0x50d3f0);
    for (uint32_t a : {0x5225A8u, 0x19D3F0u, 0x1948B0u}) bind(a, stop);
    for (uint32_t a : {kCreate, kLockPalette, kUnlockPalette, kLock, kUnlock}) bind(a, raster);
    alignas(PS2Runtime) static uint8_t storage[sizeof(PS2Runtime)];
    auto *runtime = reinterpret_cast<PS2Runtime *>(storage);
    if (!install(*runtime)) return 1;
    std::mt19937 random(5);
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    const uint32_t gp = 0x7D2CF0u, sp = 0x1F00000u, table = 0x900000u;
    unsigned stops = 0, compared = 0;
    const auto run = [&](uint32_t entry, PS2Runtime::RecompiledFunction guest, PS2Runtime::RecompiledFunction native, uint32_t arg, const char *what,
                         unsigned round) {
        R5900Context x{};
        for (unsigned i = 1; i < 32; ++i) x.r[i] = _mm_set_epi32(int(random()), int(random()), 0, int(random() & 0x1FFFFFFu));
        SET_GPR_U32(&x, 4, arg);
        if (entry == kKeyRead) SET_GPR_U32(&x, 5, 0x21000);
        SET_GPR_U32(&x, 28, gp);
        SET_GPR_U32(&x, 29, sp);
        SET_GPR_U32(&x, 31, 0x222220u);
        x.pc = entry;
        x.cop0_status = 0x10001u; // interrupts on
        R5900Context y = x;
        b = a;
        bool stopA = false, stopB = false;
        try { guest(a.data(), &x, runtime); } catch (const Stop &) { stopA = true; }
        try { native(b.data(), &y, runtime); } catch (const Stop &) { stopB = true; }
        std::copy(a.begin() + sp - 0x1000, a.begin() + sp, b.begin() + sp - 0x1000); // below the stack pointer
        if (stopA != stopB || (!stopA && (a != b || x.pc != y.pc || GPR_U64(&x, 2) != GPR_U64(&y, 2) || x.cop0_status != y.cop0_status ||
                                          std::memcmp(x.r + 16, y.r + 16, 128) || std::memcmp(x.r + 28, y.r + 28, 64))))
        {
            std::printf("MISMATCH %s round %u stop %d/%d at %zX v0 %X/%X pc %X/%X\n", what, round, stopA, stopB,
                        size_t(std::mismatch(a.begin(), a.end(), b.begin()).first - a.begin()), getRegU32(&x, 2), getRegU32(&y, 2), x.pc, y.pc);
            std::exit(1);
        }
        stops += stopA;
        ++compared;
        return getRegU32(&x, 2);
    };
    for (unsigned round = 0; round < 1500; ++round)
    {
        const uint32_t count = 1u + random() % (round % 3 ? 60u : 700u), first = table + 8u * count;
        w32(a.data(), gp - 0x4CA4u, table);
        w32(a.data(), gp - 0x4CACu, count);
        // Blocks behind each other with gaps, some overlapping or unaligned, in random slots.
        std::vector<uint32_t> slots(count);
        for (uint32_t i = 0; i < count; ++i) slots[i] = i, w32(a.data(), table + 8u * i, random() & 0xFFFFF0u), w32(a.data(), table + 8u * i + 4u, 0u);
        if (round % 4) std::shuffle(slots.begin(), slots.end(), random);
        uint32_t at = first + (random() % 3 ? 0u : 16u * (random() % 40u));
        const uint32_t used = round % 50 == 7 ? count : random() % (count + 1u);
        for (uint32_t i = 0; i < used; ++i)
        {
            uint32_t bytes = 16u * (1u + random() % 200u);
            if (round % 10 == 3) bytes += random() % 16u;
            w32(a.data(), table + 8u * slots[i], at);
            w32(a.data(), table + 8u * slots[i] + 4u, bytes);
            at += round % 10 == 4 && random() % 4 == 0 ? bytes / 2u : bytes;
            if (random() % 3 == 0) at += 16u * (random() % 60u);
        }
        w32(a.data(), gp - 0x4CA8u, random() % 6 ? 0x1E00000u : at + random() % 4096u);
        for (unsigned k = 0; k < 2; ++k)
            run(kMalloc, H_Malloc_0x191af0, &mallocHook, round % 97 == 5 ? 0u : 1u + random() % (random() % 4 ? 3000u : 200000u), "malloc", round);
    }
    const auto mallocs = g_mallocs, mallocStops = (unsigned long long)stops;
    for (unsigned round = 0; round < 1000; ++round)
    {
        const uint32_t header = 0xA00000u + 16u * (random() % 1000u);
        for (uint32_t i = 0; i < 0x40000u; i += 4u) w32(a.data(), header + i, uint32_t(random()));
        const uint8_t kinds[] = {0x2C, 0x24, 0x14, 0x1B, 0x13, 1, 0, 0x13, 0x14, 0x0A, 2, 0x55};
        const uint32_t width = round % 40 == 3 ? 0u : 1u + random() % 128u, height = round % 40 == 4 ? 0u : 1u + random() % 128u;
        a[header + 0x10u] = uint8_t(random() % 3u);
        a[header + 0x12u] = uint8_t(width); a[header + 0x13u] = 0;
        a[header + 0x14u] = uint8_t(height); a[header + 0x15u] = 0;
        a[header + 0x16u] = kinds[random() % (round % 9 ? 9u : 12u)];
        std::memset(a.data() + trace, 0, 512u);
        w32(a.data(), trace + 4u, round % 30 == 9 ? header + 0x44u : 0xC00000u);                     // palette, sometimes over the source
        w32(a.data(), trace + 8u, round % 30 == 11 ? header + 0x48u : 0xD00000u + 4u * (random() % 64u)); // pixels
        run(kTmxRaster, bpTexCreateTmxRaster_0x21ec40, &tmxHook, header, "texture", round);
    }
    constexpr uint32_t stream = 0x20000, anim = 0x21000, keys = 0x30000, tail = 0x50000, data = 0x60000;
    for (unsigned i = 0; i < 1320; ++i)
    {
        const uint32_t n = i % 51 ? random() % 256 : 0, pos = random() % 64, bytes = 22 * n + 24;
        const uint32_t available = i < 1200 ? bytes + (i % 2 ? random() % 32 : 0) : random() % bytes;
        w32(a.data(), stream, 3);
        w32(a.data(), stream + 12, pos);
        w32(a.data(), stream + 16, pos + available);
        w32(a.data(), stream + 20, data);
        w32(a.data(), anim + 4, n);
        w32(a.data(), anim + 16, keys);
        w32(a.data(), anim + 20, tail);
        w32(a.data(), gp - 0x4420, 0);
        w32(a.data(), 0x960070, 0);
        w32(a.data(), 0x960074, 0x80000000);
        for (uint32_t j = 0; j < bytes; ++j) a[data + pos + j] = uint8_t(random());
        for (uint32_t j = 0; j < 24 * n; ++j) a[keys + j] = uint8_t(random());
        run(kKeyRead, g_keyRead, runtime->lookupFunction(kKeyRead), stream, "keyframe", i);
    }
    if (g_reads != 1200 || g_short != 120 || g_readGuest != 120) return 2;
    // Trap at guest entry, before it can modify either RAM or the CPU context.
    auto original = g_keyRead;
    g_keyRead = stop;
    for (unsigned i = 0; i < 9; ++i)
    {
        w32(a.data(), stream, i < 3 ? (i == 2 ? 4 : i + 1) : 3);
        w32(a.data(), stream + 12, i == 3 ? 1001 : 0);
        w32(a.data(), stream + 16, i == 4 ? 45 : 1000);
        w32(a.data(), anim + 4, i == 5 ? ~0u : 1);
        w32(a.data(), anim + 16, i == 6 ? data : i == 7 ? tail : PS2_RAM_SIZE - 4);
        if (i < 6) w32(a.data(), anim + 16, keys);
        R5900Context x{};
        x.pc = kKeyRead;
        SET_GPR_U32(&x, 4, stream);
        SET_GPR_U32(&x, 5, anim);
        SET_GPR_U32(&x, 29, sp);
        auto y = x;
        b = a;
        try { keyHook(b.data(), &y, runtime); return 3; } catch (const Stop &) {}
        if (a != b || std::memcmp(&x, &y, sizeof x)) return 4;
    }
    g_keyRead = original;
    std::puts("PASS 1200 complete, 120 truncated, 9 unchanged fallback probes");
    logCounters();
    std::printf("PASS %u comparisons, %u error paths (%llu in malloc), native mallocs %llu\n", compared, stops, mallocStops, mallocs);
}
