// Host test. Build as p3fes_native_frames_test.cpp says. Expected values: the PS2 library's own results, to the last place or one off.
#include "../p3fes_double_math.cpp"
#include <cstdio>
#include <cstdlib>
#include <map>
std::map<uint32_t, PS2Runtime::RecompiledFunction> g_table{{0x52E118u, nullptr}, {0x52E148u, nullptr}, {0x52E038u, nullptr}, {0x52E328u, nullptr}};
bool PS2Runtime::hasFunction(uint32_t pc) const { return g_table.count(pc) != 0u; }
bool PS2Runtime::replaceFunction(uint32_t pc, RecompiledFunction fn) { g_table[pc] = fn; return true; }
#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)
double call(uint32_t pc, double in)
{
    R5900Context c{};
    uint64_t bits;
    std::memcpy(&bits, &in, 8u);
    SET_GPR_U64(&c, 4, bits);
    SET_GPR_U32(&c, 31, 0x1D65B8u);
    c.f[0] = 7.0f;
    c.pc = pc;
    g_table[pc](nullptr, &c, nullptr);
    CHECK(c.pc == 0x1D65B8u && c.f[0] == 7.0f);
    const uint64_t out = GPR_U64(&c, 2);
    std::memcpy(&in, &out, 8u);
    return in;
}
int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    CHECK(p3fes_double_math::install(*reinterpret_cast<PS2Runtime *>(storage)));
    CHECK(call(0x52E118u, -2.5) == 2.5 && call(0x52E118u, 2.5) == 2.5 && call(0x52E118u, -1e-300) == 1e-300);
    CHECK(call(0x52E148u, -2.5) == -3.0 && call(0x52E148u, 2.75) == 2.0);
    CHECK(std::fabs(call(0x52E038u, 1.0) - 0.54030230586813977) < 2e-16 && std::fabs(call(0x52E328u, 1.0) - 0.8414709848078965) < 2e-16);
    std::puts("PASS");
}
