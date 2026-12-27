// The colours of rigid lit parts (litColors, mesh_regen.h) against shadeVertexColor, and their time against regenerateVertices.
#include "../../../../../p3fes/native_renderer/lighting.h"
#include "../../../../../p3fes/native_renderer/mesh_regen.h"
#include <chrono>
#include <cstdio>
#include <random>
using namespace p3fes::native_renderer;
int main()
{
#if !P3FES_REGEN_NEON
    std::puts("PASS (needs NEON)");
#else
    std::mt19937 rng(806);
    const auto real = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
    unsigned off = 0, compared = 0;
    double before = 0, now = 0;
    for (int round = 0; round < 3000; ++round)
    {
        Matrix4 model{};
        for (int i = 0; i < 12; ++i)
            model[i] = i % 4 == 3 ? 0.f : real(-1.5f, 1.5f);
        model[12] = real(-900, 900); model[13] = real(-90, 90); model[14] = real(-900, 900); model[15] = 1.f;
        Material material;
        material.ambient = real(0, 1); material.diffuse = real(0, 1);
        MeshDrawState state;
        state.lightingEnabled = true;
        state.ambientLight = {real(0, 1), real(0, 1), real(0, 1)};
        for (int i = round % 5; i > 0; --i)
        {
            MeshDrawState::DirectionalLight light;
            light.direction = {real(-1, 1), real(-1, 1), real(-1, 1)};
            light.color = {real(0, 1), real(0, 1), real(0, 1)};
            state.directionalLights.push_back(light);
        }
        const std::array<std::uint8_t, 4> color{std::uint8_t(rng()), std::uint8_t(rng()), std::uint8_t(rng()), std::uint8_t(rng())};
        const bool prelight = rng() % 2;
        std::vector<Vertex> v(1 + rng() % 300);
        for (Vertex &x : v)
        {
            x.position = {real(-9, 9), real(-9, 9), real(-9, 9)};
            x.normal = {real(-1, 1), real(-1, 1), real(-1, 1)};
            x.color = {std::uint8_t(rng()), std::uint8_t(rng()), std::uint8_t(rng()), rng() % 2 ? std::uint8_t(255) : std::uint8_t(rng())};
        }
        detail::RegenContext context;
        if (!detail::prepareRegenContext(context, model, {}, material, color, true, prelight, state, {})) { std::puts("FAILED context"); return 1; }
        std::vector<detail::LitVertex> lit;
        std::vector<std::uint32_t> out;
        detail::litVertices(v.data(), v.size(), lit);
        std::vector<detail::MeshGpuVertex> old(v.size());
        const auto t0 = std::chrono::steady_clock::now();
        detail::regenerateVertices(context, false, nullptr, v.data(), old.data(), v.size());
        const auto t1 = std::chrono::steady_clock::now();
        detail::litColors(context, lit, out);
        const auto t2 = std::chrono::steady_clock::now();
        before += std::chrono::duration<double, std::milli>(t1 - t0).count();
        now += std::chrono::duration<double, std::milli>(t2 - t1).count();
        for (std::size_t i = 0; i < v.size(); ++i)
        {
            const auto want = shadeVertexColor(v[i], material, color, true, prelight, state, model);
            for (int c = 0; c < 4; ++c)
            {
                const int d = std::abs(int(want[c]) - int(out[i] >> (8 * c) & 255u));
                off += d == 1; ++compared;
                if (d > 1 || (c == 3 && d)) { std::printf("FAILED round %d vertex %u channel %d: %d and %d\n", round, unsigned(i), c, want[c], int(out[i] >> (8 * c) & 255u)); return 1; }
            }
        }
    }
    std::printf("PASS, %u of %u one step apart; %.1f ms before, %.1f ms now\n", off, compared, before, now);
#endif
}
