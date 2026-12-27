// Host test: the recompiled ADX_DecodeSte4AsSte (0x53A9B8) against its native replacement on random streams.
// Half of the rounds enter through ADX_DecodeSte4 (0x53AD00), as the game does.
// Build from the repository root, with RECOMP set to the folder of the generated code:
//   g++ -std=gnu++20 -O2 -msse4.1 -w -DPS2X_ENABLE_IOP_RPC_TRACE=0 -DPS2X_HAS_FFMPEG=0 -I ps2xRuntime/include -I $RECOMP \
//     -I ps2xRuntime/src/lib -I ps2xRuntime/src/lib/Kernel -I ps2xIOP/include -include $RECOMP/ADX_DecodeSte4AsSte_0x53a9b8.cpp \
//     -include $RECOMP/ADX_DecodeSte4_0x53ad00.cpp \
//     ps2xRuntime/src/lib/game_overrides/tests/p3fes_native_adx_decode_test.cpp -o adx_test
// Only the decoder's own source is included; the runtime object is never touched, so it is storage without a constructor.
#include "../p3fes_native_adx_decode.cpp"

#include <random>

// The runtime's paths for addresses outside plain RAM. The test must not reach them.
#define SLOW(BITS, TYPE) \
    TYPE ps2SlowLoad##BITS(uint8_t *, R5900Context *, PS2Runtime *, uint32_t) { std::abort(); } \
    void ps2SlowStore##BITS(uint8_t *, R5900Context *, PS2Runtime *, uint32_t, TYPE) { std::abort(); }
SLOW(8, uint8_t)
SLOW(16, uint16_t)
SLOW(32, uint32_t)
SLOW(64, uint64_t)
bool PS2Runtime::eeCheckpointSlow(uint32_t) noexcept { return false; }
bool PS2Runtime::replaceFunction(uint32_t, RecompiledFunction) { std::abort(); }
PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t) { std::abort(); }

void ADX_DecodeSte4AsMono_0x53a5f0(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); }

int main()
{
    using namespace p3fes_native_adx_decode;
    std::mt19937 random(1);
    std::vector<uint8_t> memory(PS2_RAM_SIZE + 64u), before, native;
    alignas(PS2Runtime) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime *runtime = reinterpret_cast<PS2Runtime *>(storage);
    static const int32_t nibbles[16] = {0, 1, 2, 3, 4, 5, 6, 7, -8, -7, -6, -5, -4, -3, -2, -1};
    std::memcpy(&memory[kNibbleTable], nibbles, sizeof(nibbles));
    g_original = &ADX_DecodeSte4AsSte_0x53a9b8;
    g_originalDispatch = &ADX_DecodeSte4_0x53ad00;
    const uint32_t source = 0x100000u, left = 0x200000u, right = 0x300000u, histories = 0x400000u, key = 0x400010u, sp = 0x500000u;
    uint64_t ended = 0u, clipped = 0u;
    for (uint32_t round = 0u; round < 1500u; ++round)
    {
        const uint32_t blocks = random() % 41u;
        const auto put16 = [&](uint32_t at, uint32_t value) { std::memcpy(&memory[at], &value, 2u); };
        for (uint32_t i = 0u; i < 42u * 18u; ++i)
            memory[source + i] = static_cast<uint8_t>(random());
        const uint32_t loud = random() % 3u; // small, normal and full scales
        for (uint32_t i = 0u; i < 42u; ++i)
        {
            const uint32_t scale = random() & (loud == 0u ? 0x3Fu : loud == 1u ? 0x3FFu : 0x7FFFu);
            memory[source + i * 18u] = static_cast<uint8_t>(scale >> 8 | (random() % 400u == 0u ? 0x80u : 0u));
            memory[source + i * 18u + 1u] = static_cast<uint8_t>(scale);
        }
        for (uint32_t i = 0u; i < 4u; ++i)
            put16(histories + i * 2u, random());
        put16(key, random() & 0x7FFFu);
        std::memcpy(&memory[sp], &key, 4u);
        put16(sp + 8u, round % 2u ? 0u : random());
        put16(sp + 16u, round % 2u ? 0u : random());
        R5900Context start{};
        SET_GPR_U32(&start, 4, source);
        SET_GPR_U32(&start, 5, blocks);
        SET_GPR_U32(&start, 6, left);
        SET_GPR_U32(&start, 7, histories);
        SET_GPR_U32(&start, 8, right);
        SET_GPR_U32(&start, 9, histories + 4u);
        SET_GPR_S32(&start, 10, round % 5u == 4u ? static_cast<int16_t>(random()) : 0x1CC7);
        SET_GPR_S32(&start, 11, round % 5u == 4u ? static_cast<int16_t>(random()) : -0x0CD5);
        SET_GPR_U32(&start, 29, sp);
        SET_GPR_U32(&start, 31, 0x123450u);
        const bool dispatch = round % 4u >= 2u;
        start.pc = dispatch ? kDispatch : kDecode;
        before = memory;
        R5900Context a = start, b = start;
        (dispatch ? g_originalDispatch : g_original)(memory.data(), &a, runtime);
        while (a.pc != 0x123450u) // a checkpoint suspended it
            g_original(memory.data(), &a, runtime);
        native.swap(before);
        (dispatch ? dispatchHook : decodeHook)(native.data(), &b, runtime);
        // The guest spills registers below its stack pointer, and 0x53AD00 widens the two s16 stack arguments in place.
        // Everything else must be the same.
        std::memcpy(&native[sp + 8u], &memory[sp + 8u], 12u);
        std::memcpy(&native[sp - 0x70u], &memory[sp - 0x70u], 0x70u);
        if (native != memory || getRegU32(&a, 2) != getRegU32(&b, 2) || a.pc != b.pc || g_fallbacks != 0u)
        {
            uint32_t at = 0u;
            while (at < PS2_RAM_SIZE && native[at] == memory[at])
                ++at;
            std::printf("MISMATCH round %u blocks %u at %08X v0 %u/%u fallbacks %llu\n", round, blocks, at, getRegU32(&a, 2),
                        getRegU32(&b, 2), static_cast<unsigned long long>(g_fallbacks));
            return 1;
        }
        ended += getRegU32(&a, 2) != blocks;
        for (uint32_t i = 0u; i < blocks / 2u * 32u; ++i)
            clipped += std::abs(static_cast<int>(load<int16_t>(memory.data(), left + i * 2u))) >= 32767;
    }
    std::printf("PASS native=%llu ended early=%llu clipped samples=%llu\n", static_cast<unsigned long long>(g_native),
                static_cast<unsigned long long>(ended), static_cast<unsigned long long>(clipped));
}
