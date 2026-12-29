// Host test: a sprite drawn as two triangles must reach the renderer the same way whether the present layer got two draws or one.
// Random 16:9 frames of HUDs, menus and dialogue boxes, once with separate halves, once joined. Build like
// p3fes_native_present_test.cpp.
#include "p3fes_native_present.h"
#include "p3fes_native_movie.h"
#include "p3fes_im2d_depth.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace p3fes_native_movie { void shutdownHost() {} }
std::atomic<bool> g_ps2Measuring{false};
extern "C" int ps2xFrameHistEnabled() { return 0; }
extern "C" void ps2xFrameHistAddLock(uint64_t) {}
namespace nr = p3fes::native_renderer;
namespace present = p3fes_native_present;

namespace
{
struct Seen // one triangle as the renderer got it
{
    int placement;
    float width, height, box[4];
    std::string texture;
    int blend;
    std::vector<nr::ScreenVertex> corners;
};
std::vector<Seen> g_seen;
unsigned g_draws = 0u, g_placed[8]{};

class Renderer final : public nr::Renderer
{
    int m_placement = 0;
public:
    bool open(int, int, const char *, std::string &) override { return true; }
    void close() override {}
    bool shouldClose() const override { return false; }
    void setTargetFps(int) override {}
    bool uploadTexture(const nr::TextureData &, std::string &) override { return true; }
    void removeTexture(std::string_view) override {}
    bool uploadMesh(nr::MeshId, const nr::MeshData &, std::string &) override { return true; }
    void removeMesh(nr::MeshId) override {}
    void beginFrame(const nr::Camera &, nr::ClearColor) override { g_seen.clear(); }
    void setCamera(const nr::Camera &) override {}
    void beginTextureTarget(std::string_view, int, int) override {}
    void endTextureTarget() override {}
    void setWidescreen(int) override {}
    void setScreenPlacement(ScreenPlacement placement) override { m_placement = static_cast<int>(placement); }
    void clear(nr::ClearColor, bool, bool) override {}
    void drawMesh(nr::MeshId, const nr::Matrix4 &, const nr::MeshDrawState &) override {}
    void drawWorldLines(const std::vector<nr::Vertex> &, const nr::Matrix4 &, std::string_view, const nr::MeshDrawState &) override {}
    void drawScreenTriangles(const std::vector<nr::ScreenVertex> &v, float width, float height, std::string_view name, const nr::ScreenDrawState &state) override
    {
        ++g_draws;
        Seen seen{m_placement, width, height, {1e9f, -1e9f, 1e9f, -1e9f}, std::string(name), static_cast<int>(state.blend), {}};
        for (const auto &p : v) // decides the filter of the texture
        {
            seen.box[0] = std::min(seen.box[0], p.u); seen.box[1] = std::max(seen.box[1], p.u);
            seen.box[2] = std::min(seen.box[2], p.v); seen.box[3] = std::max(seen.box[3], p.v);
        }
        for (size_t i = 0; i + 2u < v.size(); i += 3u)
        {
            seen.corners.assign(v.begin() + i, v.begin() + i + 3);
            g_seen.push_back(seen);
            ++g_placed[m_placement & 7];
        }
    }
    void drawScreenLines(const std::vector<nr::ScreenVertex> &, float, float, std::string_view, const nr::ScreenDrawState &) override {}
    void endFrame() override {}
};

std::mt19937 g_rng(41);
unsigned pick(unsigned n) { return static_cast<unsigned>(g_rng() % n); }
float between(float a, float b) { return a + (b - a) * static_cast<float>(pick(10000)) / 10000.0f; }

struct Piece { nr::ScreenVertex v[4]; std::string texture; nr::ScreenDrawState state; bool strip, pinned; };

Piece quad(float x0, float y0, float x1, float y1, float z, std::string texture, nr::ScreenDrawState state)
{
    Piece p{};
    const float u0 = pick(2) ? 0.0f : between(0.0f, 0.4f), u1 = pick(2) ? 1.0f : between(0.5f, 1.0f), v0 = pick(2) ? 0.0f : 0.25f, v1 = 1.0f;
    const float x[4] = {x0, x1, x1, x0}, y[4] = {y0, y0, y1, y1}, u[4] = {u0, u1, u1, u0}, v[4] = {v0, v0, v1, v1};
    const uint8_t alpha = pick(3) ? 255u : static_cast<uint8_t>(pick(256));
    for (int i = 0; i < 4; ++i)
        p.v[i] = {x[i], y[i], z, u[i], v[i], {static_cast<uint8_t>(pick(256)), 200u, 100u, alpha}};
    if (pick(6) == 0u) // leaning
        p.v[1].x -= between(0.0f, 8.0f), p.v[3].x += between(0.0f, 8.0f);
    if (pick(12) == 0u) // turned: these never join
        p.v[0].x += between(-20.0f, 20.0f), p.v[1].y -= between(-20.0f, 20.0f);
    p.texture = std::move(texture);
    p.state = state;
    p.strip = pick(8) == 0u;
    return p;
}
}
namespace p3fes::native_renderer { std::unique_ptr<Renderer> createPlatformRenderer() { return std::make_unique<::Renderer>(); } }

