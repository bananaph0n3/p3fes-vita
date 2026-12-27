// Host test of p3fes_native_streams.cpp against the generated code: random reads from streams in memory and in the game's file cache,
// past the end too. Same answers, same place in the stream, same memory.
#include "ChunkIsComplex_0x4c12d0.cpp"
#include "RwStreamFindChunk_0x4c1600.cpp"
#include "RwStreamReadInt16_0x4c1910.cpp"
#include "RwStreamRead_0x4c5250.cpp"
#include "RwStreamSkip_0x4c5620.cpp"
#include "h_cdvd_00101810_0x101810.cpp"
#include "h_cdvd_001018c0_0x1018c0.cpp"
#include "librwcore_babinary_004c1450_0x4c1450.cpp"
#include "librwcore_babinary_004c18b0_0x4c18b0.cpp"
#include "../p3fes_native_streams.cpp"
#include "p3fes_guest_test.h"
using namespace p3fes_native_streams;
void memcpy_0x521250(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    std::memcpy(ram + getRegU32(c, 4), ram + getRegU32(c, 5), getRegU32(c, 6));
    back(c, getRegU32(c, 4));
}
#define ERROR(name, id) void name(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, id, 1, 0); back(c, 0u); }
void librtquat_rtquat_004c03d0_0x4c03d0(uint8_t *ram, R5900Context *c, PS2Runtime *runtime) // RwFread for files of the cache
{
    const uint32_t file = getRegU32(c, 7), to = getRegU32(c, 4), size = getRegU32(c, 5) * getRegU32(c, 6);
    SET_GPR_U32(c, 4, file); SET_GPR_U32(c, 5, to); SET_GPR_U32(c, 6, size);
    h_cdvd_00101810_0x101810(ram, c, runtime);
}
ERROR(librtquat_rtquat_004c0470_0x4c0470, 2u)
ERROR(librtquat_rtquat_004c06b0_0x4c06b0, 3u)
ERROR(librwcore_babinmtx_004c1c50_0x4c1c50, 4u)
ERROR(librwcore_babinmtx_004c1d10_0x4c1d10, 5u)
int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    g_code = {{0x4C12D0u, &ChunkIsComplex_0x4c12d0}, {0x4C1600u, &RwStreamFindChunk_0x4c1600}, {0x4C1910u, &RwStreamReadInt16_0x4c1910}, {0x4C5250u, &RwStreamRead_0x4c5250},
              {0x4C5620u, &RwStreamSkip_0x4c5620}, {0x101810u, &h_cdvd_00101810_0x101810}, {0x1018C0u, &h_cdvd_001018c0_0x1018c0},
              {0x4C1450u, &librwcore_babinary_004c1450_0x4c1450}, {0x4C18B0u, &librwcore_babinary_004c18b0_0x4c18b0}};
    for (const auto &[address, code] : g_code)
        slot(address) = code;
    slot(0x521250) = &memcpy_0x521250; slot(0x4C03D0) = &librtquat_rtquat_004c03d0_0x4c03d0; slot(0x4C0470) = &librtquat_rtquat_004c0470_0x4c0470;
    slot(0x4C06B0) = &librtquat_rtquat_004c06b0_0x4c06b0; slot(0x4C1C50) = &librwcore_babinmtx_004c1c50_0x4c1c50; slot(0x4C1D10) = &librwcore_babinmtx_004c1d10_0x4c1d10;
    g_read = &RwStreamRead_0x4c5250; g_readInts = &RwStreamReadInt16_0x4c1910; g_readReals = &librwcore_babinary_004c18b0_0x4c18b0;
    g_head = &librwcore_babinary_004c1450_0x4c1450; g_find = &RwStreamFindChunk_0x4c1600;
    const struct { uint32_t address; PS2Runtime::RecompiledFunction guest, native; } kAll[] = {
        {0x4C5250u, g_read, &readHook}, {0x4C1910u, g_readInts, &numbersHook<kReadInts, &g_readInts>}, {0x4C18B0u, g_readReals, &numbersHook<kReadReals, &g_readReals>},
        {0x4C1450u, g_head, &headHook}, {0x4C1600u, g_find, &findHook}};
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    Dice dice(5);
    constexpr uint32_t stream = 0x600000u, file = 0x601000u, data = 0x610000u, to = 0x620000u;
    for (g_round = 0; g_round < 6000; ++g_round)
    {
        uint8_t *ram = a.data();
        const uint32_t size = 4u * dice.pick(60), kind = 2u + dice.pick(3);
        for (uint32_t i = 0; i < 0x200u; i += 4u) set32(ram, data + i, dice.any()), set32(ram, to + i, dice.any());
        const uint32_t chunk = dice.pick(40), version = dice.pick(3) == 0 ? 0x310u + dice.pick(0x70) : 0x1C020000u + (dice.pick(2) << 26u) + dice.pick(8) * 0x10001u;
        for (uint32_t i = 0; i < size; i += 12u) if (dice.pick(2)) set32(ram, data + i, chunk), set32(ram, data + i + 4u, 12u * dice.pick(3)), set32(ram, data + i + 8u, version);
        const uint32_t at = 12u * dice.pick(size / 12u + 2u);
        const auto &which = kAll[dice.pick(5)];
        const bool endless = which.address != 0x4C1600u && dice.pick(6) == 0; // looking for a chunk would run out of the memory
        set32(ram, stream, kind);
        if (kind == 3u) set32(ram, stream + 0xCu, at), set32(ram, stream + 0x10u, endless ? 0x7FFFFFFFu : size), set32(ram, stream + 0x14u, data);
        else if (kind == 2u) set32(ram, stream + 0xCu, file), set32(ram, file + 0x50u, 0x602000u), set32(ram, 0x602030u, 0x101810u), set32(ram, file + 0xF8u, data), set32(ram, file + 0xFCu, size), set32(ram, file + 0x100u, at);
        else set32(ram, stream + 0x10u, 0x101810u), set32(ram, stream + 0x18u, 0x4C06B0u), set32(ram, stream + 0x1Cu, file), set32(ram, file + 0xF8u, data), set32(ram, file + 0xFCu, size), set32(ram, file + 0x100u, at);
        b = a;
        const uint32_t place = to + 0x100u;
        const auto maybe = [&](uint32_t n) { return dice.pick(4) ? place + 4u * n : 0u; };
        R5900Context x = which.address == 0x4C1450u ? dice.context(which.address, {stream, maybe(0), maybe(1), maybe(2), maybe(3)})
                       : which.address == 0x4C1600u ? dice.context(which.address, {stream, chunk, maybe(0), maybe(1)})
                                                    : dice.context(which.address, {stream, to, dice.pick(5) ? 4u * dice.pick(12) : dice.pick(50)});
        R5900Context y = x;
        runToEnd(ram, x, &runtime, which.guest);
        const auto log = g_log;
        runToEnd(b.data(), y, &runtime, which.native);
        CHECK(sameLog(log, g_log));
        CHECK(sameSaved(x, y));
        CHECK(getRegU32(&x, 2) == getRegU32(&y, 2));
        CHECK(sameMemory(a, b, stream, to + 0x1000u, 0u));
    }
    std::printf("PASS: 6000 calls the same, %llu native, %llu left to the guest\n", g_native, g_guest);
}
