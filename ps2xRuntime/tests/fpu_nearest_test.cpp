#include "ps2_runtime_macros.h"

#include <array>
#include <cstdio>
#include <random>
#include <vector>

struct Sample
{
    float a;
    float b;
    std::array<uint32_t, 3> expected;
};

static uint32_t bits(float value)
{
    return std::bit_cast<uint32_t>(value);
}

// Called in nearest mode. Use native binary32 for normal operations and the
// PS2 format conversion for signed zeros, underflow and the extended range.
static std::array<uint32_t, 3> reference(float a, float b)
{
    const double guestA = ps2_to_double(a);
    const double guestB = ps2_to_double(b);
    const float root = static_cast<float>(std::sqrt(std::fabs(guestB)));
    const auto divide = [](float n, float d, double guestN, double guestD, uint32_t sign) {
        if (guestD == 0.0)
            return sign | PS2_FLOAT_MAX_BITS;
        if (ps2_fnormal(n) && ps2_fnormal(d))
        {
            volatile float numerator = n, denominator = d;
            const float native = numerator / denominator;
            if (ps2_fnormal(native))
                return bits(native);
        }
        return bits(ps2_from_double(guestN / guestD));
    };
    return {
        divide(a, b, guestA, guestB, (bits(a) ^ bits(b)) & PS2_FLOAT_SIGN_MASK),
        bits(root),
        divide(a, root, guestA, root, bits(a) & PS2_FLOAT_SIGN_MASK),
    };
}

int main()
{
    if (std::fesetround(FE_TONEAREST) != 0)
        return 1;

    std::vector<Sample> samples;
    const auto add = [&samples](uint32_t a, uint32_t b) {
        const float numerator = std::bit_cast<float>(a);
        const float denominator = std::bit_cast<float>(b);
        samples.push_back({numerator, denominator, reference(numerator, denominator)});
    };

    constexpr uint32_t edges[] = {0u, 1u, 0x007FFFFFu, 0x00800000u, 0x00800001u,
                                  0x3EFFFFFFu, 0x3F000000u, 0x3F7FFFFFu, 0x3F800000u,
                                  0x3F800001u, 0x40000000u, 0x7F7FFFFFu, 0x7F800000u,
                                  0x7F800001u, 0x7FFFFFFFu};
    for (const uint32_t a : edges)
        for (const uint32_t b : edges)
            for (const uint32_t signA : {0u, PS2_FLOAT_SIGN_MASK})
                for (const uint32_t signB : {0u, PS2_FLOAT_SIGN_MASK})
                    add(a | signA, b | signB);

    std::mt19937 random(70);
    for (int i = 0; i < 250000; ++i)
    {
        const uint32_t a = random();
        const uint32_t b = random();
        add(a, b);
    }

    for (const int mode : {FE_TONEAREST, FE_TOWARDZERO, FE_UPWARD, FE_DOWNWARD})
    {
        if (std::fesetround(mode) != 0)
            return 1;
        for (const auto &[a, b, expected] : samples)
        {
            const std::array actual{bits(ps2_fdiv(a, b)), bits(ps2_fsqrt(b)), bits(ps2_frsqrt(a, b))};
            for (unsigned op = 0; op < actual.size(); ++op)
            {
                if (actual[op] == expected[op])
                    continue;
                std::fprintf(stderr, "mode %d op %u inputs %08x %08x: got %08x, expected %08x\n",
                             mode, op, bits(a), bits(b), actual[op], expected[op]);
                return 1;
            }
            if (std::fegetround() != mode)
                return 1;
        }
    }
    std::printf("%u operand pairs match nearest in four rounding modes\n", static_cast<unsigned>(samples.size()));
}
