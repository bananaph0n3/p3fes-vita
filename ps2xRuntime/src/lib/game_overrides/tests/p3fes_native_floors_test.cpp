// Host test of p3fes_native_floors.cpp against the generated code: whole floor plans with the game's own block tables, random dice and
// limits. All memory but the stack must be the same, the dice included. The tables come from the user's own executable:
// P3FES_ELF=<path of SLUS_216.21>. Build with the generated directory on the include path (ht.sh, at.sh).
#include "K_Field_Get_0x1b9120.cpp"
#include "RpRandom_0x488f30.cpp"
#include "k_field_001bab60_0x1bab60.cpp"
#include "k_dungeon_001bb090_0x1bb090.cpp"
#include "k_dungeon_001bc630_0x1bc630.cpp"
#include "k_dungeon_001bcac0_0x1bcac0.cpp"
#include "k_dungeon_001bd450_0x1bd450.cpp"
#include "K_Assert_0x19d3f0.cpp"
#include "datGetScenarioMode_0x17d800.cpp"

#include "../p3fes_native_floors.cpp"
#include "p3fes_guest_test.h"

using namespace p3fes_native_floors;

void memset_0x521408(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    std::memset(ram + getRegU32(c, 4), static_cast<int>(getRegU32(c, 5)), getRegU32(c, 6));
    SET_GPR_U32(c, 2, getRegU32(c, 4));
    c->pc = getRegU32(c, 31);
}

int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    g_code = {{0x1B9120u, &K_Field_Get_0x1b9120}, {0x488F30u, &RpRandom_0x488f30}, {0x1BAB60u, &k_field_001bab60_0x1bab60}, {0x1BB090u, &k_dungeon_001bb090_0x1bb090},
              {0x1BC630u, &k_dungeon_001bc630_0x1bc630}, {0x1BCAC0u, &k_dungeon_001bcac0_0x1bcac0}, {0x1BD450u, &k_dungeon_001bd450_0x1bd450},
              {0x19D3F0u, &K_Assert_0x19d3f0}, {0x17D800u, &datGetScenarioMode_0x17d800}, {0x521408u, &memset_0x521408}};
    for (const auto &[address, code] : g_code)
        slot(address) = code;
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    uint8_t *ram = a.data();
    const char *path = std::getenv("P3FES_ELF");
    FILE *file = path ? std::fopen(path, "rb") : nullptr;
    if (!file)
        return std::printf("P3FES_ELF is not set or cannot be read; not run\n"), 2;
    std::vector<uint8_t> elf(16u << 20u);
    elf.resize(std::fread(elf.data(), 1u, elf.size(), file));
    std::fclose(file);
    uint16_t parts;
    std::memcpy(&parts, elf.data() + 44u, 2u);
    for (uint32_t i = 0; i < parts; ++i)
    {
        const uint32_t header = at32(elf.data(), 28u) + 32u * i, from = at32(elf.data(), header + 4u), to = at32(elf.data(), header + 8u), size = at32(elf.data(), header + 16u);
        if (at32(elf.data(), header) == 1u && to < PS2_RAM_SIZE && size <= PS2_RAM_SIZE - to && from + size <= elf.size())
            std::memcpy(ram + to, elf.data() + from, size);
    }
    b = a;
    Dice dice(20);
    constexpr uint32_t gp = kTestGp, kDice = 0x500000u, kOffset = 0x100u;
    g_original = &k_dungeon_001bd450_0x1bd450;
    double took[2] = {}, longest[2] = {};
    unsigned rooms = 0u;
    const int rounds = std::getenv("ROUNDS") ? std::atoi(std::getenv("ROUNDS")) : 400;
    for (g_round = 0; g_round < rounds; ++g_round)
    {
        for (uint32_t i = 0; i < 0x1100u; i += 4u)
            set32(ram, 0x869F60u + i, dice.any());
        const uint32_t least = dice.pick(25);
        ram[0x869F60u + 0x42u] = static_cast<uint8_t>(least);
        ram[0x869F60u + 0x43u] = static_cast<uint8_t>(60u + dice.pick(100));
        // the dice: a ring of words and two places in it
        const uint32_t words = 55u, state = 0x960070u + kOffset, first = dice.pick(words);
        for (uint32_t i = 0; i < words; ++i)
            set32(ram, kDice + 4u * i, dice.any());
        set32(ram, gp - 0x4578u, kOffset);
        set32(ram, state, kDice);
        set32(ram, state + 4u, kDice + 4u * first);
        set32(ram, state + 8u, kDice + 4u * ((first + 24u) % words));
        set32(ram, state + 12u, kDice + 4u * words);
        set32(ram, gp - 0x4D4Cu, dice.pick(2));
        for (uint32_t word : {0x4A8Cu, 0x4A90u, 0x4A94u})
            set32(ram, gp - word, dice.any());
        std::memcpy(b.data() + 0x869000u, ram + 0x869000u, 0x3000u);
        std::memcpy(b.data() + kDice, ram + kDice, 0x1000u);
        std::memcpy(b.data() + 0x960000u, ram + 0x960000u, 0x1000u);
        std::memcpy(b.data() + gp - 0x8000u, ram + gp - 0x8000u, 0x8000u);
        std::memcpy(b.data() + kStackTop - 0x40000u, ram + kStackTop - 0x40000u, 0x40000u);
        const R5900Context start = dice.context(kMakeFloor, {1u + dice.pick(8), 1u}); // theme 0 has no blocks to choose from
        R5900Context x = start, y = start;
        const auto t0 = std::chrono::steady_clock::now();
        runToEnd(ram, x, &runtime, &k_dungeon_001bd450_0x1bd450);
        const auto t1 = std::chrono::steady_clock::now();
        makeFloorHook(b.data(), &y, &runtime);
        const auto t2 = std::chrono::steady_clock::now();
        const double ms[2] = {std::chrono::duration<double, std::milli>(t1 - t0).count(), std::chrono::duration<double, std::milli>(t2 - t1).count()};
        for (int i = 0; i < 2; ++i)
        {
            took[i] += ms[i];
            longest[i] = std::max(longest[i], ms[i]);
        }
        CHECK(y.pc == kReturn && sameSaved(x, y));
        // the function calls itself: up to 0x170 bytes of stack for each block of the plan
        const uint32_t sp = getRegU32(&start, 29);
        CHECK(sameMemory(a, b, 0u, sp - 0x20000u, 0u) && sameMemory(a, b, sp, PS2_RAM_SIZE, 0u));
        for (uint32_t i = 0; i < 0x100u; ++i)
            rooms += ram[0x869F60u + 0x48u + 16u * i] == 1u;
    }
    std::printf("PASS: %d plans the same, %.1f cells with a room each; guest %.2f ms each (longest %.1f), native %.2f (longest %.1f) on this machine\n", rounds, double(rooms) / rounds,
                took[0] / rounds, longest[0], took[1] / rounds, longest[1]);
}