std::vector<Piece> scene()
{
    std::vector<Piece> all;
    const auto texture = [] { return pick(4) ? "t" + std::to_string(pick(6)) : std::string(); };
    const auto state = [] {
        nr::ScreenDrawState s;
        const unsigned k = pick(12);
        s.blend = k == 0u ? nr::ScreenBlend::Additive : k == 1u ? nr::ScreenBlend::Subtractive : k == 2u ? nr::ScreenBlend::Opaque : k == 3u ? nr::ScreenBlend::DestinationAlphaAdditive : nr::ScreenBlend::Alpha;
        s.alphaOnlyWrite = pick(20) == 0u;
        return s;
    };
    const float layer[4] = {0.25f, 0.5f, 0.75f, 0.9f};
    if (pick(3) == 0u) // a backdrop, whole or in tiles; so many tiles that the areas come near the limits
    {
        const unsigned columns = 1u + pick(4), rows = 1u + pick(3);
        const float right = between(500.0f, 680.0f), bottom = between(200.0f, 460.0f), z = layer[pick(4)];
        const std::string name = texture();
        for (unsigned i = 0u; i < columns * rows; ++i)
            all.push_back(quad(right * (i % columns) / columns, bottom * (i / columns) / rows, right * (i % columns + 1u) / columns, bottom * (i / columns + 1u) / rows, z, name, {}));
    }
    if (pick(3) == 0u) // a dialogue box with a choice box
    {
        const float z = layer[pick(4)];
        for (int i = 0; i < 3; ++i)
            all.push_back(quad(i * 213.0f, 330.0f, i * 213.0f + 214.0f, 440.0f, z, "t0", {}));
        all.push_back(quad(400.0f, 200.0f, 560.0f, 300.0f, z, "t0", {}));
    }
    for (unsigned groups = pick(8); groups != 0u; --groups) // panels in corners, columns of icons, rows of letters
    {
        const float x = between(-20.0f, 600.0f), y = between(-10.0f, 400.0f), z = layer[pick(4)];
        const bool pinned = pick(5) == 0u;
        const std::string name = texture();
        for (unsigned n = 1u + pick(pick(10) ? 12u : 130u); n != 0u; --n)
        {
            const float px = x + between(0.0f, 90.0f), py = y + between(0.0f, 60.0f);
            all.push_back(quad(px, py, px + between(1.0f, 70.0f), py + between(1.0f, 50.0f), z, pick(2) ? name : texture(), state()));
            all.back().pinned = pinned;
        }
    }
    return all;
}

unsigned long long g_joined, g_apart;
void draw(const std::vector<Piece> &all, bool join, unsigned seed)
{
    std::mt19937 how(seed);
    present::beginFrame({});
    for (const Piece &p : all)
    {
        present::setPinnedRight(p.pinned);
        const auto &v = p.v;
        if (p.strip) // the usual 2-D call: one draw of six corners, placed by other rules
        {
            present::drawScreenTriangles({v[0], v[1], v[3], v[3], v[1], v[2]}, 640.0f, 448.0f, p.texture, p.state);
            continue;
        }
        const bool joins = join && p3fes_im2d::spriteJoins(v[0], v[1], v[2], v[3]) && !p.state.alphaOnlyWrite &&
            p.state.blend != nr::ScreenBlend::DestinationAlphaAdditive && p.state.blend != nr::ScreenBlend::DestinationAlpha;
        g_joined += joins;
        g_apart += join && !joins;
        if (joins && how() % 2u == 0u)
        {
            present::drawScreenHalves({v[0], v[1], v[2], v[0], v[2], v[3]}, 640.0f, 448.0f, p.texture, p.state);
            continue;
        }
        present::drawScreenTriangles({v[0], v[1], v[2]}, 640.0f, 448.0f, p.texture, p.state);
        if (joins && present::joinScreenHalf(present::screenDrawMark(), {v[0], v[2], v[3]}))
            continue;
        if (joins)
            std::printf("FAILED: not joined\n"), std::exit(1);
        present::drawScreenTriangles({v[0], v[2], v[3]}, 640.0f, 448.0f, p.texture, p.state);
    }
    present::setPinnedRight(false);
    present::endFrame();
    if (!present::renderHostFrame())
        std::printf("FAILED: no frame\n"), std::exit(1);
}

