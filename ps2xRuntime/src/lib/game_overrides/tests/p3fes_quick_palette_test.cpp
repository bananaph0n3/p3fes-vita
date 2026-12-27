// Host test: quickFramePalette against the calculation it stands in for (framePaletteEntry and allNormalOrZeroXyz), with ordinary,
// huge, tiny and broken numbers. Build as p3fes_native_frames_test.cpp says.
#include "../p3fes_skin_palette_math.h"

#include <cfenv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using namespace p3fes_skin_palette_math;

int main(int argc, char **argv)
{
    constexpr std::uint32_t size = 0x200000u, nodes = 0x1000u, binds = 0x2004u, frames = 0x10000u, worlds = 0x8000u;
    std::vector<std::uint8_t> store(size + 64u);
    std::uint8_t *ram = store.data();
    std::mt19937 rng(48);
    const auto pick = [&](std::uint32_t n) { return static_cast<std::uint32_t>(rng() % n); };
    const auto put = [&](std::uint32_t a, auto v) { std::memcpy(ram + a, &v, 4u); };
    const auto number = [&](bool odd) {
        if (odd && pick(150) == 0u)
        {
            const float strange[8] = {0.0f, -0.0f, 1.0e-39f, 3.0e20f, -2.0e38f, 1.0e-25f, INFINITY, NAN};
            return strange[pick(8)];
        }
        return static_cast<float>(static_cast<int>(pick(200001)) - 100000) / 1000.0f;
    };
    unsigned long long made = 0u, unusual = 0u, broken = 0u;
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 20000;
    const bool count = argc > 2, old = count && argv[2][0] == 'o';
    for (int round = 0; round < (count ? rounds : 2 * rounds); ++round)
    {
        const bool cut = round >= rounds; // the second half cuts results off, like the game thread (ps2_game_rounding.h)
        std::fesetround(FE_TONEAREST); // the numbers of the test itself
        const bool odd = !count && pick(3) == 0u;
        const std::uint32_t bones = count ? 96u : 1u + pick(256u);
        std::uint32_t used[8]{};
        for (std::uint32_t b = 0u; b < 256u; ++b) // also bits behind the last bone
            if (pick(count ? 4u : 1u + round % 7u) == 0u)
                used[b / 32u] |= 1u << (b % 32u);
        const bool all = !count && pick(5) == 0u, row = count || pick(2) == 0u; // row: the world matrices in a row, no frames
        for (std::uint32_t b = 0u; b < bones; ++b)
        {
            const std::uint32_t frame = frames + 0xB0u * pick(5000) + 4u * pick(4);
            put(nodes + 16u * b + 0xCu, frame);
            for (std::uint32_t k = 0u; k < 64u; k += 4u)
                put(row ? worlds + 64u * b + k : frame + 0x50u + k, number(odd)), put(binds + 64u * b + k, number(odd));
        }
        Matrix inverse;
        for (float &v : inverse)
            v = number(odd);
        const bool gone = odd && pick(20) == 0u;
        const std::uint32_t hole = pick(bones);
        if (gone)
            put(nodes + 16u * hole + 0xCu, pick(2) ? 0u : size - 0x40u);
        std::vector<Matrix> mine(bones), guest(bones);
        for (std::size_t i = 0; i < bones; ++i)
            for (std::size_t k = 0; k < 16u; ++k)
                mine[i][k] = guest[i][k] = -7.0f;
        bool usual = true, bad = false;
        std::fesetround(cut ? FE_TOWARDZERO : FE_TONEAREST);
        const auto isUsed = [&](std::uint32_t b) { return all || ((used[b / 32u] >> (b % 32u)) & 1u) != 0u; };
        if (!count || old)
        {
            for (std::uint32_t b = 0u; b < bones && !bad; ++b)
            {
                if (!isUsed(b))
                    continue;
                std::uint32_t frame;
                std::memcpy(&frame, ram + nodes + 16u * b + 0xCu, 4u);
                if (!row && (frame == 0u || frame > size - 0x90u))
                {
                    bad = true;
                    break;
                }
                alignas(16) float ltm[16], bind[16];
                std::memcpy(ltm, ram + (row ? worlds + 64u * b : frame + 0x50u), 64u);
                std::memcpy(bind, ram + binds + 64u * b, 64u);
                usual &= framePaletteEntry(inverse.data(), ltm, bind, guest[b].data());
            }
            for (std::uint32_t b = 0u; b < bones; ++b)
                usual &= !isUsed(b) || bad || p3fes_rw_matrix_math::allNormalOrZeroXyz(guest[b].data());
        }
        if (count && old)
            continue;
        const QuickPalette result = quickFramePalette(ram, size, row ? 0u : nodes, worlds, binds, all ? nullptr : used, bones, inverse, mine.data());
        if (count)
            continue;
        const QuickPalette wanted = bad ? QuickPalette::BadFrame : usual ? QuickPalette::Done : QuickPalette::Unusual;
        if (result != wanted || (result == QuickPalette::Done && std::memcmp(mine.data(), guest.data(), bones * sizeof(Matrix)) != 0))
            return std::printf("FAILED round %d: %d, wanted %d\n", round, static_cast<int>(result), static_cast<int>(wanted)), 1;
        made += result == QuickPalette::Done;
        unusual += result == QuickPalette::Unusual;
        broken += result == QuickPalette::BadFrame;
    }
    std::printf("PASS: %llu palettes the same, %llu for the careful way, %llu with a bad frame\n", made, unusual, broken);
}
