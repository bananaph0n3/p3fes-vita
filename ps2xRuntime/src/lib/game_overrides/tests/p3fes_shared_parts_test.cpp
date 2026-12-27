// Host test: a retained part (drawMeshShared) with its own light, fog, texture places, colours and bones must reach the renderer
// like a full draw (drawMesh) of the state that has them. Build like p3fes_native_present_test.cpp.
#include "p3fes_native_present.h"
#include "p3fes_native_movie.h"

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
using State = nr::MeshDrawState;

namespace
{
struct Bytes // everything a renderer can read from a draw, one after the other
{
    std::vector<unsigned char> v;
    template<class T> void raw(const T &x) { const auto *p = reinterpret_cast<const unsigned char *>(&x); v.insert(v.end(), p, p + sizeof(x)); }
    void text(const std::string &s) { raw(static_cast<uint32_t>(s.size())); v.insert(v.end(), s.begin(), s.end()); }
    void sampler(const State::SamplerState &s) { raw(s.valid); raw(s.u); raw(s.v); raw(s.linearFilter); }
    void uv(const State::UvTransform &u) { raw(u.enabled); raw(u.rightX); raw(u.rightY); raw(u.upX); raw(u.upY); raw(u.posX); raw(u.posY); }
    template<class T, class F> void list(const std::vector<T> &l, F each) { raw(static_cast<uint32_t>(l.size())); for (const T &x : l) each(x); }
    Bytes(nr::MeshId id, const nr::Matrix4 &model, const State &s)
    {
        raw(id); raw(model);
        raw(s.depthTest); raw(s.depthWrite); raw(s.cullMode); raw(s.blendEnabled); raw(s.gouraudShading); raw(s.clampU); raw(s.clampV); raw(s.linearFilter);
        raw(s.alphaTest.enabled); raw(s.alphaTest.function); raw(s.alphaTest.reference);
        raw(s.fog.enabled); raw(s.fog.start); raw(s.fog.end); raw(s.fog.color);
        list(s.materialSamplers, [&](const auto &x) { sampler(x); });
        list(s.materialTextures, [&](const auto &x) { text(x); });
        list(s.materialColors, [&](const auto &x) { raw(x); });
        list(s.materialUvTransforms, [&](const auto &x) { uv(x); });
        list(s.materialBlends, [&](const auto &x) { raw(x.enabled); raw(x.src); raw(x.dst); raw(x.subtract); });
        raw(s.lightingEnabled); raw(s.ambientLight);
        list(s.directionalLights, [&](const auto &x) { raw(x.direction); raw(x.color); });
        list(s.localLights, [&](const auto &x) { raw(x.type); raw(x.position); raw(x.direction); raw(x.color); raw(x.radius); raw(x.minusCosAngle); });
        list(s.skinPalette, [&](const auto &x) { raw(x); });
    }
};
std::vector<Bytes> g_seen;

class Renderer final : public nr::Renderer
{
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
    void setScreenPlacement(ScreenPlacement) override {}
    void clear(nr::ClearColor, bool, bool) override {}
    void drawMesh(nr::MeshId id, const nr::Matrix4 &model, const State &state) override { g_seen.emplace_back(id, model, state); }
    void drawWorldLines(const std::vector<nr::Vertex> &, const nr::Matrix4 &, std::string_view, const State &) override {}
    void drawScreenTriangles(const std::vector<nr::ScreenVertex> &, float, float, std::string_view, const nr::ScreenDrawState &) override {}
    void drawScreenLines(const std::vector<nr::ScreenVertex> &, float, float, std::string_view, const nr::ScreenDrawState &) override {}
    void endFrame() override {}
};

std::mt19937 g_rng(42);
unsigned pick(unsigned n) { return static_cast<unsigned>(g_rng() % n); }
float real() { return static_cast<float>(static_cast<int>(pick(20001)) - 10000) / 100.0f; }
std::array<float, 3> three() { return {real(), real(), real()}; }

void light(State &s) // light and fog
{
    s.lightingEnabled = pick(5) != 0u;
    s.ambientLight = three();
    s.directionalLights.resize(pick(4));
    for (auto &l : s.directionalLights)
        l = {three(), three()};
    s.localLights.resize(pick(3));
    for (auto &l : s.localLights)
        l = {static_cast<State::LocalLight::Type>(pick(3)), three(), three(), three(), real(), real()};
    s.fog = {};
    if (pick(2))
    {
        s.fog.enabled = true;
        s.fog.start = real();
        s.fog.end = real();
        for (auto &c : s.fog.color)
            c = static_cast<uint8_t>(pick(256));
    }
}
void places(State &s) // moving textures
{
    s.materialUvTransforms.assign(pick(3) ? s.materialColors.size() : 0u, {});
    for (auto &u : s.materialUvTransforms)
        if (pick(2))
            u = {true, real(), real(), real(), real(), real(), real()};
}
void colours(State &s)
{
    for (auto &c : s.materialColors)
        for (auto &b : c)
            b = static_cast<uint8_t>(pick(256));
}
void bones(State &s)
{
    s.skinPalette.resize(pick(3) ? 1u + pick(20) : 0u);
    for (auto &m : s.skinPalette)
        for (auto &x : m)
            x = real();
}
}
namespace p3fes::native_renderer { std::unique_ptr<Renderer> createPlatformRenderer() { return std::make_unique<::Renderer>(); } }

