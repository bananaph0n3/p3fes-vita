#pragma once
// Shared by tests that compare native code with generated code: the function table, functions around it that write down how they
// were called, and calls that have to wait. Include after the module and the generated files.
#include <chrono>
#include <map>
#include <random>
#include <vector>

const uint32_t g_ps2RecompiledFunctionTableBase = 0x100000;
const uint32_t g_ps2RecompiledFunctionTableEnd = 0x540000;
const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0x440000 / 4;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[g_ps2RecompiledFunctionTableSlotCount]{};
#define SLOW(BITS, TYPE) \
    TYPE ps2SlowLoad##BITS(uint8_t *, R5900Context *c, PS2Runtime *, uint32_t a) { std::printf("load %X at %X\n", a, c->pc); std::exit(1); } \
    void ps2SlowStore##BITS(uint8_t *, R5900Context *c, PS2Runtime *, uint32_t a, TYPE) { std::printf("store %X at %X\n", a, c->pc); std::exit(1); }
SLOW(8, uint8_t)
SLOW(16, uint16_t)
SLOW(32, uint32_t)
SLOW(64, uint64_t)
SLOW(128, __m128i)
bool PS2Runtime::eeCheckpointSlow(uint32_t) noexcept { return false; }
void PS2Runtime::handleBreak(uint8_t *, R5900Context *) { std::abort(); }
bool PS2Runtime::isStopRequested() const { return false; }
bool PS2Runtime::hasFunction(uint32_t pc) const { return pc >= 0x100000 && pc < 0x540000 && g_ps2RecompiledFunctionTable[(pc - 0x100000) / 4]; }
PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t pc) { return hasFunction(pc) ? g_ps2RecompiledFunctionTable[(pc - 0x100000) / 4] : nullptr; }
bool PS2Runtime::replaceFunction(uint32_t pc, RecompiledFunction fn) { g_ps2RecompiledFunctionTable[(pc - 0x100000) / 4] = fn; return true; }
bool PS2Runtime::dispatchGuestBranch(uint8_t *ram, R5900Context *c, uint32_t target, uint32_t, uint32_t ret, GuestBranchKind, const char *)
{
    c->pc = target;
    lookupFunction(target)(ram, c, this);
    return c->pc == ret;
}

int g_round = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d round %d: %s\n", __LINE__, g_round, #x); std::exit(1); } } while (0)
constexpr uint32_t kTestGp = 0x7D2CF0u, kWait = 0x200000u, kReturn = 0x123450u, kStackTop = 0x1F00000u;
std::vector<uint32_t> g_log;
std::map<uint32_t, PS2Runtime::RecompiledFunction> g_code; // generated code by address, to go on after a wait
bool g_waits = false, g_quiet = false;
uint32_t g_waitingFor = 0u, g_waited = 0u, g_count = 0u;

uint32_t at32(const uint8_t *ram, uint32_t a) { uint32_t v; std::memcpy(&v, ram + a, 4u); return v; }
void set32(uint8_t *ram, uint32_t a, uint32_t v) { std::memcpy(ram + a, &v, 4u); }
void setReal(uint8_t *ram, uint32_t a, float v) { std::memcpy(ram + a, &v, 4u); }
PS2Runtime::RecompiledFunction &slot(uint32_t pc) { return g_ps2RecompiledFunctionTable[(pc - 0x100000) / 4]; }