static void projectedReticle()
{
    using Placement = nr::Renderer::ScreenPlacement;
    std::vector<uint8_t> ram(0x800000u);
    const uint32_t task = 0x100000u;
    std::memcpy(ram.data() + 0x7D2CF0u - 0x4C68u, &task, sizeof task);
    std::memcpy(ram.data() + task, "battle panel draw", sizeof "battle panel draw");
    present::setGuestMemory(ram.data());

    const auto rectangle = [](float x, float y, float width, float height, const char *texture) {
        const nr::ScreenVertex a{x, y, 1.0f, 0, 0, {255, 255, 255, 255}};
        const nr::ScreenVertex b{x + width, y, 1.0f, 1, 0, a.color};
        const nr::ScreenVertex c{x + width, y + height, 1.0f, 1, 1, a.color};
        const nr::ScreenVertex d{x, y + height, 1.0f, 0, 1, a.color};
        present::drawScreenHalves({a, b, c, a, c, d}, 640, 448, texture, {});
    };

    // The target's 58x56 ring and 90x17 gauge move together. Exercise both
    // sides of the HUD left/centre threshold (0.4 * 640) with a subpixel step.
    for (const float x : {196.4f, 196.6f})
    {
        present::beginFrame({});
        rectangle(40, 300, 126, 126, "t5");
        present::setProjectedScreen(true);
        rectangle(x, 175, 58, 56, "t1");
        rectangle(x + 29, 203, 90, 17, "t1");
        present::setProjectedScreen(false);
        present::endFrame();
        if (!present::renderHostFrame() || g_seen.size() != 6u)
            std::exit(1);
        if (g_seen.front().placement != static_cast<int>(Placement::Left))
            std::exit(1);
        for (size_t i = 2; i < g_seen.size(); ++i)
            if (g_seen[i].placement != static_cast<int>(Placement::Stretch))
                std::printf("FAILED: projected target piece %zu at x=%.1f, placement %d\n", i, x, g_seen[i].placement), std::exit(1);
    }
    present::setGuestMemory(nullptr);
}

int main()
{
    present::setActive(true);
    present::setWidescreen(2);
    for (int i = 0; i < 6; ++i)
    {
        const unsigned size = 8u << (i % 3);
        nr::TextureData t{"t" + std::to_string(i), size, size, std::vector<unsigned char>(size * size * 4u)};
        for (auto &c : t.rgba)
            c = i % 2 ? 255u : static_cast<unsigned char>(pick(256));
        present::defineTexture(t, 1);
    }
    projectedReticle();
    unsigned draws[2]{};
    unsigned long long triangles = 0u;
    for (int round = 0; round < 40000; ++round)
    {
        const auto all = scene();
        g_draws = 0u;
        draw(all, false, 0u);
        const auto apart = g_seen;
        draws[0] += g_draws;
        g_draws = 0u;
        draw(all, true, static_cast<unsigned>(round));
        draws[1] += g_draws;
        triangles += apart.size();
        bool same = apart.size() == g_seen.size();
        for (size_t i = 0; same && i < apart.size(); ++i)
        {
            const Seen &a = apart[i], &b = g_seen[i];
            same = a.placement == b.placement && a.width == b.width && a.height == b.height && a.texture == b.texture && a.blend == b.blend &&
                std::memcmp(a.box, b.box, sizeof(a.box)) == 0 && std::memcmp(a.corners.data(), b.corners.data(), 3u * sizeof(nr::ScreenVertex)) == 0;
            if (!same)
                std::printf("triangle %zu: place %d joined %d texture %s\n", i, a.placement, b.placement, a.texture.c_str());
        }
        if (!same)
            return std::printf("FAILED round %d: %zu triangles, joined %zu\n", round, apart.size(), g_seen.size()), 1;
    }
    std::printf("PASS: %llu triangles the same; draws %u apart, %u joined; sprites joined %llu, not joined %llu; places centre %u left %u right %u stretch %u wide %u\n",
                triangles, draws[0], draws[1], g_joined, g_apart, g_placed[0], g_placed[1], g_placed[2], g_placed[3], g_placed[4]);
}