int main()
{
    present::setActive(true);
    for (int i = 0; i < 4; ++i)
        present::defineTexture({"t" + std::to_string(i), 1, 1, {1, 2, 3, 255}}, 1);
    for (nr::MeshId id = 1; id <= 8; ++id)
        present::defineMesh(id, {});
    unsigned long long draws = 0u, with[5]{};
    for (int round = 0; round < 3000; ++round)
    {
        struct Part { nr::MeshId id; nr::Matrix4 model; std::shared_ptr<const State> record; State full; bool own[4]; };
        std::vector<Part> parts;
        for (unsigned n = 1u + pick(20); n != 0u; --n)
        {
            Part p{};
            State s;
            const size_t materials = pick(33);
            s.materialColors.resize(materials);
            s.materialTextures.resize(materials);
            s.materialSamplers.resize(materials);
            for (auto &t : s.materialTextures)
                t = pick(4) ? "t" + std::to_string(pick(4)) : std::string();
            s.depthWrite = pick(2);
            s.blendEnabled = pick(2);
            colours(s);
            light(s);
            places(s);
            p.id = 1u + pick(8);
            for (auto &x : p.model)
                x = real();
            // draws of one record often follow each other
            if (!parts.empty() && pick(3) == 0u)
            {
                p.record = parts.back().record;
                p.id = parts.back().id;
                s = *p.record;
            }
            else
                p.record = present::makeRetainedState(s);
            p.full = s;
            for (bool &own : p.own)
                own = pick(2) != 0u;
            if (p.own[0]) light(p.full);
            if (p.own[1]) places(p.full);
            if (p.own[2]) colours(p.full);
            if (p.own[3]) bones(p.full);
            parts.push_back(std::move(p));
        }
        present::beginFrame({});
        for (const Part &p : parts)
            present::drawMesh(p.id, p.model, p.full);
        present::endFrame();
        if (!present::renderHostFrame())
            return std::printf("FAILED: no frame\n"), 1;
        const auto full = g_seen;
        present::beginFrame({});
        for (const Part &p : parts)
        {
            std::shared_ptr<present::DrawLight> l;
            if (p.own[0])
            {
                l = std::make_shared<present::DrawLight>();
                l->lightingEnabled = p.full.lightingEnabled;
                l->ambientLight = p.full.ambientLight;
                l->directionalLights = p.full.directionalLights;
                l->localLights = p.full.localLights;
                l->fog = p.full.fog;
            }
            std::shared_ptr<present::DrawUv> uv;
            if (p.own[1])
                uv = std::make_shared<present::DrawUv>(p.full.materialUvTransforms);
            uint32_t words[32];
            for (size_t i = 0; i < p.full.materialColors.size(); ++i)
                std::memcpy(&words[i], p.full.materialColors[i].data(), 4u);
            auto palette = p.full.skinPalette;
            const uint32_t count = p.own[2] ? static_cast<uint32_t>(p.full.materialColors.size()) : 0u;
            present::drawMeshShared(p.id, p.model, p.record, count ? words : nullptr, count, p.own[3] ? &palette : nullptr, l, uv);
            for (int i = 0; i < 4; ++i)
                with[i] += p.own[i];
            ++draws;
        }
        present::endFrame();
        if (!present::renderHostFrame())
            return std::printf("FAILED: no frame\n"), 1;
        if (full.size() != parts.size() || g_seen.size() != parts.size())
            return std::printf("FAILED round %d: %zu parts, %zu full, %zu shared\n", round, parts.size(), full.size(), g_seen.size()), 1;
        for (size_t i = 0; i < parts.size(); ++i)
            if (full[i].v != g_seen[i].v)
                return std::printf("FAILED round %d part %zu: light %d places %d colours %d bones %d\n", round, i, parts[i].own[0], parts[i].own[1], parts[i].own[2], parts[i].own[3]), 1;
    }
    std::printf("PASS: %llu parts the same; own light %llu, texture places %llu, colours %llu, bones %llu\n", draws, with[0], with[1], with[2], with[3]);
}
