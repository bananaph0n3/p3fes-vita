// Host test: HD pictures reach plain 2-D draws only, never a mesh or a sprite of the scene; a picture made ahead is there at the first draw,
// goes with its raster, and one that is filled again is made again. Writes a small pack into a folder of its own. Build like
// p3fes_native_present_test.cpp but without p3fes_hd_textures.cpp, which is included here. With -fsanitize=thread gcc 11 does not know the
// wait_for of the loader and reports a double lock that is none; with wait_until(system_clock) it is silent.
#include "../p3fes_hd_textures.cpp"
#include "p3fes_native_present.h"
#include "p3fes_native_movie.h"

#include <map>
#include <unistd.h>

namespace p3fes_native_movie { void shutdownHost() {} }
std::atomic<bool> g_ps2Measuring{false};
extern "C" int ps2xFrameHistEnabled() { return 0; }
extern "C" void ps2xFrameHistAddLock(uint64_t) {}
namespace nr = p3fes::native_renderer;
namespace present = p3fes_native_present;
namespace hd = p3fes_hd_textures;

namespace
{
int g_bad = 0;
void check(bool good, const char *what) { if (!good) ++g_bad, std::printf("wrong: %s\n", what); }

struct Shown { std::string name; float width; bool hd; };
std::vector<Shown> g_screen;
std::vector<std::string> g_meshes;

class Renderer final : public nr::Renderer
{
public:
    struct Picture { std::shared_ptr<nr::HdMemory> memory; std::vector<std::uint8_t> bytes; };
    std::map<std::string, Picture, std::less<>> pictures;
    std::vector<Picture> gone; // the loader may still write into them
    bool allowed = false;

    std::shared_ptr<nr::HdMemory> beginHdTexture(std::string_view name, std::uint32_t width, std::uint32_t height, bool) override
    {
        if (pictures.count(name))
            return nullptr;
        Picture &p = pictures[std::string(name)];
        p.bytes.resize(static_cast<std::size_t>(width) * height);
        p.memory = std::make_shared<nr::HdMemory>();
        p.memory->pixels = p.bytes.data();
        return p.memory;
    }
    void forgetHdAhead(std::string_view name) override { drop(name); }
    HdState hdState(std::string_view name) const override
    {
        const auto found = pictures.find(name);
        return found == pictures.end() ? HdState::None : found->second.memory->state.load(std::memory_order_acquire) == nr::HdMemory::Written ? HdState::There : HdState::Coming;
    }
    void setHdForScreen(bool on) override { allowed = on; }
    void drop(std::string_view name)
    {
        if (const auto found = pictures.find(name); found != pictures.end())
            gone.push_back(std::move(found->second)), pictures.erase(found);
    }

    bool open(int, int, const char *, std::string &) override { return true; }
    void close() override {}
    bool shouldClose() const override { return false; }
    void setTargetFps(int) override {}
    bool uploadTexture(const nr::TextureData &, std::string &) override { return true; }
    void removeTexture(std::string_view name) override { drop(name); }
    bool uploadMesh(nr::MeshId, const nr::MeshData &, std::string &) override { return true; }
    void removeMesh(nr::MeshId) override {}
    void beginFrame(const nr::Camera &, nr::ClearColor) override { g_screen.clear(); g_meshes.clear(); }
    void setCamera(const nr::Camera &) override {}
    void beginTextureTarget(std::string_view, int, int) override {}
    void endTextureTarget() override {}
    void setWidescreen(int) override {}
    void setScreenPlacement(ScreenPlacement) override {}
    void clear(nr::ClearColor, bool, bool) override {}
    void drawMesh(nr::MeshId, const nr::Matrix4 &, const nr::MeshDrawState &state) override { g_meshes.push_back(state.materialTextures.at(0)); }
    void drawWorldLines(const std::vector<nr::Vertex> &, const nr::Matrix4 &, std::string_view, const nr::MeshDrawState &) override {}
    void drawScreenTriangles(const std::vector<nr::ScreenVertex> &v, float, float, std::string_view name, const nr::ScreenDrawState &) override
    {
        g_screen.push_back({std::string(name), v[1].x - v[0].x, allowed && hdState(name) == HdState::There});
    }
    void drawScreenLines(const std::vector<nr::ScreenVertex> &, float, float, std::string_view, const nr::ScreenDrawState &) override {}
    void endFrame() override {}
};
Renderer *g_made = nullptr;

nr::TextureData picture(std::string name, unsigned seed)
{
    nr::TextureData t{std::move(name), 128u, 64u, std::vector<unsigned char>(128u * 64u * 4u)};
    for (std::size_t i = 0u; i < t.rgba.size(); ++i)
        t.rgba[i] = static_cast<std::uint8_t>(i * seed + (i >> 7u));
    return t;
}

void writePack() // pictures 3 and 5; 7 is not in it
{
    std::vector<hd::Entry> entries;
    std::FILE *pack = std::fopen("hd.pak", "wb");
    for (unsigned seed : {3u, 5u})
    {
        const nr::TextureData t = picture("", seed);
        hd::Entry e{};
        e.hash = hd::hash(t.width, t.height, t.rgba.data());
        e.offset = static_cast<std::uint32_t>(std::ftell(pack) / 16);
        e.packed = e.size = 256u * 128u;
        e.width = 128u, e.height = 64u, e.kind = hd::Large;
        const std::vector<std::uint8_t> bytes(e.size, static_cast<std::uint8_t>(seed));
        std::fwrite(bytes.data(), 1u, bytes.size(), pack);
        entries.push_back(e);
    }
    std::fclose(pack);
    std::sort(entries.begin(), entries.end(), [](const hd::Entry &a, const hd::Entry &b) { return a.hash < b.hash; });
    std::FILE *index = std::fopen("hd.idx", "wb");
    const std::uint32_t head[3] = {1u, static_cast<std::uint32_t>(entries.size()), 0u};
    std::fwrite("P3HD", 1u, 4u, index);
    std::fwrite(head, 4u, 3u, index);
    std::fwrite(entries.data(), sizeof(hd::Entry), entries.size(), index);
    std::fclose(index);
}

// The texture on a mesh, on a plain sprite and on one of the scene, which is magnified
void frame(const std::string &name)
{
    present::beginFrame({});
    nr::MeshDrawState state;
    state.materialTextures = {name};
    state.materialColors.resize(1u);
    present::drawMesh(1u, nr::kIdentityMatrix, state);
    for (const float size : {1.0f, 5.0f})
    {
        const float w = 128.0f * size, h = 64.0f * size;
        nr::ScreenVertex v[4] = {};
        v[1].x = v[2].x = w, v[2].y = v[3].y = h;
        v[1].u = v[2].u = v[2].v = v[3].v = 1.0f;
        present::drawScreenTriangles({v[0], v[1], v[2], v[0], v[2], v[3]}, 640.0f, 448.0f, name, {});
    }
    present::endFrame();
    if (!present::renderHostFrame())
        std::printf("FAILED: no frame\n"), std::exit(1);
    check(g_meshes.size() == 1u && g_meshes[0] == name && g_screen.size() == 2u, "draws arrive");
    check(!g_screen.at(1).hd, "a magnified sprite keeps the game's picture");
}

bool wait(const std::string &name, const std::string &other = "none")
{
    for (int i = 0; i < 500; ++i, usleep(2000))
        if (frame(other), g_made->hdState(name) == Renderer::HdState::There)
            return true;
    return false;
}

std::uint32_t g_seed = 3u; // what the raster of the game holds
bool decode(const std::uint8_t *, std::uint32_t, nr::TextureData &texture) { texture = picture("", __atomic_load_n(&g_seed, __ATOMIC_ACQUIRE)); return true; }
}
namespace p3fes::native_renderer { std::unique_ptr<Renderer> createPlatformRenderer() { auto r = std::make_unique<::Renderer>(); g_made = r.get(); return r; } }

