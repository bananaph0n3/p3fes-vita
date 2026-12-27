// The key interpolation against the plain formula in double precision. Build as p3fes_native_frames_test.cpp says.
#include "../p3fes_native_hanim.cpp"
#include <algorithm>
#include <chrono>
#include <random>
#include <vector>
bool PS2Runtime::hasFunction(uint32_t) const { return false; }
PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t) { return nullptr; }
bool PS2Runtime::replaceFunction(uint32_t, RecompiledFunction) { return false; }
#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

double unpackReference(uint16_t h)
{
    const int exponent = (h >> 11) & 15;
    const double value = (h & 0x7FFF) == 0 ? 0.0 : std::ldexp(1.0 + (h & 0x7FF) / 2048.0, exponent + 112 - 127);
    return h & 0x8000 ? -value : value;
}
uint16_t pack(double v)
{
    if (std::fabs(v) < std::ldexp(1.0, -15))
        return 0;
    int e;
    const double m = std::frexp(std::fabs(v), &e); // m in [0.5, 1)
    int exponent = e - 1 + 15, fraction = static_cast<int>((m * 2.0 - 1.0) * 2048.0);
    if (exponent > 15)
        exponent = 15, fraction = 2047;
    return static_cast<uint16_t>((v < 0 ? 0x8000 : 0) | exponent << 11 | fraction);
}

int main()
{
    std::mt19937 rng(3);
    const auto real = [&](double r) { return std::uniform_real_distribution<double>(-r, r)(rng); };
    double worstWeight = 0.0;
    for (int i = 0; i <= 999; ++i)
        for (int k = 0; k <= 50; ++k)
        {
            const double dot = static_cast<float>(i / 1000.0), u = static_cast<float>(k / 50.0), angle = std::acos(dot);
            float a, b;
            p3fes_native_hanim::arcWeights(static_cast<float>(dot), static_cast<float>(u), a, b);
            worstWeight = std::max({worstWeight, std::fabs(a - std::sin((1.0 - u) * angle) / std::sin(angle)), std::fabs(b - std::sin(u * angle) / std::sin(angle))});
        }
    std::printf("weights within %.2g\n", worstWeight);
    CHECK(worstWeight < 2e-6);

    std::vector<uint8_t> ram(PS2_RAM_SIZE + 64u);
    const auto put = [&](uint32_t at, auto v) { std::memcpy(ram.data() + at, &v, sizeof v); };
    constexpr uint32_t key0 = 0x1002u, key1 = 0x2004u, transform = 0x3004u, out = 0x4004u; // the game: multiples of 4 only
    double worst = 0.0;
    unsigned refused = 0u;
    for (int round = 0; round < 300000; ++round)
    {
        double q[2][4], p[2][3], offset[3], scale[3];
        const double near = round % 3 ? 0.2 : 1.0;
        for (int c = 0; c < 4; ++c)
            q[0][c] = real(1.0);
        for (int c = 0; c < 4; ++c)
            q[1][c] = q[0][c] + real(near);
        const double flip = round % 5 == 0 ? -1.0 : 1.0;
        for (int k = 0; k < 2; ++k)
        {
            double n = 0.0;
            for (double c : q[k]) n += c * c;
            for (double &c : q[k]) c = round % 11 == 0 && &c == q[k] ? 0.0 : c / std::sqrt(n) * (k ? flip : 1.0) * 0.9995;
            const uint32_t key = k ? key1 : key0;
            for (int c = 0; c < 4; ++c) { const uint16_t h = pack(q[k][c]); put(key + 8u + 2u * c, h); q[k][c] = unpackReference(h); }
            for (int c = 0; c < 3; ++c) { const uint16_t h = pack(real(1.0)); put(key + 16u + 2u * c, h); p[k][c] = unpackReference(h); }
            put(key + 22u, static_cast<uint16_t>(rng()));
        }
        for (int c = 0; c < 3; ++c)
        {
            put(transform + 4u * c, static_cast<float>(offset[c] = static_cast<float>(real(50.0))));
            put(transform + 12u + 4u * c, static_cast<float>(scale[c] = static_cast<float>(real(50.0))));
        }
        const float t0 = static_cast<float>(std::fabs(real(3.0))), t1 = t0 + 0.01f + static_cast<float>(std::fabs(real(1.0))), t = t0 + (t1 - t0) * static_cast<float>(std::fabs(real(1.0)));
        put(key0 + 4u, t0);
        put(key1 + 4u, t1);
        std::memset(ram.data() + out, 0xAA, 64u);
        if (round % 1000 == 7)
        {
            put(round % 2000 == 7 ? key1 + 4u : transform + 12u, round % 2000 == 7 ? t0 : INFINITY);
            refused += !p3fes_native_hanim::interpolate(ram.data(), out, key0, key1, transform, t);
            for (int i = 0; i < 64; ++i) CHECK(ram[out + i] == 0xAA);
            continue;
        }
        CHECK(p3fes_native_hanim::interpolate(ram.data(), out, key0, key1, transform, t));
        const double u = (static_cast<double>(t) - t0) / (static_cast<double>(t1) - t0);
        double dot = 0.0;
        for (int c = 0; c < 4; ++c) dot += q[0][c] * q[1][c];
        const double sign = dot < 0.0 ? -1.0 : 1.0, angle = std::acos(std::min(1.0, dot * sign));
        const bool line = dot * sign >= 0.999;
        if (std::fabs(dot * sign - 0.999) < 1e-6) continue; // either branch
        const double w0 = line ? 1.0 - u : std::sin((1.0 - u) * angle) / std::sin(angle), w1 = (line ? u : std::sin(u * angle) / std::sin(angle)) * sign;
        float got[7];
        std::memcpy(got, ram.data() + out + 8u, 28u);
        for (int c = 0; c < 4; ++c) worst = std::max(worst, std::fabs(got[c] - (q[0][c] * w0 + q[1][c] * w1)));
        for (int c = 0; c < 3; ++c) worst = std::max(worst, std::fabs(got[4 + c] - ((p[0][c] + (p[1][c] - p[0][c]) * u) * scale[c] + offset[c])) / 100.0);
        for (int i = 0; i < 8; ++i) CHECK(ram[out + i] == 0xAA);
        for (int i = 36; i < 64; ++i) CHECK(ram[out + i] == 0xAA);
    }
    std::printf("results within %.2g, refused %u\n", worst, refused);
    CHECK(worst < 4e-6 && refused == 300u);
    std::puts("PASS");
}