// Returns to the caller with v0, sometimes as a guest function that has to wait first
void back(R5900Context *c, uint32_t v0)
{
    for (int r : {3, 4, 5, 6, 7, 8, 9, 10})
        SET_GPR_U32(c, r, 0xDEAD0000u + r);
    for (int f = 0; f < 20; ++f)
        c->f[f] = 77.0f;
    SET_GPR_U32(c, 2, v0);
    if (g_waits && ++g_count % 17u == 0u)
    {
        g_waitingFor = getRegU32(c, 31);
        c->pc = kWait;
        return;
    }
    c->pc = getRegU32(c, 31);
}
void note(R5900Context *c, uint32_t who, int words, int reals)
{
    if (g_quiet)
        return;
    g_log.push_back(who);
    for (int i = 0; i < words; ++i)
        g_log.push_back(getRegU32(c, 4 + i));
    for (int i = 0; i < reals; ++i)
        g_log.push_back(ps2FloatBits(c->f[12 + i]));
}
void noteMemory(const uint8_t *ram, uint32_t from, uint32_t to)
{
    if (g_quiet)
        return;
    uint32_t sum = 0u;
    for (uint32_t a = from; a < to; a += 4u)
        sum = (sum ^ at32(ram, a)) * 0x9E3779B1u + 1u;
    g_log.push_back(sum);
}
void runToEnd(uint8_t *ram, R5900Context &c, PS2Runtime *runtime, PS2Runtime::RecompiledFunction first)
{
    g_log.clear();
    first(ram, &c, runtime);
    while (c.pc != kReturn)
    {
        if (c.pc == kWait) // what it waited for is there: back into the middle of the guest functions
        {
            ++g_waited;
            c.pc = g_waitingFor;
            continue;
        }
        const auto code = std::prev(g_code.upper_bound(c.pc));
        if (c.pc == code->first)
            std::printf("restart at %X\n", c.pc), std::exit(1);
        code->second(ram, &c, runtime);
    }
}
bool sameLog(const std::vector<uint32_t> &guest, const std::vector<uint32_t> &native)
{
    for (size_t i = 0; i < std::max(guest.size(), native.size()); ++i)
        if (i >= guest.size() || i >= native.size() || guest[i] != native[i])
        {
            for (size_t j = i > 8 ? i - 8 : 0; j < i + 8; ++j)
                std::printf("%zu: %X native %X\n", j, j < guest.size() ? guest[j] : 0u, j < native.size() ? native[j] : 0u);
            return false;
        }
    return true;
}
// Everything but the stack below sp
bool sameMemory(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, uint32_t from, uint32_t to, uint32_t sp)
{
    for (uint32_t i = from; i < to; i += 4u)
        if (at32(a.data(), i) != at32(b.data(), i) && (i < sp - 0x1000u || i >= sp))
        {
            std::printf("%X: %08X native %08X\n", i, at32(a.data(), i), at32(b.data(), i));
            return false;
        }
    return true;
}
bool sameSaved(const R5900Context &x, const R5900Context &y)
{
    for (int r = 16; r < 32; ++r)
        if ((r < 24 || r > 27) && std::memcmp(&x.r[r], &y.r[r], 16u) != 0) // 24 to 27 belong to nobody
            return std::printf("register %d\n", r), false;
    for (int f = 20; f < 32; ++f)
        if (std::memcmp(&x.f[f], &y.f[f], 4u) != 0)
            return std::printf("float %d\n", f), false;
    return true;
}
struct Dice
{
    std::mt19937 rng;
    explicit Dice(unsigned seed) : rng(seed) {}
    uint32_t any() { return static_cast<uint32_t>(rng()); }
    uint32_t pick(uint32_t n) { return static_cast<uint32_t>(rng() % n); }
    float between(float a, float b) { return a + (b - a) * static_cast<float>(rng() % 100000u) / 100000.0f; }
    R5900Context context(uint32_t entry, std::initializer_list<uint32_t> arguments)
    {
        R5900Context c{};
        for (int r = 1; r < 32; ++r)
            c.r[r] = _mm_set_epi32(rng(), rng(), rng(), rng());
        for (int f = 0; f < 32; ++f)
            c.f[f] = between(-100.0f, 100.0f);
        c.vu0_vf[0] = _mm_set_ps(1.0f, 0.0f, 0.0f, 0.0f);
        SET_GPR_U32(&c, 28, kTestGp);
        SET_GPR_U32(&c, 29, kStackTop - 16u * pick(8));
        SET_GPR_U32(&c, 31, kReturn);
        int r = 4;
        for (const uint32_t v : arguments)
        {
            SET_GPR_U32(&c, r, v);
            ++r;
        }
        c.pc = entry;
        return c;
    }
};