int main()
{
    char folder[] = "/tmp/p3hdXXXXXX";
    if (!mkdtemp(folder) || chdir(folder) != 0)
        return std::printf("no folder\n"), 1;
    writePack();
    present::setActive(true);
    present::defineMesh(1u, {});
    present::defineTexture(picture("A.1.1", 3u), 1u);
    present::defineTexture(picture("B.1.1", 7u), 1u);
    present::defineTexture(picture("none", 7u), 1u);

    // asked for when it is first shown
    frame("A.1.1");
    check(!g_screen.at(0).hd, "nothing waits for a picture");
    check(wait("A.1.1", "A.1.1"), "a picture of the pack comes");
    frame("A.1.1");
    check(g_screen.at(0).hd, "a plain sprite shows it");
    frame("B.1.1");
    for (int i = 0; i < 50; ++i, usleep(1000))
        frame("B.1.1");
    check(!g_screen.at(0).hd, "a picture that is not in the pack stays as it is");

    // made ahead, under the name that the texture gets later
    std::vector<std::uint8_t> ram(4096u);
    const std::int32_t size[2] = {128, 64};
    std::memcpy(ram.data() + 0x100u + 12u, size, 8u);
    hd::setDecoder(&decode);
    for (std::uint64_t revision = 2u; revision <= 4u; ++revision)
        hd::rasterMade(ram.data(), 0x100u, 9u, revision);
    check(wait("100.9.4"), "made ahead");
    check(g_made->hdState("100.9.2") == Renderer::HdState::None && g_made->hdState("100.9.3") == Renderer::HdState::None, "only the last filling counts");
    present::defineTexture(picture("100.9.4", 3u), 1u);
    frame("100.9.4");
    check(g_screen.at(0).hd, "there at the first draw");
    check(g_made->pictures.find("100.9.4")->second.bytes[7] == 3u, "the right one");
    __atomic_store_n(&g_seed, 5u, __ATOMIC_RELEASE);
    hd::rasterMade(ram.data(), 0x100u, 9u, 5u);
    check(wait("100.9.5"), "made again after it was filled again");
    check(g_made->hdState("100.9.4") == Renderer::HdState::None, "the old one goes");
    check(g_made->pictures.find("100.9.5")->second.bytes[7] == 5u, "with the new picture");
    hd::rasterGone(0x100u);
    frame("none");
    check(g_made->hdState("100.9.5") == Renderer::HdState::None, "goes with its raster");

    hd::setOn(false);
    frame("A.1.1");
    check(!g_screen.at(0).hd, "off");
    hd::setOn(true);
    frame("A.1.1");
    check(g_screen.at(0).hd, "and on again");
    std::remove("hd.idx"), std::remove("hd.pak"), (void)chdir("/"), rmdir(folder);
    std::printf(g_bad ? "FAILED\n" : "PASS\n");
    std::fflush(stdout);
    _exit(g_bad != 0); // the loader sleeps for ever
}
