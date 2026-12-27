#pragma once

// The PS2 cuts results off instead of rounding them, and the game counts on it: with "nearest" a fighter who attacks someone
// exactly in front of him turns by 360 - 360 = 0 degrees for ever and the fight stands still.

#include <cfenv>
#include <cstdint>

namespace ps2_game_rounding
{
inline bool g_cutOff = false; // what the game thread wants
inline uint32_t g_lost = 0u;  // how often something had put it back (Vita3K does)

// For the game thread, at the start of every part of its work.
inline void keep()
{
#if defined(__arm__)
    // Asks a sum and not the register: in Vita3K every system call turns the rounding over and leaves the register alone.
    volatile float one = 1.0f, bit = 8.940697e-8f; // 3/4 of the last digit of 1
    if ((one + bit == 1.0f) == g_cutOff)
        return;
    uint32_t fpscr = 0u;
    __asm__ volatile("vmrs %0, fpscr" : "=r"(fpscr));
    fpscr = (fpscr & ~(3u << 22u)) | (g_cutOff ? 3u << 22u : 0u);
    __asm__ volatile("vmsr fpscr, %0" : : "r"(fpscr));
    ++g_lost;
#else
    const int wanted = g_cutOff ? FE_TOWARDZERO : FE_TONEAREST;
    if (std::fegetround() != wanted && std::fesetround(wanted) == 0)
        ++g_lost;
#endif
}
}
