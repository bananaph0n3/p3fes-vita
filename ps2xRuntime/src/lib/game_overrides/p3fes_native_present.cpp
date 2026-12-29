#include "p3fes_native_present.h"
#include "p3fes_hd_textures.h"
#include "p3fes_hud_owners.h"
#include "p3fes_screen_panels.h"
#include "p3fes_native_movie.h"
#include "../gs/gs_draw_control.h"
#include "runtime/ps2_perf.h"
#if defined(PS2X_P3FES_FRAME_TRACE)
#include "p3fes_frame_trace.h"
#endif

#if !defined(__ANDROID__)

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <map>
#include <mutex>
#include <optional>
#include <string_view>
#include <cstring>
#include <cmath>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>
#include <string>

#if defined(PLATFORM_VITA)
#include <psp2/display.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#endif

extern std::atomic<bool> g_ps2Measuring; // ps2_runtime.cpp

#if defined(PLATFORM_VITA)
extern std::atomic<uint32_t> g_ps2FrameRelease; // EeScheduler.cpp
extern "C" void ps2x_vita_pace_tag(uint32_t seq); // raylib_vita.cpp
#endif

namespace p3fes_native_present
{
std::string ownerName(uint32_t owner);
using namespace p3fes::native_renderer;

namespace
{
struct MeshDraw
{
    MeshId id = 0;
    Matrix4 model = kIdentityMatrix;
    MeshDrawState state{};

    MeshDraw() = default;
    // Builds the state in place from the caller's, instead of default-constructing it and
    // move-assigning over it (which also destroys the empty vectors it replaces).
    MeshDraw(MeshId meshId, const Matrix4 &meshModel, MeshDrawState &&meshState)
        : id(meshId), model(meshModel), state(std::move(meshState)) {}
};

// A draw of a retained record (drawMeshShared): the immutable state belongs to the producer's static-atomic cache, which
// keeps the other reference; nobody on either side mutates it. A small alternative of its own: the draw of a cached
// atomic writes ~130 bytes instead of a whole MeshDraw with its default-constructed state.
struct SharedMeshDraw
{
    MeshId id = 0;
    Matrix4 model = kIdentityMatrix;
    std::shared_ptr<const MeshDrawState> state;
    // The draw's own material colours (RGBA bytes packed as they lie in guest memory) when they are not the ones the
    // retained state holds: the host copies the state and patches the colours (colorCount <= 32).
    uint32_t colorOverride[32];
    uint8_t colorCount = 0;
    // Owned by this frame. Host replay swaps it into the patched state
    // for the duration of the synchronous renderer call.
    mutable std::vector<Matrix4> palette;
    std::shared_ptr<const DrawLight> light; // null: the retained state's own
    std::shared_ptr<const DrawUv> uv;       // the same

    SharedMeshDraw(MeshId meshId, const Matrix4 &meshModel, const std::shared_ptr<const MeshDrawState> &retained, const uint32_t *colors,
                   uint32_t count, const std::shared_ptr<const DrawLight> &drawLight, const std::shared_ptr<const DrawUv> &drawUv)
        : id(meshId), model(meshModel), state(retained), colorCount(static_cast<uint8_t>(count)), light(drawLight), uv(drawUv)
    {
        for (uint32_t i = 0; i < count; ++i) colorOverride[i] = colors[i];
    }
};

struct TransientMeshDraw
{
    MeshData mesh;
    Matrix4 model = kIdentityMatrix;
    MeshDrawState state{};
};

struct WorldLineDraw
{
    std::vector<Vertex> vertices;
    Matrix4 model = kIdentityMatrix;
    std::string textureName;
    MeshDrawState state{};
};

struct ScreenDraw
{
    std::vector<ScreenVertex> vertices;
    float sourceWidth = 640.0f;
    float sourceHeight = 448.0f;
    std::string textureName;
    ScreenDrawState state{};
    bool lines = false;
    bool halves = false; // two triangles the game drew one after the other: the placement rules count them as two draws
    bool pinnedRight = false; // see setPinnedRight
    bool projected = false;   // see setProjectedScreen
    uint32_t owner = 0u;      // the task that drew it: hash of its name, 0 none (see setGuestMemory)

    ScreenDraw() = default;
    // built in place in the frame's draw list (one move of the vertices and the name instead of two)
    ScreenDraw(std::vector<ScreenVertex> &&v, float width, float height, std::string &&name, const ScreenDrawState &drawState, bool asLines)
        : vertices(std::move(v)), sourceWidth(width), sourceHeight(height), textureName(std::move(name)), state(drawState), lines(asLines)
    {
    }
};

struct ClearDraw
{
    ClearColor color{};
    bool colorBuffer = false;
    bool depthBuffer = false;
};

struct CameraDraw
{
    Camera camera{};
};

// Brackets the draws of a render-to-texture pass. The host renders every bracketed run before the
// frame's own draws (see renderHostFrame), so a pass can be sampled by any draw of the same frame.
struct TargetDraw
{
    std::string name;
    uint32_t width = 0, height = 0;
    bool begin = false;
};

struct TextureDefinition
{
    TextureData texture;
    uint64_t revision = 0;
    // Host thread only: g_uploadEpoch when this definition's revision was last found uploaded in the renderer, so a
    // later frame referencing the same definition skips the name lookups (see ensureTexture).
    mutable uint64_t readyEpoch = 0;
    mutable uint32_t hdAsked = 0;      // host thread: 1 + the number of evictions when its HD picture was asked for
    mutable uint64_t readyRelease = 0; // host thread: g_releaseCount up to which the names released are known not to be this one
};

using Draw = std::variant<MeshDraw, TransientMeshDraw, WorldLineDraw, ScreenDraw, ClearDraw, CameraDraw, TargetDraw, SharedMeshDraw>;

struct Frame
{
    Camera camera{};
    Camera recordedCamera{};
    ClearColor clear{};
    std::vector<Draw> draws;
    bool hasTargets = false;
    bool wantsShown = false; // samples the picture on the screen (kShownPicture)
    // Definitions this frame references, kept alive until it is consumed. The producer appends each
    // texture at most once per frame (see retainTexture); the host builds a name index when it
    // consumes the frame.
    std::vector<std::shared_ptr<const TextureDefinition>> textures;
    uint64_t sequence = 0;
    uint32_t release = 0; // the game frame that drew it (g_ps2FrameRelease), for the display's pacing; 0 = none
#if defined(PS2X_P3FES_FRAME_TRACE)
    p3fes_frame_trace::Handle trace;
    std::vector<p3fes_frame_trace::Origin> drawOrigins;
#endif
};

// Threading. The guest game thread is the only producer (beginFrame ... endFrame, defineMesh,
// defineTexture, retireTexture); the presentation thread only swaps in the finished frame. So the
// frame under construction and the texture table are producer-private and are touched without a
// lock. g_mutex guards what both sides read or write: g_pending, g_meshDefinitions (written by the
// producer, copied by the host once per mesh), g_retiredTextures and g_statePool.
std::atomic<bool> g_active{false};
std::atomic<bool> g_hostPresentationPaused{false};
std::atomic<int> g_widescreen{0};
// Bumped by setActive(false) and shutdownHost; the producer drops its private state on the next call.
std::atomic<uint32_t> g_resetEpoch{0};
std::mutex g_mutex;
std::atomic<unsigned> g_submittedFrames{0u}, g_supersededFrames{0u};
std::optional<Frame> g_pending;
// Shared so that neither side copies a mesh (vertex/index arrays) while holding g_mutex: the producer
// builds the shared copy before taking the lock, the host copies the pointer.
std::unordered_map<MeshId, std::shared_ptr<const MeshData>> g_meshDefinitions;
std::unordered_map<std::string, std::weak_ptr<const TextureDefinition>> g_retiredTextures;
struct RetiredMesh
{
    MeshId id = 0;
    uint64_t sequence = 0; // last frame that may draw it
};
std::vector<RetiredMesh> g_retiredMeshes; // guarded by g_mutex
std::optional<std::vector<MeshId>> g_skipRequest; // guarded by g_mutex, taken by the host
std::vector<MeshDrawState> g_statePool;
std::vector<std::vector<Matrix4>> g_palettePool; // the same for palettes of SharedMeshDraw
std::atomic<uint32_t> g_textureDefinitionCount{0};
constexpr size_t kStatePoolLimit = 512;

// Producer-private state.
struct TextureEntry
{
    std::shared_ptr<const TextureDefinition> definition; // null once retired and not redefined
    uint64_t retainedSequence = 0; // frame sequence for which `slot` is valid
    uint32_t slot = 0;             // index into the building frame's `textures`
};
Frame g_building;
bool g_buildingOpen = false;
// Render-to-texture bracket being recorded: the display camera to restore at its end, and a flag
// that makes the next setCamera record even when it equals the display camera.
bool g_targetOpen = false;
bool g_forceCameraRecord = false;
Camera g_cameraBeforeTarget{};
uint64_t g_cameraEpoch = 1; // see cameraEpoch()
float g_targetWidth = 0.0f, g_targetHeight = 0.0f;
uint64_t g_sequence = 0;
uint32_t g_producerEpoch = 0;
size_t g_lastFrameDrawCount = 0;
std::unordered_map<std::string, TextureEntry> g_textureDefinitions;
std::vector<std::string> g_retiredEntryNames;
// Direct-mapped front for g_textureDefinitions keyed by the name's bytes (names of up to 15 chars, which
// is every name prepareNativeRasterTexture generates in practice): skips hashing and the bucket walk.
// Entries point at map nodes, which are stable until erased; every erase clears this cache.
struct NameCacheSlot
{
    uint64_t key0 = 0, key1 = 0;
    TextureEntry *entry = nullptr;
};
NameCacheSlot g_nameCache[256];
// Bumped whenever TextureEntry nodes may have been erased (clearNameCache is called before every erase or clear of
// g_textureDefinitions): retained-draw plans that hold entry pointers are valid only for the generation they were made in.
uint64_t g_textureTableGen = 1;
void clearNameCache()
{
    for (NameCacheSlot &slot : g_nameCache) slot = {};
    ++g_textureTableGen;
}
std::vector<MeshDrawState> g_stateStock;
std::vector<std::vector<Matrix4>> g_paletteStock;
// stockDrawState() bookkeeping: the state handed out is the back of g_stateStock (g_stockLent) or g_lentScratch.
// A producer reset that arrives while the stock's back is lent clears the stock when the loan ends.
MeshDrawState g_lentScratch;
bool g_stockLent = false;
bool g_stockClearPending = false;
// Direct-mapped MeshId -> material count of its definition, so a draw does not walk g_meshDefinitions
// (hash, bucket, node, vector header: four dependent loads) just to learn there is nothing to retain.
// Definitions are never replaced; retireMesh clears the slot of the one it erases and syncProducer clears all.
struct MaterialCountSlot
{
    MeshId id = 0;
    uint32_t count = 0;
    bool valid = false;
};
MaterialCountSlot g_materialCountCache[256];

// Host-thread-only state.
std::unique_ptr<Renderer> g_renderer;
std::unordered_set<MeshId> g_uploaded;
std::unordered_map<std::string, uint64_t> g_uploadedTextures;
uint64_t g_uploadEpoch = 1; // bumped when all uploaded textures are gone (invalidates readyEpoch)
// The last names removed from the renderer. A definition that was ready stays ready unless its name is among those removed
// since; looking all 350 up again after every retired letter cost 2 to 3 ms per frame while a menu scrolled.
std::array<std::string, 64> g_releaseLog;
uint64_t g_releaseCount = 0;
std::optional<Frame> g_hostFrame;
// Open-addressed name -> definition index over g_hostFrame->textures (later duplicates win).
std::vector<const TextureDefinition *> g_hostTextureIndex;
std::vector<const TextureDefinition *> g_hostTextureList;
uint32_t g_errors = 0;
bool g_textureUploadLogged = false;
bool g_textureUpdateLogged = false;
uint64_t g_presentedFrames = 0, g_textureUploads = 0, g_textureDeletes = 0;
uint32_t g_lastFrameDraws = 0, g_lastFrameMeshes = 0, g_lastFrameColorClearsAfterMesh = 0;
Camera g_lastFrameCamera{};

bool resourceDiagOn()
{
    static const bool enabled = [] {
        const char *value = std::getenv("P3FES_RESOURCE_DIAG");
        return value && *value == '1';
    }();
    return enabled && g_ps2Measuring.load(std::memory_order_relaxed);
}

// Host-thread timing of renderHostFrame, microseconds summed over the presented frames of one report window
// (P3FES_RESOURCE_DIAG=1; the clock is steady_clock, 1 us on the Vita).
struct HostTiming
{
    uint64_t frames = 0, total = 0;
    uint64_t prepass = 0;      // layer analysis for widescreen placement
    uint64_t preload = 0;      // texture index + texture uploads
    uint64_t targets = 0;      // render-to-texture passes
    uint64_t beginFrame = 0;   // backend beginFrame (acquire, clear)
    uint64_t meshes = 0;       // mesh / transient mesh / world line replays, ensure + draw
    uint64_t screenEnsure = 0, screenPlace = 0, screenDraw = 0; // screen draws: texture check, placement, backend call
    uint64_t other = 0;        // clear, camera
    uint64_t endFrame = 0;     // backend endFrame (swap)
    uint64_t post = 0;         // hand-back, retire, report
    uint64_t postFree = 0;     // of which dropping the frame (draw vectors and names)
    uint64_t meshEnsure = 0, meshPatch = 0, meshBackend = 0; // inside meshes: ensureMesh, colour-override copy, g_renderer->drawMesh
    uint32_t screenDraws = 0, meshDraws = 0, screenVertices = 0;
};
HostTiming g_timing;
inline uint64_t nowUs()
{
#if defined(PLATFORM_VITA)
    return sceKernelGetProcessTimeWide();
#else
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}
// Producer-side lock that reports how long it waited for g_mutex to the frame histogram
// (PS2X_FRAME_HIST=1, EeScheduler.cpp); a plain lock_guard otherwise.
extern "C" void ps2xFrameHistAddLock(uint64_t us);
extern "C" int ps2xFrameHistEnabled();
struct ProducerLock
{
    std::unique_lock<std::mutex> lock;
    ProducerLock()
    {
        static const bool timed = ps2xFrameHistEnabled() != 0;
        if (!timed) { lock = std::unique_lock<std::mutex>(g_mutex); return; }
        const uint64_t start = nowUs();
        lock = std::unique_lock<std::mutex>(g_mutex);
        ps2xFrameHistAddLock(nowUs() - start);
    }
};
void clockCostProbe()
{
    static bool done = false;
    if (done) return;
    done = true;
    volatile uint64_t sink = 0;
    const uint64_t a = nowUs();
    for (int i = 0; i < 2000; ++i) sink = sink + nowUs();
    const uint64_t b = nowUs();
    for (int i = 0; i < 2000; ++i) sink = sink + static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    const uint64_t c = nowUs();
    std::fprintf(stderr, "[native-host] clock cost: nowUs=%.3f us, steady_clock=%.3f us\n", (b - a) / 2000.0, (c - b) / 2000.0);
}

void reportResources()
{
    if (!resourceDiagOn()) return;
    using Clock = std::chrono::steady_clock;
    static auto last = Clock::now();
    static uint64_t frames = 0, uploads = 0;
    const auto now = Clock::now();
    const double seconds = std::chrono::duration<double>(now - last).count();
    if (seconds < 5.0) return;
    // The lock only covers reading the size: printing under it blocked the game thread for the length of the log
    // write (10-40 ms to ux0:) every five seconds.
    size_t retiredCount = 0;
    {
        std::lock_guard lock(g_mutex);
        retiredCount = g_retiredTextures.size();
    }
    std::fprintf(stderr, "[native-present] fps=%.2f uploads=%llu deletes=%llu textures=%u pending-retire=%u\n",
        (g_presentedFrames - frames) / seconds,
        static_cast<unsigned long long>(g_textureUploads - uploads),
        static_cast<unsigned long long>(g_textureDeletes), static_cast<unsigned>(g_textureDefinitionCount.load(std::memory_order_relaxed)), static_cast<unsigned>(retiredCount));
    std::fprintf(stderr,
        "[native-frame] draws=%u meshes=%u color-clears-after-mesh=%u matrices=%u pos=%.3f,%.3f,%.3f z=%.6f,%.6f,%.6f\n",
        g_lastFrameDraws, g_lastFrameMeshes, g_lastFrameColorClearsAfterMesh,
        g_lastFrameCamera.useMatrices ? 1u : 0u,
        g_lastFrameCamera.position[0], g_lastFrameCamera.position[1], g_lastFrameCamera.position[2],
        g_lastFrameCamera.projection[10], g_lastFrameCamera.projection[11], g_lastFrameCamera.projection[14]);
    frames = g_presentedFrames; uploads = g_textureUploads; last = now;
    const HostTiming &t = g_timing;
    if (t.frames)
    {
        const double n = static_cast<double>(t.frames);
        const double sd = std::max<double>(t.screenDraws, 1.0);
        std::fprintf(stderr,
            "[native-host] frames=%llu total=%.2fms prepass=%.2f preload=%.2f targets=%.2f begin=%.2f meshes=%.2f(%.1f draws) "
            "screen=%.2f(%.1f draws, %.0f verts) other=%.2f end=%.2f post=%.2f(free %.2f) | per screen draw us: ensure=%.1f place=%.1f backend=%.1f\n",
            static_cast<unsigned long long>(t.frames), t.total / n / 1000.0, t.prepass / n / 1000.0, t.preload / n / 1000.0,
            t.targets / n / 1000.0, t.beginFrame / n / 1000.0, t.meshes / n / 1000.0, t.meshDraws / n,
            (t.screenEnsure + t.screenPlace + t.screenDraw) / n / 1000.0, t.screenDraws / n, t.screenVertices / n,
            t.other / n / 1000.0, t.endFrame / n / 1000.0, (t.post + t.postFree) / n / 1000.0, t.postFree / n / 1000.0,
            t.screenEnsure / sd, t.screenPlace / sd, t.screenDraw / sd);
        std::fprintf(stderr, "[native-host] meshes split: ensure=%.2f patch-copy=%.2f backend-drawMesh=%.2f ms/frame\n",
                     t.meshEnsure / n / 1000.0, t.meshPatch / n / 1000.0, t.meshBackend / n / 1000.0);
    }
    if (g_renderer)
    {
        std::fputs(p3fes_hd_textures::report(*g_renderer).c_str(), stderr);
        const std::string backend = g_renderer->drainDiagReport();
        if (!backend.empty()) std::fputs(backend.c_str(), stderr);
    }
    g_timing = {};
}

// Producer side, while a frame is being recorded. A resource may be destroyed by the game before
// this frame reaches the graphics thread, so the frame keeps its own reference to every definition
// it uses. A name already retained in this frame costs one hash lookup and no allocation; a
// redefinition of the name since then replaces the retained definition (latest wins).
void retainTexture(const std::string &name)
{
    if (name.empty()) return;
    TextureEntry *cachedEntry = nullptr;
    NameCacheSlot *slot = nullptr;
    uint64_t key[2] = {0, 0};
    if (name.size() <= 15)
    {
        // A string of up to 15 chars owns at least 16 readable bytes (inline buffer, or a heap block
        // whose capacity exceeds 15), so two fixed 8-byte loads are safe; mask off what is past the end.
        const size_t size = name.size();
        std::memcpy(&key[0], name.data(), 8);
        std::memcpy(&key[1], name.data() + 8, 8);
        if (size < 8)
        {
            key[0] &= (1ull << (8 * size)) - 1;
            key[1] = 0;
        }
        else
            key[1] &= size == 8 ? 0ull : (1ull << (8 * (size - 8))) - 1;
        slot = &g_nameCache[((key[0] * 0x9E3779B97F4A7C15ull) ^ (key[1] * 0xC2B2AE3D27D4EB4Full)) >> 56];
        if (slot->entry && slot->key0 == key[0] && slot->key1 == key[1])
            cachedEntry = slot->entry;
    }
    if (!cachedEntry)
    {
        const auto found = g_textureDefinitions.find(name);
        if (found == g_textureDefinitions.end()) return;
        cachedEntry = &found->second;
        if (slot) *slot = {key[0], key[1], cachedEntry};
    }
    if (!cachedEntry->definition) return;
    TextureEntry &entry = *cachedEntry;
    if (entry.retainedSequence == g_building.sequence)
    {
        auto &held = g_building.textures[entry.slot];
        if (held != entry.definition) held = entry.definition;
        return;
    }
    entry.retainedSequence = g_building.sequence;
    entry.slot = static_cast<uint32_t>(g_building.textures.size());
    g_building.textures.push_back(entry.definition);
}

// The entry retainTexture resolves `name` to, or null (no entry for it yet). Same lookups as retainTexture.
TextureEntry *findTextureEntry(const std::string &name)
{
    if (name.empty()) return nullptr;
    if (name.size() <= 15)
    {
        uint64_t key[2] = {0, 0};
        const size_t size = name.size();
        std::memcpy(&key[0], name.data(), 8);
        std::memcpy(&key[1], name.data() + 8, 8);
        if (size < 8)
        {
            key[0] &= (1ull << (8 * size)) - 1;
            key[1] = 0;
        }
        else
            key[1] &= size == 8 ? 0ull : (1ull << (8 * (size - 8))) - 1;
        NameCacheSlot &slot = g_nameCache[((key[0] * 0x9E3779B97F4A7C15ull) ^ (key[1] * 0xC2B2AE3D27D4EB4Full)) >> 56];
        if (slot.entry && slot.key0 == key[0] && slot.key1 == key[1]) return slot.entry;
        const auto found = g_textureDefinitions.find(name);
        if (found == g_textureDefinitions.end()) return nullptr;
        slot = {key[0], key[1], &found->second};
        return &found->second;
    }
    const auto found = g_textureDefinitions.find(name);
    return found == g_textureDefinitions.end() ? nullptr : &found->second;
}

// retainTexture for an entry that is already known (the body that follows the lookup there).
inline void retainEntry(TextureEntry &entry)
{
    if (!entry.definition) return;
    if (entry.retainedSequence == g_building.sequence)
    {
        auto &held = g_building.textures[entry.slot];
        if (held != entry.definition) held = entry.definition;
        return;
    }
    entry.retainedSequence = g_building.sequence;
    entry.slot = static_cast<uint32_t>(g_building.textures.size());
    g_building.textures.push_back(entry.definition);
}

// A draw state kept by the producer (makeRetainedState) with the texture entries its names resolve to, so that
// re-submitting it each frame does not hash the names again.
struct RetainedState : MeshDrawState
{
    explicit RetainedState(const MeshDrawState &state) : MeshDrawState(state) {}
    struct Item
    {
        TextureEntry *entry;
        const std::string *name;
    };
    mutable uint64_t planGen = 0;     // g_textureTableGen the plan was made for (0: none yet)
    mutable bool planUsable = false;  // false: the plain retainPasses path is used
    mutable std::vector<Item> plan;
};

void retainMaterials(const MeshData &mesh, size_t first = 0)
{
    for (size_t i = first; i < mesh.materials.size(); ++i)
        retainTexture(mesh.materials[i].textureName);
}

void retainPasses(const MeshDrawState &state)
{
    for (const auto &name : state.materialTextures) retainTexture(name);
    for (const auto &pass : state.materialDualPasses)
        if (pass.enabled) retainTexture(pass.textureName);
    for (const auto &pass : state.materialEnvPasses)
        if (pass.enabled) retainTexture(pass.textureName);
}

// Drops private state left over from a previous activation (setActive(false) / shutdownHost).
void syncProducer()
{
    const uint32_t epoch = g_resetEpoch.load(std::memory_order_acquire);
    if (epoch == g_producerEpoch) return;
    g_producerEpoch = epoch;
    g_building = {};
    g_buildingOpen = false;
    g_targetOpen = g_forceCameraRecord = false;
    ++g_cameraEpoch;
    clearNameCache();
    g_textureDefinitions.clear();
    g_retiredEntryNames.clear();
    if (g_stockLent) g_stockClearPending = true; else g_stateStock.clear();
    g_paletteStock.clear();
    for (MaterialCountSlot &slot : g_materialCountCache) slot = {};
    g_textureDefinitionCount.store(0, std::memory_order_relaxed);
    // The tables are emptied under the lock but destroyed after it (freeing the meshes takes a while).
    std::unordered_map<MeshId, std::shared_ptr<const MeshData>> oldMeshes;
    std::unordered_map<std::string, std::weak_ptr<const TextureDefinition>> oldRetired;
    std::vector<MeshDrawState> oldPool;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        oldMeshes.swap(g_meshDefinitions);
        oldRetired.swap(g_retiredTextures);
        oldPool.swap(g_statePool);
        g_palettePool.clear();
    }
}

// P3FES_CUT_STATEPOOL=0: only MeshDraw states go back to the producer's pool (the previous behaviour). By default the
// states of transient meshes (particle tanks, dynamic geometry) are recycled too: without it every such draw built
// a fresh state, 5 vector allocations each.
static bool g_cutsEnabled = true; // setCutsEnabled(); producer thread only
bool recycleTransientStates()
{
    static const bool on = [] { const char *v = std::getenv("P3FES_CUT_STATEPOOL"); return !v || *v != '0'; }();
    return on && g_cutsEnabled;
}

// Resets a drawn state for reuse while keeping its vectors' storage.
void resetForReuse(MeshDrawState &state)
{
#define P3FES_KEEP_VECTORS(X) \
    X(materialSamplers) X(materialTextures) X(materialColors) X(materialUvTransforms) \
    X(materialDualPasses) X(materialEnvPasses) X(materialBlends) X(directionalLights) \
    X(localLights)
#define X(name) auto name = std::move(state.name);
    P3FES_KEEP_VECTORS(X)
#undef X
    auto palette = std::move(state.skinPalette);
    state = MeshDrawState{};
    state.skinPalette = std::move(palette);
#define X(name) name.clear(); state.name = std::move(name);
    P3FES_KEEP_VECTORS(X)
#undef X
#undef P3FES_KEEP_VECTORS
}

#if defined(PS2X_P3FES_FRAME_TRACE)
void recordDrawOrigin()
{
    if (g_building.trace)
        g_building.drawOrigins.push_back(p3fes_frame_trace::origin());
}

const std::string *firstTexture(const MeshDrawState &state)
{
    for (const auto &name : state.materialTextures)
        if (!name.empty()) return &name;
    for (const auto &pass : state.materialDualPasses)
        if (pass.enabled && !pass.textureName.empty()) return &pass.textureName;
    for (const auto &pass : state.materialEnvPasses)
        if (pass.enabled && !pass.textureName.empty()) return &pass.textureName;
    return nullptr;
}

p3fes_frame_trace::DrawInfo drawInfo(const Frame &frame, const Draw &draw, uint32_t index)
{
    p3fes_frame_trace::DrawInfo info;
    info.index = index;
    if (index < frame.drawOrigins.size()) info.origin = frame.drawOrigins[index];
    const std::string *textureName = nullptr;
    if (const auto *mesh = std::get_if<MeshDraw>(&draw))
    {
        info.kind = "mesh";
        textureName = firstTexture(mesh->state);
    }
    else if (const auto *shared = std::get_if<SharedMeshDraw>(&draw))
    {
        info.kind = "mesh";
        textureName = firstTexture(*shared->state);
    }
    else if (const auto *transient = std::get_if<TransientMeshDraw>(&draw))
    {
        info.kind = "transient-mesh";
        textureName = firstTexture(transient->state);
        if (!textureName)
            for (const auto &material : transient->mesh.materials)
                if (!material.textureName.empty()) { textureName = &material.textureName; break; }
    }
    else if (const auto *lines = std::get_if<WorldLineDraw>(&draw))
    {
        info.kind = "world-lines";
        if (!lines->textureName.empty()) textureName = &lines->textureName;
    }
    else if (const auto *screen = std::get_if<ScreenDraw>(&draw))
    {
        info.kind = screen->lines ? "screen-lines" : "screen-triangles";
        if (!screen->textureName.empty()) textureName = &screen->textureName;
        info.sourceWidth = screen->sourceWidth;
        info.sourceHeight = screen->sourceHeight;
        info.vertices = screen->vertices;
        info.state = screen->state;
    }
    else if (std::holds_alternative<ClearDraw>(draw)) info.kind = "clear";
    else if (std::holds_alternative<TargetDraw>(draw)) info.kind = "target";
    else info.kind = "camera";

    if (textureName)
    {
        info.texture = *textureName;
        for (auto it = frame.textures.rbegin(); it != frame.textures.rend(); ++it)
            if ((*it)->texture.name == *textureName)
            {
                info.textureWidth = (*it)->texture.width;
                info.textureHeight = (*it)->texture.height;
                info.textureRevision = (*it)->revision;
                break;
            }
    }
    return info;
}
#endif

void collectRetiredTextures()
{
    std::vector<std::string> released;
    {
        std::lock_guard lock(g_mutex);
        for (auto it = g_retiredTextures.begin(); it != g_retiredTextures.end();)
        {
            if (it->second.expired())
            {
                released.push_back(it->first);
                it = g_retiredTextures.erase(it);
            }
            else ++it;
        }
    }
    for (const auto &name : released)
    {
        if (g_renderer) g_renderer->removeTexture(name);
        g_uploadedTextures.erase(name);
        g_releaseLog[g_releaseCount++ % g_releaseLog.size()] = name;
        ++g_textureDeletes;
    }
}

std::vector<MeshId> &skippedMeshes()
{
    // P3FES_SKIP_MESH=<hex id>[,<hex id>...]: leave those meshes out (to find which draw paints what).
    static std::vector<MeshId> ids = [] {
        std::vector<MeshId> list;
        if (const char *text = std::getenv("P3FES_SKIP_MESH"))
            for (const char *cursor = text; *cursor;)
            {
                char *end = nullptr;
                const unsigned long long id = std::strtoull(cursor, &end, 16);
                if (end == cursor) break;
                list.push_back(id);
                cursor = *end == ',' ? end + 1 : end;
            }
        return list;
    }();
    return ids;
}

// Deletes the GPU copies of retired meshes that `frame` and the frames after it cannot draw.
void collectRetiredMeshes(const Frame &frame)
{
    static std::vector<MeshId> released; // host thread only
    released.clear();
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        size_t kept = 0;
        for (const RetiredMesh &mesh : g_retiredMeshes)
            if (mesh.sequence < frame.sequence)
                released.push_back(mesh.id);
            else
                g_retiredMeshes[kept++] = mesh;
        g_retiredMeshes.resize(kept);
        if (g_skipRequest)
        {
            skippedMeshes() = std::move(*g_skipRequest);
            g_skipRequest.reset();
        }
    }
    for (const MeshId id : released)
        if (g_uploaded.erase(id) != 0u)
            g_renderer->removeMesh(id);
}

// ---- Frame diagnostics -------------------------------------------------------------------------
// P3FES_FRAME_DIAG=<seconds>[,<seconds>...]: that many seconds after the first presented frame,
// log the frame's screen-space draws ("[p3fes-frame]" lines) and save the finished picture as
// frame-<seconds>.p3fb next to the log (ux0:data/p3fes/ on the Vita, where it is copied from the
// displayed framebuffer, so it shows what the hardware produced).
struct FrameDiag
{
    bool dump = false, capture = false;
};
std::vector<double> g_diagTimes;
size_t g_diagNext = 0;
int g_diagLabel = 0;
std::chrono::steady_clock::time_point g_diagStart{};

// On demand: create the (empty) file capture.req next to the log, e.g. over FTP while the game runs.
// It is looked for once a second; the frame is saved as frame-<n>.p3fb (n counts up from 1000) and
// the request file is removed.
bool captureRequested(uint64_t presentedFrames)
{
    if (presentedFrames % 30u != 0u)
        return false;
#if defined(PLATFORM_VITA)
    const char *request = "ux0:data/p3fes/capture.req";
#else
    const char *request = "capture.req";
#endif
    FILE *file = std::fopen(request, "rb");
    if (!file)
        return false;
    std::fclose(file);
    std::remove(request);
    static int label = 1000;
    g_diagLabel = label++;
    return true;
}

// Live request: write the draw lists of the next few frames to the log, every tenth frame, without pictures.
std::atomic<int> g_liveDumps{0};
std::atomic<int> g_liveShot{-1}; // live request `shot`

FrameDiag frameDiagFor(uint64_t presentedFrames)
{
    if (presentedFrames % 10u == 0u && g_liveDumps.load(std::memory_order_relaxed) > 0)
    {
        g_diagLabel = 2000 + g_liveDumps.fetch_sub(1, std::memory_order_relaxed);
        return {true, false};
    }
    if (g_liveShot.load(std::memory_order_relaxed) >= 0)
    {
        g_diagLabel = g_liveShot.exchange(-1, std::memory_order_relaxed);
        return {false, true};
    }
    if (captureRequested(presentedFrames))
        return {true, true};
    static const bool enabled = [] {
        const char *value = std::getenv("P3FES_FRAME_DIAG");
        if (!value || !*value) return false;
        for (const char *cursor = value; *cursor;)
        {
            char *end = nullptr;
            const double seconds = std::strtod(cursor, &end);
            if (end == cursor) break;
            g_diagTimes.push_back(seconds);
            cursor = *end == ',' ? end + 1 : end;
        }
        return !g_diagTimes.empty();
    }();
    if (!enabled || g_diagNext >= g_diagTimes.size())
        return {};
    const auto now = std::chrono::steady_clock::now();
    if (presentedFrames == 0u || g_diagStart.time_since_epoch().count() == 0)
        g_diagStart = now;
    if (std::chrono::duration<double>(now - g_diagStart).count() < g_diagTimes[g_diagNext])
        return {};
    g_diagLabel = static_cast<int>(g_diagTimes[g_diagNext]);
    ++g_diagNext;
    return {true, true};
}

std::string capturePath()
{
    char path[512];
#if defined(PLATFORM_VITA)
    std::snprintf(path, sizeof(path), "ux0:data/p3fes/frame-%d.p3fb", g_diagLabel);
#else
    // P3FES_CAPTURE_DIR: where desktop runs put their captures (several benches can run at once).
    const char *directory = std::getenv("P3FES_CAPTURE_DIR");
    std::snprintf(path, sizeof(path), "%s%sframe-%d.p3fb", directory ? directory : "", directory ? "/" : "", g_diagLabel);
#endif
    return path;
}

void dumpFrame(const Frame &frame, const std::function<std::string(const ScreenDraw &, size_t)> &placementOf)
{
    std::fprintf(stderr, "[p3fes-frame] t=%d sequence=%llu draws=%u targets=%d\n", g_diagLabel,
                 static_cast<unsigned long long>(frame.sequence), static_cast<unsigned>(frame.draws.size()), frame.hasTargets ? 1 : 0);
    uint32_t index = 0;
    size_t slot = static_cast<size_t>(-1);
    for (const Draw &draw : frame.draws)
    {
        ++slot;
        if (const auto *screen = std::get_if<ScreenDraw>(&draw))
        {
            float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
            float z0 = 1e9f, z1 = -1e9f;
            for (const ScreenVertex &v : screen->vertices)
            {
                x0 = std::min(x0, v.x); x1 = std::max(x1, v.x); y0 = std::min(y0, v.y); y1 = std::max(y1, v.y);
                u0 = std::min(u0, v.u); u1 = std::max(u1, v.u); v0 = std::min(v0, v.v); v1 = std::max(v1, v.v);
                z0 = std::min(z0, v.z); z1 = std::max(z1, v.z);
            }
            uint32_t tw = 0, th = 0;
            for (auto it = frame.textures.rbegin(); it != frame.textures.rend(); ++it)
                if ((*it)->texture.name == screen->textureName)
                {
                    tw = (*it)->texture.width;
                    th = (*it)->texture.height;
                    break;
                }
            const ScreenDrawState &s = screen->state;
            const auto &c = screen->vertices.empty() ? std::array<std::uint8_t, 4>{} : screen->vertices[0].color;
            std::fprintf(stderr,
                "[p3fes-frame] %u screen%s n=%u src=%gx%g xy=%.1f,%.1f..%.1f,%.1f z=%.5f..%.5f uv=%.4f,%.4f..%.4f,%.4f "
                "tex=%s %ux%u blend=%u depth=%d/%d/%u atest=%d/%u/%u afail=%u clamp=%d%d linear=%d fog=%d rgba=%u,%u,%u,%u aonly=%d place=%s by=%s\n",
                index, screen->lines ? "-lines" : "", static_cast<unsigned>(screen->vertices.size()), screen->sourceWidth, screen->sourceHeight,
                x0, y0, x1, y1, z0, z1, u0, v0, u1, v1, screen->textureName.c_str(), tw, th,
                static_cast<unsigned>(s.blend), s.depthTest ? 1 : 0, s.depthWrite ? 1 : 0,
                static_cast<unsigned>(s.depthFunction), s.alphaTest.enabled ? 1 : 0, s.alphaTest.function,
                s.alphaTest.reference, static_cast<unsigned>(s.alphaFailAction), s.clampU ? 1 : 0, s.clampV ? 1 : 0,
                s.linearFilter ? 1 : 0, s.fog.enabled ? 1 : 0, c[0], c[1], c[2], c[3], s.alphaOnlyWrite ? 1 : 0,
                (placementOf ? placementOf(*screen, slot) : std::string()).c_str(), ownerName(screen->owner).c_str());
        }
        else if (const auto *target = std::get_if<TargetDraw>(&draw))
            std::fprintf(stderr, "[p3fes-frame] %u target %s %s %ux%u\n", index, target->begin ? "begin" : "end",
                         target->name.c_str(), target->width, target->height);
        else if (const auto *mesh = std::get_if<MeshDraw>(&draw))
        {
            const std::string *name = nullptr;
            for (const auto &texture : mesh->state.materialTextures)
                if (!texture.empty()) { name = &texture; break; }
            {
                // Per material: colour alpha, blend pair and the alpha range of its texture.
                const MeshDrawState &st = mesh->state;
                std::fprintf(stderr, "[p3fes-frame] %u mesh-materials atest=%d/%u/%u cull=%u ambient=%.2f,%.2f,%.2f dir=%u local=%u pos=%.0f,%.0f,%.0f:", index,
                             st.alphaTest.enabled ? 1 : 0, st.alphaTest.function, st.alphaTest.reference,
                             static_cast<unsigned>(st.cullMode), st.ambientLight[0], st.ambientLight[1], st.ambientLight[2],
                             static_cast<unsigned>(st.directionalLights.size()), static_cast<unsigned>(st.localLights.size()),
                             mesh->model[12], mesh->model[13], mesh->model[14]);
                for (size_t m = 0; m < st.materialTextures.size() && m < 6u; ++m)
                {
                    unsigned lo = 255u, hi = 0u, w = 0u, h = 0u;
                    for (auto it = frame.textures.rbegin(); it != frame.textures.rend(); ++it)
                        if ((*it)->texture.name == st.materialTextures[m])
                        {
                            const auto rgba = (*it)->texture.expanded().rgba;
                            for (size_t i = 3; i < rgba.size(); i += 4)
                            {
                                lo = std::min<unsigned>(lo, rgba[i]);
                                hi = std::max<unsigned>(hi, rgba[i]);
                            }
                            w = (*it)->texture.width;
                            h = (*it)->texture.height;
                            break;
                        }
                    std::fprintf(stderr, " [%s %ux%u a=%u..%u col-a=%u blend=%u/%u]", st.materialTextures[m].c_str(), w, h, lo, hi,
                                 m < st.materialColors.size() ? st.materialColors[m][3] : 999u,
                                 m < st.materialBlends.size() && st.materialBlends[m].enabled ? st.materialBlends[m].src : 0u,
                                 m < st.materialBlends.size() && st.materialBlends[m].enabled ? st.materialBlends[m].dst : 0u);
                }
                std::fprintf(stderr, "\n");
            }
            std::fprintf(stderr, "[p3fes-frame] %u mesh %llX tex=%s mats=%u lit=%d blend=%d depth=%d/%d skin=%u\n", index,
                         static_cast<unsigned long long>(mesh->id), name ? name->c_str() : "-",
                         static_cast<unsigned>(mesh->state.materialTextures.size()), mesh->state.lightingEnabled ? 1 : 0,
                         mesh->state.blendEnabled ? 1 : 0, mesh->state.depthTest ? 1 : 0,
                         mesh->state.depthWrite ? 1 : 0, static_cast<unsigned>(mesh->state.skinPalette.size()));
        }
        else if (const auto *shared = std::get_if<SharedMeshDraw>(&draw))
        {
            const MeshDrawState &st = *shared->state;
            const std::string *name = nullptr;
            for (const auto &texture : st.materialTextures)
                if (!texture.empty()) { name = &texture; break; }
            std::fprintf(stderr, "[p3fes-frame] %u mesh %llX (retained) tex=%s mats=%u lit=%d blend=%d depth=%d/%d colors-override=%u pos=%.0f,%.0f,%.0f\n", index,
                         static_cast<unsigned long long>(shared->id), name ? name->c_str() : "-", static_cast<unsigned>(st.materialTextures.size()),
                         st.lightingEnabled ? 1 : 0, st.blendEnabled ? 1 : 0, st.depthTest ? 1 : 0, st.depthWrite ? 1 : 0,
                         static_cast<unsigned>(shared->colorCount), shared->model[12], shared->model[13], shared->model[14]);
        }
        else if (const auto *transient = std::get_if<TransientMeshDraw>(&draw))
        {
            const std::string *name = nullptr;
            for (const auto &texture : transient->state.materialTextures)
                if (!texture.empty()) { name = &texture; break; }
            if (!name)
                for (const auto &material : transient->mesh.materials)
                    if (!material.textureName.empty()) { name = &material.textureName; break; }
            std::fprintf(stderr, "[p3fes-frame] %u transient n=%u tex=%s blend=%d depth=%d/%d\n", index,
                         static_cast<unsigned>(transient->mesh.vertices.size()), name ? name->c_str() : "-",
                         transient->state.blendEnabled ? 1 : 0, transient->state.depthTest ? 1 : 0,
                         transient->state.depthWrite ? 1 : 0);
        }
        else if (const auto *clear = std::get_if<ClearDraw>(&draw))
            std::fprintf(stderr, "[p3fes-frame] %u clear color=%d depth=%d rgba=%u,%u,%u,%u\n", index,
                         clear->colorBuffer ? 1 : 0, clear->depthBuffer ? 1 : 0, clear->color.r, clear->color.g,
                         clear->color.b, clear->color.a);
        else if (std::holds_alternative<CameraDraw>(draw))
            std::fprintf(stderr, "[p3fes-frame] %u camera\n", index);
        else
            std::fprintf(stderr, "[p3fes-frame] %u world-lines\n", index);
        ++index;
    }
}

bool g_rendererCapture = false;
void requestCapture()
{
    g_rendererCapture = g_renderer->captureNextFrame(capturePath());
}

void finishCapture()
{
#if defined(PLATFORM_VITA)
    if (g_rendererCapture)
        return;
    // Copy what the display is showing: this is the picture the hardware produced, independent of
    // the GL layer.
    sceDisplayWaitVblankStartMulti(2);
    SceDisplayFrameBuf shown{};
    shown.size = sizeof(shown);
    if (sceDisplayGetFrameBuf(&shown, SCE_DISPLAY_SETBUF_NEXTFRAME) < 0 || !shown.base)
    {
        std::fprintf(stderr, "[p3fes-frame] capture: no display framebuffer\n");
        return;
    }
    const std::string path = capturePath();
    FILE *file = std::fopen(path.c_str(), "wb");
    if (!file)
        std::fprintf(stderr, "[p3fes-frame] capture: cannot create %s\n", path.c_str());
    else
    {
        const uint32_t header[2] = {static_cast<uint32_t>(shown.width), static_cast<uint32_t>(shown.height)};
        std::fwrite("P3FB", 1, 4, file);
        std::fwrite(header, sizeof(uint32_t), 2, file);
        // Copy out of display memory first and write once: writing row by row straight from the display
        // buffer stalled the render thread for good when the game thread was reading files (seen in battle).
        std::vector<uint8_t> copy(static_cast<size_t>(shown.width) * shown.height * 4u);
        for (uint32_t y = 0; y < shown.height; ++y)
            std::memcpy(copy.data() + static_cast<size_t>(y) * shown.width * 4u,
                        static_cast<const uint8_t *>(shown.base) + static_cast<size_t>(y) * shown.pitch * 4u,
                        static_cast<size_t>(shown.width) * 4u);
        std::fwrite(copy.data(), 1, copy.size(), file);
        std::fclose(file);
        std::fprintf(stderr, "[p3fes-frame] capture %s %ux%u format=%u\n", path.c_str(), shown.width, shown.height,
                     shown.pixelformat);
    }
#endif
}

bool ensureRenderer()
{
    if (!g_renderer)
        g_renderer = createPlatformRenderer();
    if (!g_renderer)
        return false;
    std::string error;
    if (!g_renderer->open(960, 544, "Persona 3 FES native", error))
    {
        if (g_errors++ < 4u)
            std::fprintf(stderr, "[p3fes-native] host renderer open failed: %s\n", error.c_str());
        return false;
    }
    return true;
}

bool ensureMesh(MeshId id)
{
    if (g_uploaded.find(id) != g_uploaded.end())
        return true;

    std::shared_ptr<const MeshData> meshPtr;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        const auto found = g_meshDefinitions.find(id);
        if (found == g_meshDefinitions.end())
            return false;
        meshPtr = found->second;
    }
    const MeshData &mesh = *meshPtr;
    std::string error;
    if (!g_renderer->uploadMesh(id, mesh, error))
    {
        if (g_errors++ < 8u)
            std::fprintf(stderr, "[p3fes-native] host mesh upload failed: %s\n", error.c_str());
        return false;
    }
    g_uploaded.insert(id);
    return true;
}

const TextureDefinition *findHostTexture(std::string_view name)
{
    if (g_hostTextureIndex.empty()) return nullptr;
    const size_t mask = g_hostTextureIndex.size() - 1;
    for (size_t i = std::hash<std::string_view>{}(name) & mask;; i = (i + 1) & mask)
    {
        const TextureDefinition *entry = g_hostTextureIndex[i];
        if (!entry) return nullptr;
        if (entry->texture.name == name) return entry;
    }
}

// Sprites that follow the 3-D world: a small texture magnified several times. Those pictures stay as they are.
bool magnified(const ScreenDraw &screen, const TextureData &texture)
{
    float x0 = screen.vertices[0].x, x1 = x0, y0 = screen.vertices[0].y, y1 = y0;
    for (const ScreenVertex &v : screen.vertices)
        x0 = std::min(x0, v.x), x1 = std::max(x1, v.x), y0 = std::min(y0, v.y), y1 = std::max(y1, v.y);
    return texture.width >= 2u && texture.height >= 2u && x1 - x0 >= 4.0f * static_cast<float>(texture.width) && y1 - y0 >= 4.0f * static_cast<float>(texture.height);
}

// Before a screen draw: whether it may show the HD picture (p3fes_hd_textures.h), which is asked for the first time it is needed.
void chooseHd(const ScreenDraw &screen, bool haze)
{
    bool wanted = !haze && !screen.textureName.empty() && !screen.vertices.empty() && screen.textureName.compare(0, 3, "rt.") != 0;
    const TextureDefinition *definition = wanted ? findHostTexture(screen.textureName) : nullptr;
    wanted = definition && !magnified(screen, definition->texture);
    if (wanted)
    {
        const uint32_t now = 1u + g_renderer->hdUse().evictions;
        if (definition->hdAsked != now)
        {
            const bool first = definition->hdAsked == 0u;
            definition->hdAsked = now;
            const auto state = g_renderer->hdState(screen.textureName);
            if (state != p3fes::native_renderer::Renderer::HdState::None)
            {
                if (first)
                    p3fes_hd_textures::shown(screen.textureName, state == p3fes::native_renderer::Renderer::HdState::There);
            }
            else
                for (const auto &held : g_hostFrame->textures)
                    if (held.get() == definition)
                    {
                        p3fes_hd_textures::ask(*g_renderer, std::shared_ptr<const TextureData>(held, &held->texture));
                        break;
                    }
        }
    }
    g_renderer->setHdForScreen(wanted);
}

// For the collection of the 2-D art (p3fes_hd_textures.h): what draws each texture of this frame. `world` names the haze; other sprites of
// the scene are known by their size.
template <class World> void noteTextureUses(const Frame &frame, const World &world)
{
    using p3fes_hd_textures::Use;
    static std::unordered_set<const TextureDefinition *> onScreen;
    onScreen.clear();
    const auto mesh = [](const std::string &name) {
        if (const TextureDefinition *definition = name.empty() ? nullptr : findHostTexture(name))
            p3fes_hd_textures::noteUse(definition->texture, Use::Mesh, {});
    };
    const auto meshState = [&](const MeshDrawState &state) {
        for (const auto &name : state.materialTextures) mesh(name);
        for (const auto &pass : state.materialDualPasses) mesh(pass.textureName);
        for (const auto &pass : state.materialEnvPasses) mesh(pass.textureName);
    };
    bool inTarget = false;
    for (size_t slot = 0; slot < frame.draws.size(); ++slot)
    {
        const Draw &draw = frame.draws[slot];
        if (const auto *target = std::get_if<TargetDraw>(&draw))
            inTarget = target->begin;
        else if (const auto *plain = std::get_if<MeshDraw>(&draw))
            meshState(plain->state);
        else if (const auto *shared = std::get_if<SharedMeshDraw>(&draw))
        {
            if (shared->state) meshState(*shared->state);
        }
        else if (const auto *transient = std::get_if<TransientMeshDraw>(&draw))
        {
            meshState(transient->state);
            for (const auto &material : transient->mesh.materials) mesh(material.textureName);
        }
        else if (const auto *lines = std::get_if<WorldLineDraw>(&draw))
            mesh(lines->textureName);
        else if (const auto *screen = std::get_if<ScreenDraw>(&draw); screen && !screen->textureName.empty() && !screen->vertices.empty())
        {
            const TextureDefinition *definition = findHostTexture(screen->textureName);
            if (!definition) continue;
            onScreen.insert(definition);
            p3fes_hd_textures::noteUse(definition->texture, inTarget || magnified(*screen, definition->texture) || world(slot) ? Use::World : Use::Screen, ownerName(screen->owner));
        }
    }
    for (const TextureDefinition *definition : g_hostTextureList) // what is left hangs on a mesh whose draws do not name it
        if (definition && onScreen.count(definition) == 0u)
            p3fes_hd_textures::noteUse(definition->texture, Use::Mesh, {});
}

// Indexes g_hostFrame->textures by name; when a name appears twice the later (newer) definition wins.
void buildHostTextureIndex()
{
    size_t capacity = 16;
    while (capacity < g_hostFrame->textures.size() * 2) capacity *= 2;
    g_hostTextureIndex.assign(capacity, nullptr);
    g_hostTextureList.clear();
    const size_t mask = capacity - 1;
    for (const auto &definition : g_hostFrame->textures)
    {
        const std::string_view name = definition->texture.name;
        size_t i = std::hash<std::string_view>{}(name) & mask;
        while (g_hostTextureIndex[i] && g_hostTextureIndex[i]->texture.name != name)
            i = (i + 1) & mask;
        if (!g_hostTextureIndex[i]) g_hostTextureList.push_back(definition.get());
        else
            for (auto &listed : g_hostTextureList)
                if (listed == g_hostTextureIndex[i]) listed = definition.get();
        g_hostTextureIndex[i] = definition.get();
    }
}

bool stillReady(const TextureDefinition &definition)
{
    if (definition.readyEpoch != g_uploadEpoch || g_releaseCount - definition.readyRelease > g_releaseLog.size())
        return false;
    for (; definition.readyRelease != g_releaseCount; ++definition.readyRelease)
        if (g_releaseLog[definition.readyRelease % g_releaseLog.size()] == definition.texture.name)
        {
            definition.readyEpoch = 0u;
            return false;
        }
    return true;
}

void markReady(const TextureDefinition &definition)
{
    definition.readyEpoch = g_uploadEpoch;
    definition.readyRelease = g_releaseCount;
}

bool ensureTexture(const std::string &name)
{
    if (name.empty())
        return true;

    const TextureDefinition *definition = nullptr;
    bool updating = false;
    {
        if (!g_hostFrame) return false;
        definition = findHostTexture(name);
        if (!definition)
            return false;
        if (stillReady(*definition))
            return true;
        const auto uploaded = g_uploadedTextures.find(name);
        if (uploaded != g_uploadedTextures.end() && uploaded->second == definition->revision)
        {
            markReady(*definition);
            return true;
        }
        updating = uploaded != g_uploadedTextures.end();
    }

    std::string error;
    if (!g_renderer->uploadTexture(definition->texture, error))
    {
        if (g_errors++ < 8u)
            std::fprintf(stderr, "[p3fes-native] host texture upload failed: %s\n", error.c_str());
        return false;
    }
    g_uploadedTextures[name] = definition->revision;
    markReady(*definition);
    ++g_textureUploads;
    if (!g_textureUploadLogged)
    {
        g_textureUploadLogged = true;
        std::fprintf(stderr, "[p3fes-native] host texture upload active: %s %ux%u\n",
                     name.c_str(), definition->texture.width, definition->texture.height);
    }
    if (updating && !g_textureUpdateLogged)
    {
        g_textureUpdateLogged = true;
        std::fprintf(stderr, "[p3fes-native] host texture in-place update active: %s %ux%u\n",
                     name.c_str(), definition->texture.width, definition->texture.height);
    }
    return true;
}
} // namespace

void setActive(bool active)
{
    g_active.store(active, std::memory_order_release);
    ps2x::gs::setPrimitiveRasterSuppressed(active);
    if (!active)
    {
        // The producer drops its private frame/texture state at its next call.
        g_resetEpoch.fetch_add(1u, std::memory_order_acq_rel);
        std::lock_guard<std::mutex> lock(g_mutex);
        g_pending.reset();
    }
}

bool active()
{
    return g_active.load(std::memory_order_acquire);
}

void setHostPresentationPaused(bool paused)
{
    const bool wasPaused = g_hostPresentationPaused.exchange(paused, std::memory_order_acq_rel);
    if (paused != wasPaused)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        // Drop a frame recorded on the other side of the presentation mode
        // switch. During Sofdec the producer keeps ending frames so its command
        // memory stays bounded, but those frames must never be replayed after
        // the software-display path hands control back to vitaGL.
        g_pending.reset();
    }
}

MeshDrawState acquireDrawState(bool keepPoseStorage)
{
    if (!active())
        return {};
    syncProducer();
    if (g_stateStock.empty())
        return {};
    MeshDrawState state = std::move(g_stateStock.back());
    g_stateStock.pop_back();
    if (!keepPoseStorage) state.skinPalette.clear();
    return state;
}

std::vector<Matrix4> acquirePalette()
{
    std::vector<Matrix4> palette;
    if (active())
    {
        syncProducer();
        if (!g_paletteStock.empty())
        {
            palette.swap(g_paletteStock.back());
            g_paletteStock.pop_back();
        }
    }
    return palette;
}

MeshDrawState &stockDrawState()
{
    if (active())
    {
        syncProducer();
        if (!g_stateStock.empty())
        {
            g_stockLent = true;
            g_stateStock.back().skinPalette.clear();
            return g_stateStock.back();
        }
    }
    g_stockLent = false;
    return g_lentScratch;
}

// Ends the loan of stockDrawState(): the state was moved from (or is abandoned).
static void finishLentState()
{
    if (g_stockLent)
    {
        g_stateStock.pop_back();
        g_stockLent = false;
    }
    else
        g_lentScratch = MeshDrawState{};
    if (g_stockClearPending)
    {
        g_stockClearPending = false;
        g_stateStock.clear();
    }
}

void dropStockDrawState()
{
    finishLentState();
}

void beginFrame(const Camera &camera, ClearColor clear)
{
    if (!active())
        return;
    syncProducer();
    if (g_buildingOpen)
        return;
    // Forget textures that were retired and not redefined (their entries only existed so a frame
    // that retained them could still be addressed by name).
    for (const std::string &name : g_retiredEntryNames)
    {
        const auto found = g_textureDefinitions.find(name);
        if (found != g_textureDefinitions.end() && !found->second.definition)
        {
            clearNameCache();
            g_textureDefinitions.erase(found);
        }
    }
    g_retiredEntryNames.clear();
    if (g_paletteStock.size() < 64)
    {
        std::vector<std::vector<Matrix4>> taken;
        {
            ProducerLock lock;
            taken.swap(g_palettePool);
        }
        for (auto &palette : taken)
            g_paletteStock.emplace_back().swap(palette);
    }
    // Reuse the drawn states the host handed back: one lock per frame, none per draw.
    if (g_stateStock.size() < 64)
    {
        std::vector<MeshDrawState> taken;
        {
            ProducerLock lock;
            taken.swap(g_statePool);
        }
        for (MeshDrawState &state : taken)
            g_stateStock.push_back(std::move(state));
    }
    g_building = {};
    g_building.draws.reserve(g_lastFrameDrawCount + 16u);
    g_building.camera = camera;
    g_building.recordedCamera = camera;
    g_building.clear = clear;
    g_building.sequence = ++g_sequence;
    g_targetOpen = g_forceCameraRecord = false;
    ++g_cameraEpoch;
#if defined(PS2X_P3FES_FRAME_TRACE)
    g_building.trace = p3fes_frame_trace::beginFrame(g_building.sequence);
#endif
    g_buildingOpen = true;
}

// Camera::operator== is a chain of ~40 float compares; this runs for every draw and the answer is
// almost always "same". Bitwise-identical data is equal (barring NaN, where recording one camera
// draw less changes nothing), so test that with a few block compares and only fall back to the
// member-wise comparison, which also treats -0.0 and 0.0 as equal, when the bits differ.
// P3FES_CUT_CAMERA=0 restores the memcmp calls (newlib's memcmp on the Vita compares byte by byte for the odd 41-byte
// head: ~1000 instructions per call of this function, once per atomic) and the per-draw setCamera call.
static bool cutCameraEnabled()
{
    static const bool on = [] { const char *v = std::getenv("P3FES_CUT_CAMERA"); return !v || *v != '0'; }();
    return on && g_cutsEnabled;
}
// Equal bytes, compared a 32-bit word at a time (no alignment assumed).
static inline bool bytesEqualWords(const void *x, const void *y, size_t bytes)
{
    const unsigned char *a = static_cast<const unsigned char *>(x), *b = static_cast<const unsigned char *>(y);
    size_t i = 0;
    for (; i + 4 <= bytes; i += 4)
    {
        uint32_t wa, wb;
        std::memcpy(&wa, a + i, 4);
        std::memcpy(&wb, b + i, 4);
        if (wa != wb) return false;
    }
    for (; i < bytes; ++i)
        if (a[i] != b[i]) return false;
    return true;
}
bool sameCamera(const Camera &a, const Camera &b)
{
    static_assert(offsetof(Camera, view) == offsetof(Camera, useMatrices) + 4u &&
                      offsetof(Camera, projection) == offsetof(Camera, view) + 64u &&
                      sizeof(Camera) == offsetof(Camera, projection) + 64u,
                  "Camera layout assumed by sameCamera");
    if (cutCameraEnabled())
    {
        if (bytesEqualWords(&a, &b, offsetof(Camera, useMatrices) + 1u) &&
            bytesEqualWords(a.view.data(), b.view.data(), 128u))
            return true;
    }
    else if (std::memcmp(&a, &b, offsetof(Camera, useMatrices) + 1u) == 0 &&
             std::memcmp(a.view.data(), b.view.data(), 128u) == 0)
        return true;
    return a == b;
}

uint64_t cameraEpoch()
{
    return g_cameraEpoch;
}

void setCutsEnabled(bool enabled)
{
    g_cutsEnabled = enabled;
}

bool setCameraWouldBeNoop(const Camera &camera)
{
    if (!active())
        return true;
    return !g_buildingOpen || (!g_forceCameraRecord && sameCamera(g_building.recordedCamera, camera));
}

void setCamera(const Camera &camera)
{
    if (!active())
        return;
    syncProducer();
    if (!g_buildingOpen || (!g_forceCameraRecord && sameCamera(g_building.recordedCamera, camera)))
        return;
    g_forceCameraRecord = false;
#if defined(PS2X_P3FES_FRAME_TRACE)
    recordDrawOrigin();
#endif
    g_building.draws.emplace_back(CameraDraw{camera});
    g_building.recordedCamera = camera;
    ++g_cameraEpoch;
}

void clear(ClearColor clear, bool colorBuffer, bool depthBuffer)
{
    if (!active() || (!colorBuffer && !depthBuffer))
        return;
    syncProducer();
    if (g_buildingOpen)
    {
#if defined(PS2X_P3FES_FRAME_TRACE)
        recordDrawOrigin();
#endif
        g_building.draws.emplace_back(ClearDraw{clear, colorBuffer, depthBuffer});
    }
}

bool beginTextureTarget(const std::string &name, uint32_t width, uint32_t height)
{
    if (!active() || name.empty() || !width || !height)
        return false;
    syncProducer();
    if (!g_buildingOpen || g_targetOpen)
        return false;
#if defined(PS2X_P3FES_FRAME_TRACE)
    recordDrawOrigin();
#endif
    g_building.draws.emplace_back(TargetDraw{name, width, height, true});
    g_targetWidth = static_cast<float>(width);
    g_targetHeight = static_cast<float>(height);
    g_building.hasTargets = true;
    g_cameraBeforeTarget = g_building.recordedCamera;
    g_forceCameraRecord = true;
    ++g_cameraEpoch;
    g_targetOpen = true;
    return true;
}

void endTextureTarget()
{
    if (!active())
        return;
    syncProducer();
    if (!g_buildingOpen || !g_targetOpen)
        return;
#if defined(PS2X_P3FES_FRAME_TRACE)
    recordDrawOrigin();
#endif
    g_building.draws.emplace_back(TargetDraw{{}, 0u, 0u, false});
    // The host skips the bracket when it replays the display pass, so the display camera state is
    // the one recorded before it.
    g_building.recordedCamera = g_cameraBeforeTarget;
    g_forceCameraRecord = false;
    ++g_cameraEpoch;
    g_targetOpen = false;
}

bool inTextureTarget()
{
    return g_targetOpen;
}

void setWidescreen(int mode)
{
    g_widescreen.store(mode, std::memory_order_relaxed);
}

void defineMesh(MeshId id, const MeshData &mesh)
{
    if (!active())
        return;
    syncProducer();
    // Producer is the only writer, so existence can be checked without the lock; the copy is made outside it.
    if (g_meshDefinitions.find(id) != g_meshDefinitions.end())
        return;
    auto shared = std::make_shared<const MeshData>(mesh);
    ProducerLock lock;
    g_meshDefinitions.try_emplace(id, std::move(shared));
}

void defineMeshShared(MeshId id, std::shared_ptr<const MeshData> mesh)
{
    if (!active())
        return;
    syncProducer();
    if (g_meshDefinitions.find(id) != g_meshDefinitions.end())
        return;
    ProducerLock lock;
    g_meshDefinitions.try_emplace(id, std::move(mesh));
}

void logFrames(int count)
{
    g_liveDumps.store(count, std::memory_order_relaxed);
}

void requestShot(int number)
{
    g_liveShot.store(number, std::memory_order_relaxed);
}

void setSkippedMeshes(std::vector<MeshId> ids)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_skipRequest = std::move(ids);
}

void retireMesh(MeshId id)
{
    syncProducer();
    const auto found = g_meshDefinitions.find(id);
    if (found == g_meshDefinitions.end())
        return;
    for (MaterialCountSlot &slot : g_materialCountCache)
        if (slot.valid && slot.id == id) slot = {};
    std::shared_ptr<const MeshData> released = std::move(found->second); // freed after the lock
    ProducerLock lock;
    g_meshDefinitions.erase(found);
    g_retiredMeshes.push_back({id, g_sequence});
}

namespace
{
struct FramebufferTexture { uint32_t texWidth, texHeight, srcWidth, srcHeight; uint64_t snapshotFrame; };
std::unordered_map<std::string, FramebufferTexture> g_framebufferTextures; // under g_mutex
std::atomic<bool> g_anyFramebufferTexture{false};
const bool g_fbPerDraw = [] { const char *v = std::getenv("P3FES_FB_TEXTURE_EVERY"); return v && *v == '1'; }();
}

void markFramebufferTexture(const std::string &name, uint32_t texWidth, uint32_t texHeight, uint32_t srcWidth, uint32_t srcHeight)
{
    if (!active() || name.empty())
        return;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_framebufferTextures.try_emplace(name, FramebufferTexture{texWidth, texHeight, srcWidth, srcHeight, ~0ull});
    g_anyFramebufferTexture.store(true, std::memory_order_release);
}

void defineTexture(const TextureData &texture, uint64_t revision)
{
    if (!active() || texture.name.empty())
        return;
    // Placeholders are defined again for every draw: look before copying.
    syncProducer();
    const auto found = g_textureDefinitions.find(texture.name);
    if (found == g_textureDefinitions.end() || !found->second.definition || found->second.definition->revision != revision)
        defineTexture(TextureData(texture), revision);
}

void defineTexture(TextureData &&texture, uint64_t revision)
{
    if (!active() || texture.name.empty())
        return;
    syncProducer();
    const auto found = g_textureDefinitions.find(texture.name);
    if (found != g_textureDefinitions.end() && found->second.definition &&
        found->second.definition->revision == revision)
        return;
    const std::string name = texture.name;
    auto definition = std::make_shared<TextureDefinition>(TextureDefinition{std::move(texture), revision});
    if (found != g_textureDefinitions.end())
        found->second.definition = std::move(definition);
    else
    {
        g_textureDefinitions[name].definition = std::move(definition);
        g_textureDefinitionCount.store(static_cast<uint32_t>(g_textureDefinitions.size()),
                                       std::memory_order_relaxed);
    }
}

void retireTexture(const std::string &name)
{
    syncProducer();
    const auto found = g_textureDefinitions.find(name);
    if (found == g_textureDefinitions.end() || !found->second.definition) return;
    {
        ProducerLock lock;
        g_retiredTextures[name] = found->second.definition;
    }
    // Keep the entry (without a definition) until the next frame starts: a frame being recorded may
    // already hold a slot for this name, and a redefinition must be able to replace it in place.
    found->second.definition.reset();
    g_retiredEntryNames.push_back(name);
}

void drawMesh(MeshId id, const Matrix4 &model, MeshDrawState state)
{
    if (!active())
        return;
    syncProducer();
    if (g_buildingOpen)
    {
        // Producer-side read of the mesh table: only this thread inserts into it, the host only reads.
        // The host binds state.materialTextures[i] for every material it covers (an empty entry
        // included) and the mesh's own texture name only past the end of that vector, so only those
        // materials need their definition retained.
        MaterialCountSlot &slot = g_materialCountCache[((id * 0x9E3779B97F4A7C15ull) >> 56) & 255u];
        if (!slot.valid || slot.id != id)
        {
            const auto mesh = g_meshDefinitions.find(id);
            slot = mesh != g_meshDefinitions.end()
                ? MaterialCountSlot{id, static_cast<uint32_t>(mesh->second->materials.size()), true}
                : MaterialCountSlot{};
        }
        if (slot.valid && state.materialTextures.size() < slot.count)
        {
            const auto mesh = g_meshDefinitions.find(id);
            if (mesh != g_meshDefinitions.end()) retainMaterials(*mesh->second, state.materialTextures.size());
        }
        retainPasses(state);
#if defined(PS2X_P3FES_FRAME_TRACE)
        recordDrawOrigin();
#endif
        // Build in place: avoids materialising a MeshDraw and moving it into the variant.
        g_building.draws.emplace_back(std::in_place_type<MeshDraw>, id, model, std::move(state));
    }
}

void drawMeshFromStock(MeshId id, const Matrix4 &model)
{
    MeshDrawState &state = g_stockLent ? g_stateStock.back() : g_lentScratch;
    if (active())
    {
        syncProducer();
        if (g_buildingOpen)
        {
            // Same recording as drawMesh.
            MaterialCountSlot &slot = g_materialCountCache[((id * 0x9E3779B97F4A7C15ull) >> 56) & 255u];
            if (!slot.valid || slot.id != id)
            {
                const auto mesh = g_meshDefinitions.find(id);
                slot = mesh != g_meshDefinitions.end()
                    ? MaterialCountSlot{id, static_cast<uint32_t>(mesh->second->materials.size()), true}
                    : MaterialCountSlot{};
            }
            if (slot.valid && state.materialTextures.size() < slot.count)
            {
                const auto mesh = g_meshDefinitions.find(id);
                if (mesh != g_meshDefinitions.end()) retainMaterials(*mesh->second, state.materialTextures.size());
            }
            retainPasses(state);
#if defined(PS2X_P3FES_FRAME_TRACE)
            recordDrawOrigin();
#endif
            g_building.draws.emplace_back(std::in_place_type<MeshDraw>, id, model, std::move(state));
        }
    }
    finishLentState();
}

void DrawLight::applyTo(MeshDrawState &state) const
{
    state.lightingEnabled = lightingEnabled;
    state.ambientLight = ambientLight;
    state.directionalLights = directionalLights;
    state.localLights = localLights;
    state.fog = fog;
}

std::shared_ptr<const MeshDrawState> makeRetainedState(const MeshDrawState &state)
{
    return std::make_shared<const RetainedState>(state);
}

void drawMeshShared(MeshId id, const Matrix4 &model, const std::shared_ptr<const MeshDrawState> &state, const uint32_t *colors, uint32_t colorCount,
                    std::vector<Matrix4> *palette, const std::shared_ptr<const DrawLight> &light, const std::shared_ptr<const DrawUv> &uv)
{
    if (!active() || !state)
        return;
    syncProducer();
    if (g_buildingOpen)
    {
        // Same recording as drawMesh, with the retained state: its textures are retained for this frame as for any
        // other draw (the frame keeps a reference to the definition each name resolves to now).
        const RetainedState &retained = static_cast<const RetainedState &>(*state); // only makeRetainedState makes these
        if (retained.planGen != g_textureTableGen)
        {
            retained.planGen = g_textureTableGen;
            retained.plan.clear();
            retained.planUsable = false;
            const auto mesh = g_meshDefinitions.find(id);
            if (mesh != g_meshDefinitions.end() && retained.materialTextures.size() >= mesh->second->materials.size())
            {
                retained.planUsable = true;
                for (const auto &name : retained.materialTextures)
                    if (!name.empty()) retained.plan.push_back({findTextureEntry(name), &name});
                for (const auto &pass : retained.materialDualPasses)
                    if (pass.enabled && !pass.textureName.empty()) retained.plan.push_back({findTextureEntry(pass.textureName), &pass.textureName});
                for (const auto &pass : retained.materialEnvPasses)
                    if (pass.enabled && !pass.textureName.empty()) retained.plan.push_back({findTextureEntry(pass.textureName), &pass.textureName});
            }
        }
        if (retained.planUsable)
        {
            for (RetainedState::Item &item : retained.plan)
            {
                if (!item.entry)
                {
                    // no entry when the plan was made: look again (the texture may be defined by now)
                    item.entry = findTextureEntry(*item.name);
                    if (!item.entry) continue;
                }
                retainEntry(*item.entry);
            }
        }
        else
        {
            MaterialCountSlot &slot = g_materialCountCache[((id * 0x9E3779B97F4A7C15ull) >> 56) & 255u];
            if (!slot.valid || slot.id != id)
            {
                const auto mesh = g_meshDefinitions.find(id);
                slot = mesh != g_meshDefinitions.end()
                    ? MaterialCountSlot{id, static_cast<uint32_t>(mesh->second->materials.size()), true}
                    : MaterialCountSlot{};
            }
            if (slot.valid && state->materialTextures.size() < slot.count)
            {
                const auto mesh = g_meshDefinitions.find(id);
                if (mesh != g_meshDefinitions.end()) retainMaterials(*mesh->second, state->materialTextures.size());
            }
            retainPasses(*state);
        }
#if defined(PS2X_P3FES_FRAME_TRACE)
        recordDrawOrigin();
#endif
        g_building.draws.emplace_back(std::in_place_type<SharedMeshDraw>, id, model, state, colors, colorCount, light, uv);
        if (palette)
            std::get<SharedMeshDraw>(g_building.draws.back()).palette.swap(*palette);
    }
}

void drawTransientMesh(MeshData mesh, const Matrix4 &model, MeshDrawState state)
{
    if (!active() || mesh.vertices.empty())
        return;
    syncProducer();
    if (g_buildingOpen)
    {
        retainMaterials(mesh);
        retainPasses(state);
#if defined(PS2X_P3FES_FRAME_TRACE)
        recordDrawOrigin();
#endif
        g_building.draws.emplace_back(TransientMeshDraw{std::move(mesh), model, std::move(state)});
    }
}

void drawWorldLines(std::vector<Vertex> vertices, const Matrix4 &model,
                    std::string textureName, MeshDrawState state)
{
    if (!active() || vertices.size() < 2u)
        return;
    syncProducer();
    if (g_buildingOpen)
    {
        retainTexture(textureName);
        retainPasses(state);
#if defined(PS2X_P3FES_FRAME_TRACE)
        recordDrawOrigin();
#endif
        g_building.draws.emplace_back(WorldLineDraw{std::move(vertices), model, std::move(textureName), std::move(state)});
    }
}

static bool g_pinnedRight = false; // game thread
static bool g_projectedScreen = false;
static const uint8_t *g_guestMemory = nullptr;
static std::mutex g_ownerMutex;
static std::map<uint32_t, std::string> g_ownerNames; // for the log
void setGuestMemory(const uint8_t *ram)
{
    g_guestMemory = ram;
}
static uint32_t g_messageNow = 0u, g_messageNowDraws = 0u;
static uint32_t g_lettersNow = 0u, g_boxNow = 0u;
static bool g_dateNow = false, g_saveNow = false, g_choiceNow = false, g_campNow = false;
static MessageSeen g_messageLast;
MessageSeen messageSeen()
{
    return g_messageLast;
}
static void noteMessageDraw(const ScreenDraw &draw)
{
    const uint32_t owner = draw.owner;
    constexpr uint32_t kMessageTask = p3fes_hud::ownerHash("DrawMsgMng");
    constexpr uint32_t kDateTask = p3fes_hud::ownerHash("H_DayPartsDraw");
    constexpr uint32_t kAnswerDateTask = p3fes_hud::ownerHash("GojituDayPartsDraw");
    constexpr uint32_t kCampTask = p3fes_hud::ownerHash("H_CampDraw");
    // the save and load screens draw over the room, which goes on drawing below them
    constexpr uint32_t kSaveWindow = p3fes_hud::ownerHash("mcWNDProcDraw"), kSaveList = p3fes_hud::ownerHash("mcProcDraw");
    g_dateNow = g_dateNow || owner == kDateTask || owner == kAnswerDateTask;
    g_saveNow = g_saveNow || owner == kSaveWindow || owner == kSaveList;
    g_campNow = g_campNow || owner == kCampTask;
    if (owner != kMessageTask)
        return;
    const uint32_t texture = p3fes_hud::ownerHash(draw.textureName);
    if (g_messageNowDraws++ == 0u)
        g_boxNow = texture;
    g_messageNow = g_messageNow * 31u + texture;
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f;
    for (const ScreenVertex &v : draw.vertices)
        x0 = std::min(x0, v.x), x1 = std::max(x1, v.x), y0 = std::min(y0, v.y);
    if (x1 - x0 < 45.0f)
        g_lettersNow = (g_lettersNow * 31u + static_cast<uint32_t>(static_cast<int>(x0))) * 31u + static_cast<uint32_t>(static_cast<int>(y0));
    g_choiceNow = g_choiceNow || (x1 - x0 >= 80.0f && texture != g_boxNow); // the bar below the answer that is picked
}
std::string ownerName(uint32_t owner)
{
    std::lock_guard<std::mutex> lock(g_ownerMutex);
    const auto found = g_ownerNames.find(owner);
    return found == g_ownerNames.end() ? "-" : found->second;
}
static uint32_t currentOwner()
{
    if (!g_guestMemory)
        return 0u;
    uint32_t task;
    std::memcpy(&task, g_guestMemory + 0x7D2CF0u - 0x4C68u, 4u);
    if (task < 0x100000u || task > 0x1FFFF00u)
        return 0u;
    const char *name = reinterpret_cast<const char *>(g_guestMemory + task);
    static char lastName[24] = {};
    static uint32_t lastOwner = 0u;
    if (std::memcmp(name, lastName, sizeof lastName) != 0)
    {
        std::memcpy(lastName, name, sizeof lastName);
        const std::string text(name, strnlen(name, sizeof lastName));
        lastOwner = p3fes_hud::ownerHash(text);
        std::lock_guard<std::mutex> lock(g_ownerMutex);
        g_ownerNames.emplace(lastOwner, text);
    }
    return lastOwner;
}
void setPinnedRight(bool pinned)
{
    g_pinnedRight = pinned;
}

void setProjectedScreen(bool projected)
{
    g_projectedScreen = projected;
}

uint64_t screenDrawMark()
{
    if (!g_buildingOpen || g_targetOpen || g_building.draws.empty())
        return 0u;
    const auto *last = std::get_if<ScreenDraw>(&g_building.draws.back());
    if (!last || last->vertices.size() != 3u || last->lines)
        return 0u;
    return (g_building.sequence << 20u) + g_building.draws.size();
}

bool joinScreenHalf(uint64_t mark, const ScreenVertex (&half)[3])
{
    if (!active() || mark == 0u)
        return false;
    syncProducer();
    if (screenDrawMark() != mark)
        return false;
    ScreenDraw &last = std::get<ScreenDraw>(g_building.draws.back());
    if (last.pinnedRight != g_pinnedRight || last.projected != g_projectedScreen || last.owner != currentOwner())
        return false;
    last.vertices.insert(last.vertices.end(), half, half + 3);
    last.halves = true;
    return true;
}

void drawScreenTriangles(std::vector<ScreenVertex> vertices, float sourceWidth, float sourceHeight,
                         std::string textureName, ScreenDrawState state)
{
    if (!active() || vertices.empty())
        return;
#if defined(PS2X_P3FES_FRAME_TRACE)
    p3fes_frame_trace::NativeScope traceScope(p3fes_frame_trace::Stage::CommandQueue);
#endif
    syncProducer();
    if (g_buildingOpen)
    {
        retainTexture(textureName);
#if defined(PS2X_P3FES_FRAME_TRACE)
        recordDrawOrigin();
#endif
        // Screen-space draws of a render-target pass address the target's own pixels.
        if (g_targetOpen)
        {
            sourceWidth = g_targetWidth;
            sourceHeight = g_targetHeight;
        }
        g_building.draws.emplace_back(std::in_place_type<ScreenDraw>, std::move(vertices), sourceWidth, sourceHeight,
                                      std::move(textureName), state, false);
        std::get<ScreenDraw>(g_building.draws.back()).pinnedRight = g_pinnedRight;
        std::get<ScreenDraw>(g_building.draws.back()).projected = g_projectedScreen;
        std::get<ScreenDraw>(g_building.draws.back()).owner = currentOwner();
        noteMessageDraw(std::get<ScreenDraw>(g_building.draws.back()));
    }
}

void drawShownPicture(std::vector<ScreenVertex> vertices, float sourceWidth, float sourceHeight, ScreenDrawState state)
{
    if (!active() || vertices.empty())
        return;
    TextureData placeholder;
    placeholder.name = kShownPicture;
    placeholder.width = placeholder.height = 1u;
    placeholder.rgba.assign(4u, 0u);
    defineTexture(placeholder, 1u);
    state.clampU = state.clampV = true;
    drawScreenTriangles(std::move(vertices), sourceWidth, sourceHeight, kShownPicture, state);
    if (g_buildingOpen)
        g_building.wantsShown = true;
}

void drawScreenHalves(std::vector<ScreenVertex> vertices, float sourceWidth, float sourceHeight, std::string textureName,
                      const ScreenDrawState &state)
{
    if (!active() || vertices.empty())
        return;
    drawScreenTriangles(std::move(vertices), sourceWidth, sourceHeight, std::move(textureName), state);
    if (g_buildingOpen)
        std::get<ScreenDraw>(g_building.draws.back()).halves = true;
}

void drawScreenLines(std::vector<ScreenVertex> vertices, float sourceWidth, float sourceHeight,
                     std::string textureName, ScreenDrawState state)
{
    if (!active() || vertices.empty())
        return;
#if defined(PS2X_P3FES_FRAME_TRACE)
    p3fes_frame_trace::NativeScope traceScope(p3fes_frame_trace::Stage::CommandQueue);
#endif
    syncProducer();
    if (g_buildingOpen)
    {
        retainTexture(textureName);
#if defined(PS2X_P3FES_FRAME_TRACE)
        recordDrawOrigin();
#endif
        // Screen-space draws of a render-target pass address the target's own pixels.
        if (g_targetOpen)
        {
            sourceWidth = g_targetWidth;
            sourceHeight = g_targetHeight;
        }
        g_building.draws.emplace_back(std::in_place_type<ScreenDraw>, std::move(vertices), sourceWidth, sourceHeight,
                                      std::move(textureName), state, true);
        std::get<ScreenDraw>(g_building.draws.back()).pinnedRight = g_pinnedRight;
        std::get<ScreenDraw>(g_building.draws.back()).projected = g_projectedScreen;
        std::get<ScreenDraw>(g_building.draws.back()).owner = currentOwner();
        noteMessageDraw(std::get<ScreenDraw>(g_building.draws.back()));
    }
}

void endFrame()
{
    if (!active())
        return;
    g_messageLast = {g_messageNowDraws != 0u, g_messageNow, g_dateNow && !g_saveNow, g_choiceNow ? g_lettersNow | 1u : 0u, g_saveNow, g_campNow};
    g_dateNow = g_saveNow = g_choiceNow = g_campNow = false;
    g_messageNow = g_messageNowDraws = g_lettersNow = 0u;
    syncProducer();
    if (!g_buildingOpen)
        return;
#if defined(PS2X_P3FES_FRAME_TRACE)
    uint32_t meshCount = 0;
    for (const Draw &draw : g_building.draws)
        if (std::holds_alternative<MeshDraw>(draw) || std::holds_alternative<SharedMeshDraw>(draw) ||
            std::holds_alternative<TransientMeshDraw>(draw))
            ++meshCount;
    p3fes_frame_trace::endProducer(g_building.trace,
        static_cast<uint32_t>(g_building.draws.size()), meshCount,
        static_cast<uint32_t>(g_textureDefinitions.size()));
#endif
    if (g_targetOpen)
        endTextureTarget();
    g_lastFrameDrawCount = g_building.draws.size();
#if defined(PLATFORM_VITA)
    g_building.release = g_ps2FrameRelease.load(std::memory_order_acquire);
#endif
    // Latest complete frame wins. The host may present at 60 Hz while the game
    // submits at 30 Hz, so keeping only one pending frame bounds memory/latency.
    // The superseded frame (if any) is destroyed outside the lock.
    std::optional<Frame> superseded;
    {
        ProducerLock lock;
#if defined(PS2X_P3FES_FRAME_TRACE)
        // Keep the one selected diagnostic frame until the presentation thread
        // consumes it; later frames must not evict the requested capture.
        if (!g_pending || !p3fes_frame_trace::rendering(g_pending->trace))
#endif
        {
            superseded = std::move(g_pending);
            g_pending = std::move(g_building);
        }
    }
    g_submittedFrames.fetch_add(1u, std::memory_order_relaxed);
    if (superseded)
        g_supersededFrames.fetch_add(1u, std::memory_order_relaxed);
    g_building = {};
    g_buildingOpen = false;
    ++g_cameraEpoch;
    // A frame the host never presented still holds drawn states with their vectors' storage; keep
    // that storage for the producer instead of freeing it and re-allocating on the next frames.
    if (superseded)
    {
        for (Draw &draw : superseded->draws)
            if (auto *mesh = std::get_if<MeshDraw>(&draw))
            {
                if (g_stateStock.size() >= kStatePoolLimit) break;
                resetForReuse(mesh->state);
                g_stateStock.push_back(std::move(mesh->state));
            }
            else if (auto *shared = std::get_if<SharedMeshDraw>(&draw); shared && !shared->palette.empty())
            {
                if (g_paletteStock.size() < kStatePoolLimit)
                    g_paletteStock.emplace_back().swap(shared->palette);
            }
            else if (auto *transient = std::get_if<TransientMeshDraw>(&draw); transient && recycleTransientStates())
            {
                if (g_stateStock.size() >= kStatePoolLimit) break;
                resetForReuse(transient->state);
                g_stateStock.push_back(std::move(transient->state));
            }
    }
}

bool renderHostFrame()
{
    if (!active() || g_hostPresentationPaused.load(std::memory_order_acquire))
        return false;
    bool haveNewFrame = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_pending)
        {
            g_hostFrame = std::move(g_pending);
            g_pending.reset();
            haveNewFrame = true;
        }
    }
    // The display keeps showing the last swapped buffer until another one is
    // submitted. Replaying g_hostFrame here would swap the same picture at the
    // host thread's rate even when the game produced no new frame, needlessly
    // filling Vita's/Vita3K's GXM display queue.
    if (!haveNewFrame || !g_hostFrame || !ensureRenderer())
        return false;

    const Frame &frame = *g_hostFrame;
    collectRetiredMeshes(frame);
#if defined(PS2X_P3FES_FRAME_TRACE)
    const bool traceFrame = frame.trace && p3fes_frame_trace::rendering(frame.trace);
    const p3fes_frame_trace::Handle traceHandle = frame.trace;
    if (traceFrame) p3fes_frame_trace::beginRender(traceHandle);
    if (traceFrame) p3fes_frame_trace::setFrameState(traceHandle, frame.camera, frame.clear);
    const uint64_t traceUploadsBefore = g_textureUploads;
    const uint64_t traceDeletesBefore = g_textureDeletes;
#endif
    ps2_perf::Scope profile(ps2_perf::Bucket::Gs);
    const bool timing = resourceDiagOn();
    if (timing) clockCostProbe();
    const uint64_t timingStart = timing ? nowUs() : 0u;
    uint64_t timingMark = timingStart;
    const HostTiming timingBefore = timing ? g_timing : HostTiming{};
    const uint64_t uploadsBefore = g_textureUploads;
    static uint64_t lastPictureUs = 0u;
    const auto lap = [&](uint64_t &bucket) {
        if (!timing) return;
        const uint64_t now = nowUs();
        bucket += now - timingMark;
        timingMark = now;
    };
    const int widescreen = g_widescreen.load(std::memory_order_relaxed);
    g_renderer->setWidescreen(widescreen);
    // Widescreen with square-pixel 2-D: a HUD element is several draws at one Z (panel, glyphs,
    // icons), so placement is decided per Z layer from the layer's horizontal extent. A layer that
    // reaches only the left (right) edge of the 4:3 source is pinned to that edge of the screen, one
    // that reaches both (fades, vignettes, backdrops) is stretched, the rest stays centred.
    //
    // Menus cannot be placed per layer: a menu puts all of its content in one Z layer, with elements that
    // belong together on both sides of the layer's centre, and a bar or a title that touches an edge says
    // nothing about the list next to it. A layer that touches an edge and is not a compact corner element or a
    // dialogue panel (the "mixed" layers) is therefore placed draw by draw, see classifyMixedDraws: backdrops
    // and strips are stretched, art touching an edge is pinned to it, flat bars touching an edge are extended
    // to it, and everything else stays in one centred block, so that groups keep their layout.
    struct ScreenLayer
    {
        float z, x0, x1, width;
        uint32_t group = 0u;
        bool hasStrip = false; // some texture's draws span most of the width (a dialogue box, a wide panel)
        bool mixed = false;    // placed draw by draw (see above)
        float untexturedArea = 0.0f, untexturedSolidArea = 0.0f, untexturedSolidLargest = 0.0f, untexturedX0 = 1e9f, untexturedX1 = -1e9f; // draws without texture
        size_t lastSolidSlot = 0u; // the last large solid draw without texture
    };
    // Horizontal extent of the draws of one texture inside one layer.
    struct LayerTexture
    {
        float z, x0, x1;
        const std::string *name;
        float area = 0.0f;       // sum of the draws' boxes clipped to the source area (backdrop detection)
        float opaqueArea = 0.0f; // the same for draws that blend normally (not the fades and effects: additive, mask passes)
        float opaqueLargest = 0.0f; // the largest of those draws (overlapping effect quads add up to a screen too)
    };
    static std::vector<ScreenLayer> layers;
    static std::vector<LayerTexture> layerTextures;
    layers.clear();
    layerTextures.clear();
    // layerTextures are found by (z, name) through a small open-addressed table of indices.
    static std::vector<int32_t> layerTextureTable;
    static std::vector<int32_t> drawLayer, drawLayerTexture; // per frame.draws slot: index into layers / layerTextures (-1: none)
    // Per slot the placement picked by classifyMixedDraws (kMenuNone: the layer rules apply), the box of the draw.
    constexpr uint8_t kMenuNone = 0xFFu, kMenuBleedLeft = 0x20u, kMenuBleedRight = 0x40u, kMenuPlacementMask = 0x0Fu;
    static std::vector<uint8_t> drawMenu;
    static std::vector<std::array<float, 4>> drawBox; // x0, x1, y0, y1 of the draw's vertices
    // Panels of a strip texture: the connected groups of its draws (the pieces of a 9-slice box). A panel that
    // runs across the screen is the dialogue box, any other (the choice box) is an ordinary element.
    using p3fes_panels::StripPanel;
    static std::vector<StripPanel> stripPanels;
    static std::vector<int32_t> drawStripPanel; // per slot: index into stripPanels (-1: not a piece of one)
    static std::vector<int32_t> panelRoot, panelSlots;
    // Draws of different groups never decide about each other (p3fes_hud_owners.h): a layer is a depth within one group. The
    // number of the layer's (depth, group) stands for its depth below.
    static const bool byOwner = [] { const char *v = std::getenv("P3FES_WS_OWNERS"); return !v || *v != '0'; }();
    static std::vector<std::pair<float, uint32_t>> layerKeys;
    static std::vector<uint32_t> drawGroup; // per slot
    layerKeys.clear();
    const auto layerKey = [&](float depth, uint32_t group) {
        for (size_t i = 0; i < layerKeys.size(); ++i)
            if (layerKeys[i].first == depth && layerKeys[i].second == group)
                return static_cast<float>(i);
        layerKeys.emplace_back(depth, group);
        return static_cast<float>(layerKeys.size() - 1u);
    };
    // The limits count a sprite's two triangles as the game drew them.
    const auto tooMany = [&](const std::vector<int32_t> &slots, size_t limit) {
        size_t count = slots.size();
        if (2u * count <= limit)
            return false;
        for (const int32_t slot : slots)
        {
            const auto *screen = std::get_if<ScreenDraw>(&frame.draws[static_cast<size_t>(slot)]);
            count += screen && screen->halves ? 1u : 0u;
        }
        return count > limit;
    };
    layerTextureTable.assign(1024, -1);
    const auto layerTextureSlot = [&](float z, const std::string &name) {
        uint32_t zBits;
        std::memcpy(&zBits, &z, sizeof(zBits));
        return static_cast<size_t>((std::hash<std::string_view>{}(name) ^ (zBits * 2654435761u)) & (layerTextureTable.size() - 1));
    };
    const auto findLayerTextureIndex = [&](float z, const std::string &name) -> int32_t {
        for (size_t i = layerTextureSlot(z, name);; i = (i + 1) & (layerTextureTable.size() - 1))
        {
            const int32_t index = layerTextureTable[i];
            if (index < 0) return -1;
            if (layerTextures[static_cast<size_t>(index)].z == z && *layerTextures[static_cast<size_t>(index)].name == name)
                return index;
        }
    };
    bool anyMixed = false, polygonBackdrop = false, menuFrame = false;
    // The run of mesh draws that follows the menu camera (the polygon backdrop): slots [backdropFrom, backdropTo).
    size_t backdropFrom = 0u, backdropTo = 0u;
    // P3FES_WS_BACKDROP_EDGES=0: the polygon backdrop is drawn over the whole framebuffer (stretched) as before.
    // On the Vita it is off until it has been seen on the console (=1 enables it there).
    static const bool g_menuBackdropEdges = [] {
        const char *v = std::getenv("P3FES_WS_BACKDROP_EDGES");
#if defined(PLATFORM_VITA)
        return v && *v == '1';
#else
        return !v || *v != '0';
#endif
    }();
    static std::vector<int32_t> hazeSlots;
    hazeSlots.clear();
    if (widescreen == 2)
    {
        // A menu that fills the screen is one picture made by several tasks: once a frame turns out to be one, it is looked at
        // again with all tasks (but those with a fixed place) in one group.
        bool grouped = true;
    prepass:
        drawLayer.assign(frame.draws.size(), -1);
        drawLayerTexture.assign(frame.draws.size(), -1);
        drawBox.assign(frame.draws.size(), {0.0f, 0.0f, 0.0f, 0.0f});
        // A puff of heat haze or a glow in the world: its shape drawn into alpha, then the picture behind it through that
        // shape, both in the same place. They share their depth with the message box, and drift over the edges of the
        // screen: counted in, they turned its layer into a mixed one and back, and the box jumped from 16:9 to 4:3.
        const auto hazePuff = [&](const ScreenDraw &screen, size_t slot) {
            if (screen.lines || screen.vertices.size() != 6u)
                return false;
            const bool light = !screen.state.alphaOnlyWrite;
            if (light && (slot == 0u || screen.textureName.compare(0, 3, "rt.") != 0))
                return false;
            const auto sameBox = [&](size_t other) {
                const auto *draw = other < frame.draws.size() ? std::get_if<ScreenDraw>(&frame.draws[other]) : nullptr;
                if (!draw || draw->lines || draw->vertices.size() != 6u || draw->state.alphaOnlyWrite != light ||
                    (!light && draw->textureName.compare(0, 3, "rt.") != 0))
                    return false;
                for (size_t i = 0; i < 6u; ++i)
                    if (draw->vertices[i].x != screen.vertices[i].x || draw->vertices[i].y != screen.vertices[i].y)
                        return false;
                return true;
            };
            if (sameBox(light ? slot - 1u : slot + 1u))
                return true;
            // a shape beside the screen: its picture was left out
            return !light && (std::all_of(screen.vertices.begin(), screen.vertices.end(), [](const ScreenVertex &v) { return v.x <= 0.0f; }) ||
                              std::all_of(screen.vertices.begin(), screen.vertices.end(), [&](const ScreenVertex &v) { return v.x >= screen.sourceWidth; }));
        };
        static std::vector<std::pair<int32_t, uint8_t>> fixedSlots;
        fixedSlots.clear();
        drawGroup.assign(frame.draws.size(), 0u);
        bool inTarget = false, previousDepthClear = false, depthClearPair = false;
        for (size_t slot = 0; slot < frame.draws.size(); ++slot)
        {
            const Draw &draw = frame.draws[slot];
            if (const auto *target = std::get_if<TargetDraw>(&draw))
                inTarget = target->begin;
            // The menu pass of the game starts with two depth clears in a row, and its backdrop made of polygons
            // is drawn with a camera of its own after them (the world's camera was set before).
            if (const auto *clearDraw = std::get_if<ClearDraw>(&draw))
            {
                const bool depthOnly = clearDraw->depthBuffer && !clearDraw->colorBuffer;
                depthClearPair = depthClearPair || (depthOnly && previousDepthClear && !inTarget);
                previousDepthClear = depthOnly;
                continue;
            }
            previousDepthClear = false;
            if (depthClearPair && !inTarget && std::holds_alternative<CameraDraw>(draw))
            {
                polygonBackdrop = true;
                if (backdropTo == 0u)
                {
                    size_t end = slot + 1u;
                    while (end < frame.draws.size() && (std::holds_alternative<MeshDraw>(frame.draws[end]) ||
                                                        std::holds_alternative<SharedMeshDraw>(frame.draws[end]) ||
                                                        std::holds_alternative<TransientMeshDraw>(frame.draws[end])))
                        ++end;
                    if (end > slot + 1u)
                    {
                        backdropFrom = slot + 1u;
                        backdropTo = end;
                    }
                }
            }
            const auto *screen = inTarget ? nullptr : std::get_if<ScreenDraw>(&draw);
            if (!screen || screen->vertices.empty())
                continue;
            if (screen->pinnedRight || screen->projected)
                continue; // its place is known, and it says nothing about the draws that share its layer
            const p3fes_hud::Owner owner = byOwner ? p3fes_hud::find(screen->owner) : p3fes_hud::Owner{0u, p3fes_hud::Place::Rules, 0u};
            drawGroup[slot] = owner.group;
            if (owner.place != p3fes_hud::Place::Rules)
            {
                const bool covers = owner.place == p3fes_hud::Place::Cover &&
                    std::any_of(screen->vertices.begin(), screen->vertices.end(), [](const ScreenVertex &v) { return v.x <= 0.0f; }) &&
                    std::any_of(screen->vertices.begin(), screen->vertices.end(), [&](const ScreenVertex &v) { return v.x >= screen->sourceWidth; });
                fixedSlots.emplace_back(static_cast<int32_t>(slot), static_cast<uint8_t>(owner.place == p3fes_hud::Place::Left ? Renderer::ScreenPlacement::Left :
                    owner.place == p3fes_hud::Place::Right ? Renderer::ScreenPlacement::Right : owner.place == p3fes_hud::Place::Wide ? Renderer::ScreenPlacement::Wide :
                    owner.place == p3fes_hud::Place::Cover && !covers ? Renderer::ScreenPlacement::Centre : Renderer::ScreenPlacement::Stretch));
                continue;
            }
            if (hazePuff(*screen, slot))
            {
                hazeSlots.push_back(static_cast<int32_t>(slot));
                continue;
            }
            // (the message box keeps its own layers in a menu too: a tutorial speaks over the card draw or the battle result)
            const float z = layerKey(screen->vertices[0].z, grouped || owner.group == p3fes_hud::kMessage ? owner.group : 0u);
            int32_t layerIndex = -1;
            for (size_t i = 0; i < layers.size(); ++i)
                if (layers[i].z == z)
                {
                    layerIndex = static_cast<int32_t>(i);
                    break;
                }
            if (layerIndex < 0)
            {
                layers.push_back({z, 1e9f, -1e9f, screen->sourceWidth});
                layers.back().group = owner.group;
                layerIndex = static_cast<int32_t>(layers.size() - 1);
            }
            ScreenLayer *layer = &layers[static_cast<size_t>(layerIndex)];
            int32_t textureIndex = -1;
            if (!screen->textureName.empty())
            {
                textureIndex = findLayerTextureIndex(z, screen->textureName);
                if (textureIndex < 0)
                {
                    layerTextures.push_back({z, 1e9f, -1e9f, &screen->textureName});
                    textureIndex = static_cast<int32_t>(layerTextures.size() - 1);
                    for (size_t i = layerTextureSlot(z, screen->textureName);; i = (i + 1) & (layerTextureTable.size() - 1))
                        if (layerTextureTable[i] < 0)
                        {
                            layerTextureTable[i] = textureIndex;
                            break;
                        }
                }
            }
            LayerTexture *texture = textureIndex >= 0 ? &layerTextures[static_cast<size_t>(textureIndex)] : nullptr;
            float bx0 = screen->vertices[0].x, bx1 = bx0, by0 = screen->vertices[0].y, by1 = by0;
            for (const ScreenVertex &v : screen->vertices)
            {
                bx0 = std::min(bx0, v.x); bx1 = std::max(bx1, v.x);
                by0 = std::min(by0, v.y); by1 = std::max(by1, v.y);
            }
            layer->x0 = std::min(layer->x0, bx0);
            layer->x1 = std::max(layer->x1, bx1);
            if (texture)
            {
                texture->x0 = std::min(texture->x0, bx0);
                texture->x1 = std::max(texture->x1, bx1);
            }
            drawBox[slot] = {bx0, bx1, by0, by1};
            // Coverage of the source area, for the menu backdrop test (boxes, so a tiled backdrop adds up to 100 %).
            const float cw = std::min(bx1, screen->sourceWidth) - std::max(bx0, 0.0f);
            const float ch = std::min(by1, screen->sourceHeight) - std::max(by0, 0.0f);
            for (int part = 0; part < (screen->halves ? 2 : 1) && cw > 0.0f && ch > 0.0f; ++part)
            {
                const bool normalBlend = (screen->state.blend == ScreenBlend::Alpha || screen->state.blend == ScreenBlend::Opaque) &&
                                         !screen->state.alphaOnlyWrite;
                if (texture)
                {
                    texture->area += cw * ch;
                    if (normalBlend) { texture->opaqueArea += cw * ch; texture->opaqueLargest = std::max(texture->opaqueLargest, cw * ch); }
                }
                else
                {
                    layer->untexturedArea += cw * ch;
                    if (normalBlend && screen->vertices[0].color[3] >= 0xF0u)
                    {
                        layer->untexturedSolidArea += cw * ch;
                        layer->untexturedSolidLargest = std::max(layer->untexturedSolidLargest, cw * ch);
                        if (cw * ch >= 0.3f * 640.0f * 448.0f)
                            layer->lastSolidSlot = slot;
                    }
                    layer->untexturedX0 = std::min(layer->untexturedX0, bx0);
                    layer->untexturedX1 = std::max(layer->untexturedX1, bx1);
                }
            }
            drawLayer[slot] = layerIndex;
            drawLayerTexture[slot] = textureIndex;
        }
        stripPanels.clear();
        drawStripPanel.assign(frame.draws.size(), -1);
        for (size_t textureIndex = 0; textureIndex < layerTextures.size(); ++textureIndex)
        {
            const LayerTexture &texture = layerTextures[textureIndex];
            if (!p3fes_panels::spansDialogue(texture.x0, texture.x1))
                continue;
            // the draws of this texture, joined when their boxes touch
            panelSlots.clear();
            for (size_t slot = 0; slot < frame.draws.size(); ++slot)
                if (drawLayerTexture[slot] == static_cast<int32_t>(textureIndex))
                    panelSlots.push_back(static_cast<int32_t>(slot));
            if (tooMany(panelSlots, 192u))
                continue;
            static std::vector<int32_t> rootPanel;
            p3fes_panels::appendPanels(texture.z, panelSlots, drawBox,
                                       panelRoot, rootPanel, stripPanels, drawStripPanel);
        }
        for (const StripPanel &panel : stripPanels)
            if (panel.spanning)
                for (ScreenLayer &layer : layers)
                    if (layer.z == panel.z)
                        layer.hasStrip = true;
        // A menu frame: no world shows behind the content. Either the backdrop is made of polygons (see above) or
        // a textured screen draw (several, tiled) covers the whole screen and blends normally. The fades and
        // masks that cover the screen in the field and in battle are not that.
        menuFrame = polygonBackdrop;
        for (const LayerTexture &texture : layerTextures)
            menuFrame = menuFrame || (texture.opaqueArea >= 0.7f * 640.0f * 448.0f && texture.opaqueLargest >= 0.3f * 640.0f * 448.0f && texture.x0 <= 0.15f * 640.0f && texture.x1 >= 0.85f * 640.0f);
        // A completed fade is as solid as the backdrop of the save screen, but only the corners of the HUD stay in front
        // of it (the date while a room loads). A menu puts something in the middle. Treated as a menu, the date fell
        // apart: its pieces that touch the edge were extended to it and the others stayed centred.
        const auto middleInUse = [&](size_t after) {
            for (size_t slot = after + 1u; slot < frame.draws.size(); ++slot)
                if (drawLayer[slot] >= 0 && drawGroup[slot] != p3fes_hud::kMessage /* a dialogue on the empty screen is no menu */ && drawBox[slot][0] < 440.0f && drawBox[slot][1] > 200.0f &&
                    drawBox[slot][2] < 380.0f && drawBox[slot][3] > 150.0f)
                    return true;
            return false;
        };
        for (const ScreenLayer &layer : layers) // a flat solid backdrop (the save screen); a fade is not solid until it is complete
            menuFrame = menuFrame || (layer.untexturedSolidArea >= 0.7f * 640.0f * 448.0f && layer.untexturedSolidLargest >= 0.3f * 640.0f * 448.0f && layer.untexturedX0 <= 0.15f * 640.0f && layer.untexturedX1 >= 0.85f * 640.0f &&
                                       middleInUse(layer.lastSolidSlot));
        if (menuFrame && grouped && byOwner)
        {
            grouped = false;
            anyMixed = polygonBackdrop = menuFrame = false;
            backdropFrom = backdropTo = 0u;
            layers.clear();
            layerTextures.clear();
            layerKeys.clear();
            layerTextureTable.assign(1024, -1);
            goto prepass;
        }
        for (ScreenLayer &layer : layers)
        {
            const bool left = layer.x0 <= 0.5f, right = layer.x1 >= layer.width - 0.5f;
            // the layer of the fight's panels holds the command wheel, names and bars: always several elements
            // A dialogue box keeps the rules for its panel, whatever touches the edges meanwhile. As clusters, the letters of a
            // long name fell apart ("Kenji Tomoch     ika").
            // That holds over a menu's picture as well: judged as part of it, the box shrank to 4:3 whenever a screen such
            // as the card draw came up behind it.
            const bool dialogue = layer.hasStrip && layer.group == p3fes_hud::kMessage;
            layer.mixed = ((menuFrame || (left && right)) && !dialogue) || layer.group == p3fes_hud::kFight;
            anyMixed = anyMixed || layer.mixed;
        }
        drawMenu.assign(frame.draws.size(), kMenuNone);
        for (const int32_t slot : hazeSlots) // its place comes from the widened camera
            drawMenu[static_cast<size_t>(slot)] = static_cast<uint8_t>(Renderer::ScreenPlacement::Stretch);
        for (const auto &[slot, place] : fixedSlots)
            drawMenu[static_cast<size_t>(slot)] = place;
        // The map as a whole: on its side of the screen, whatever covers the screen meanwhile
        float mapX0 = 1e9f, mapX1 = -1e9f;
        for (size_t slot = 0; slot < frame.draws.size(); ++slot)
            if (drawGroup[slot] == p3fes_hud::kMap && drawLayer[slot] >= 0)
            {
                mapX0 = std::min(mapX0, drawBox[slot][0]);
                mapX1 = std::max(mapX1, drawBox[slot][1]);
            }
        if (mapX0 < mapX1 && mapX1 < 400.0f)
            for (size_t slot = 0; slot < frame.draws.size(); ++slot)
                if (drawGroup[slot] == p3fes_hud::kMap && drawLayer[slot] >= 0)
                    drawMenu[slot] = static_cast<uint8_t>(Renderer::ScreenPlacement::Left);
        // The HELP window (p3fes_screen_panels.h): placed as one element. By its layer it touched both edges, became a
        // "mixed" one unless a strip was found in it, and the upper triangle stayed where a 4:3 screen starts.
        const auto messageDraw = [&](size_t slot) -> const ScreenDraw * {
            return drawGroup[slot] == p3fes_hud::kMessage && drawLayer[slot] >= 0 ? std::get_if<ScreenDraw>(&frame.draws[slot]) : nullptr;
        };
        bool help = false;
        for (size_t slot = 0; slot < frame.draws.size() && !help; ++slot)
            if (const ScreenDraw *screen = messageDraw(slot))
                help = p3fes_panels::isHelpCorner(drawBox[slot], screen->vertices.size(), !screen->textureName.empty());
        for (size_t slot = 0; help && slot < frame.draws.size(); ++slot)
            if (const ScreenDraw *screen = messageDraw(slot))
            {
                const p3fes_panels::Side side = p3fes_panels::helpSide(drawBox[slot], screen->vertices.size(), !screen->textureName.empty(), screen->sourceWidth);
                drawMenu[slot] = static_cast<uint8_t>(side == p3fes_panels::Side::Left ? Renderer::ScreenPlacement::Left :
                    side == p3fes_panels::Side::Right ? Renderer::ScreenPlacement::Right : Renderer::ScreenPlacement::Stretch);
            }
    }
    // Sprites that follow the 3-D world (light and glow quads): a small texture magnified several times, or a
    // render target.
    const auto isWorldSprite = [&](const ScreenDraw &screen, size_t slot) {
        if (screen.textureName.compare(0, 3, "rt.") == 0)
            return true;
        const TextureDefinition *definition = screen.textureName.empty() ? nullptr : findHostTexture(screen.textureName);
        return definition && definition->texture.width >= 2u && definition->texture.height >= 2u &&
               (drawBox[slot][1] - drawBox[slot][0]) >= 4.0f * static_cast<float>(definition->texture.width) &&
               (drawBox[slot][3] - drawBox[slot][2]) >= 4.0f * static_cast<float>(definition->texture.height);
    };
    // A digit, weekday or moon of the calendar. Its two bars and its shades are higher or have no texture.
    const auto calendarPiece = [&](const ScreenDraw &screen, size_t slot) {
        return slot < drawGroup.size() && drawGroup[slot] == p3fes_hud::kCalendar && !screen.textureName.empty() && drawBox[slot][3] - drawBox[slot][2] < 40.0f;
    };
    // Mixed layers, draw by draw (after the texture index exists: the flat-edge test reads texels).
    const auto classifyMixedDraws = [&] {
        using Placement = Renderer::ScreenPlacement;
        // Is the column of texels at the quad's left (right) side, where it meets the edge of the source area (or
        // its own end when that lies inside), one flat colour? Then the quad can be extended sideways to the
        // edge of the screen by repeating that column (a bar or a panel flush with the edge); character art and
        // lettering are not flat and are pinned to the edge instead.
        const auto flatEdge = [&](const ScreenDraw &screen, bool left) {
            const auto &v = screen.vertices;
            if (v.size() != 6u || screen.lines || screen.halves) return false;
            const TextureDefinition *definition = screen.textureName.empty() ? nullptr : findHostTexture(screen.textureName);
            if (!screen.textureName.empty() && (!definition || !definition->texture.complete())) return false;
            float xl = v[0].x, xr = v[0].x, yt = v[0].y, yb = v[0].y;
            for (const ScreenVertex &p : v)
            {
                xl = std::min(xl, p.x); xr = std::max(xr, p.x);
                yt = std::min(yt, p.y); yb = std::max(yb, p.y);
            }
            if (xr - xl < 1.0f) return false;
            float uL = 0.0f, uR = 0.0f, vTop = 0.0f, vBottom = 0.0f;
            for (const ScreenVertex &p : v)
            {
                if (std::fabs(p.x - xl) > 0.01f && std::fabs(p.x - xr) > 0.01f) return false; // not an axis-aligned quad
                if (std::fabs(p.y - yt) > 0.01f && std::fabs(p.y - yb) > 0.01f) return false;
                if (std::fabs(p.x - xl) <= 0.01f) uL = p.u; else uR = p.u;
                if (std::fabs(p.x - (left ? xl : xr)) <= 0.01f)
                {
                    if (std::fabs(p.y - yt) <= 0.01f) vTop = p.v; else vBottom = p.v;
                }
            }
            if (!definition) return true; // untextured: vertex colour only
            const float edge = left ? std::max(xl, 0.0f) : std::min(xr, screen.sourceWidth);
            const float edgeU = uL + (edge - xl) / (xr - xl) * (uR - uL);
            const TextureData &tex = definition->texture;
            const int w = static_cast<int>(tex.width), h = static_cast<int>(tex.height);
            if (w <= 0 || h <= 0 || !tex.complete()) return false;
            // Repeating the edge column is invisible when the texels next to it, further inside, are the same
            // (a bar's rows may differ from each other: its top and bottom edges are soft).
            const int px = std::clamp(static_cast<int>(edgeU * w + (left ? 0.5f : -0.5f)), 0, w - 1);
            static const bool debugFlat = std::getenv("P3FES_WS_DEBUG") != nullptr;
            const float uSign = uR >= uL ? 1.0f : -1.0f;
            const int inward = (left ? 1 : -1) * (uSign > 0.0f ? 1 : -1);
            // (a quad that maps one column of texels over its whole width is a bar the game itself stretches that way)
            const float texelsPerUnit = std::fabs(uR - uL) * static_cast<float>(w) / (xr - xl);
            const int step = std::max(1, static_cast<int>(std::lround(4.0f * texelsPerUnit)));
            int worst = texelsPerUnit * (xr - xl) <= 1.0f ? -1 : 0;
            for (int s = 0; s < 8 && worst >= 0; ++s)
            {
                const float t = (s + 0.5f) / 8.0f;
                const int py = std::clamp(static_cast<int>((vTop + (vBottom - vTop) * t) * h), 0, h - 1);
                const uint8_t *edgeTexel = tex.pixel(static_cast<size_t>(py) * w + px);
                const int pxIn = std::clamp(px + inward * step, 0, w - 1);
                const uint8_t *inner = tex.pixel(static_cast<size_t>(py) * w + pxIn);
                if (edgeTexel[3] < 24 && inner[3] < 24) continue; // two transparent texels are the same whatever their colour
                for (int c = 0; c < 4; ++c)
                    worst = std::max(worst, std::abs(static_cast<int>(edgeTexel[c]) - static_cast<int>(inner[c])));
            }
            const bool flat = worst <= 24;
            if (debugFlat)
                std::fprintf(stderr, "[p3fes-ws] flatEdge %s tex=%s %dx%d edgeU=%.4f px=%d v=%.3f..%.3f xl=%.1f xr=%.1f worst=%d -> %d\n", left ? "left" : "right",
                             screen.textureName.c_str(), w, h, edgeU, px, vTop, vBottom, xl, xr, worst, flat ? 1 : 0);
            return flat;
        };
        // Spinning art made of several pieces (the shop menu's disc: four rotated quads of one texture around one
        // centre). The box of a rotated piece changes with the angle, so the per-draw rules below (a backdrop
        // by extent, a piece touching an edge pinned to it) gave different pieces of the same disc different
        // placements, and the placement changed again as the disc turned: the disc tore along the seams of its
        // pieces, the viewports of the placements cut it with straight edges, and it flickered. The pieces
        // overlapping each other are placed as one: pinned to the edge their joint box touches (both: stretched),
        // centred otherwise. A cluster is the same on every frame of the spin: the box of the pieces
        // always reaches the same edges, as the turn is about the centre.
        static const bool placeSpinningPieces = [] { const char *v = std::getenv("P3FES_WS_SPINNING"); return !v || *v != '0'; }(); // =0: per-draw rules only
        if (menuFrame && placeSpinningPieces)
        {
            constexpr size_t kMaxPieces = 48u;
            constexpr float kJoin = 6.0f;
            static std::vector<int32_t> pieces, pieceRoot;
            pieces.clear();
            for (size_t slot = 0; slot < frame.draws.size() && pieces.size() <= kMaxPieces; ++slot)
            {
                const auto *screen = std::get_if<ScreenDraw>(&frame.draws[slot]);
                if (!screen || screen->lines || screen->halves || screen->vertices.size() != 6u || screen->textureName.empty() || drawLayer[slot] < 0 ||
                    !layers[static_cast<size_t>(drawLayer[slot])].mixed)
                    continue;
                const auto &v = screen->vertices;
                float xl = v[0].x, xr = xl, yt = v[0].y, yb = yt;
                for (const ScreenVertex &p : v)
                {
                    xl = std::min(xl, p.x); xr = std::max(xr, p.x);
                    yt = std::min(yt, p.y); yb = std::max(yb, p.y);
                }
                bool rotated = false;
                for (const ScreenVertex &p : v)
                    rotated = rotated || (std::fabs(p.x - xl) > 0.01f && std::fabs(p.x - xr) > 0.01f) ||
                              (std::fabs(p.y - yt) > 0.01f && std::fabs(p.y - yb) > 0.01f);
                if (rotated)
                    pieces.push_back(static_cast<int32_t>(slot));
            }
            if (pieces.size() >= 2u && pieces.size() <= kMaxPieces)
            {
                pieceRoot.resize(pieces.size());
                for (size_t i = 0; i < pieces.size(); ++i)
                    pieceRoot[i] = static_cast<int32_t>(i);
                const auto root = [&](int32_t i) {
                    while (pieceRoot[static_cast<size_t>(i)] != i)
                        i = pieceRoot[static_cast<size_t>(i)];
                    return i;
                };
                for (size_t i = 0; i < pieces.size(); ++i)
                    for (size_t j = i + 1; j < pieces.size(); ++j)
                    {
                        const size_t sa = static_cast<size_t>(pieces[i]), sb = static_cast<size_t>(pieces[j]);
                        const auto &a = drawBox[sa], &b = drawBox[sb];
                        if (drawLayer[sa] == drawLayer[sb] &&
                            std::get<ScreenDraw>(frame.draws[sa]).textureName == std::get<ScreenDraw>(frame.draws[sb]).textureName &&
                            a[0] <= b[1] + kJoin && b[0] <= a[1] + kJoin && a[2] <= b[3] + kJoin && b[2] <= a[3] + kJoin)
                            pieceRoot[static_cast<size_t>(root(static_cast<int32_t>(i)))] = root(static_cast<int32_t>(j));
                    }
                for (size_t i = 0; i < pieces.size(); ++i)
                {
                    const int32_t r = root(static_cast<int32_t>(i));
                    float x0 = 1e9f, x1 = -1e9f;
                    size_t members = 0u;
                    for (size_t j = 0; j < pieces.size(); ++j)
                        if (root(static_cast<int32_t>(j)) == r)
                        {
                            x0 = std::min(x0, drawBox[static_cast<size_t>(pieces[j])][0]);
                            x1 = std::max(x1, drawBox[static_cast<size_t>(pieces[j])][1]);
                            ++members;
                        }
                    if (members < 2u)
                        continue;
                    const float sw = std::get<ScreenDraw>(frame.draws[static_cast<size_t>(pieces[i])]).sourceWidth;
                    const bool touchLeft = x0 <= 0.5f, touchRight = x1 >= sw - 0.5f;
                    drawMenu[static_cast<size_t>(pieces[i])] = static_cast<uint8_t>(
                        touchLeft && touchRight ? Placement::Stretch : touchLeft ? Placement::Left : touchRight ? Placement::Right : Placement::Centre);
                }
            }
        }
        // A glow in the 3-D world made of two quads of the same box: a small texture written to alpha only, then light
        // added through that alpha. The rules below placed the untextured second quad with the backdrops and the first
        // one with the HUD, so light fell beside its mask as a pale rectangle (the Priestess calling her helpers).
        static const bool pairGlows = [] { const char *v = std::getenv("P3FES_WS_GLOW_PAIRS"); return !v || *v != '0'; }();
        if (!menuFrame && pairGlows)
            for (size_t slot = 0; slot + 1u < frame.draws.size(); ++slot)
            {
                const auto *mask = std::get_if<ScreenDraw>(&frame.draws[slot]);
                const auto *light = std::get_if<ScreenDraw>(&frame.draws[slot + 1u]);
                if (!mask || !light || !mask->state.alphaOnlyWrite || light->state.blend != ScreenBlend::DestinationAlphaAdditive ||
                    mask->textureName.empty() || !light->textureName.empty() || mask->vertices.empty() || light->vertices.empty() ||
                    drawLayer[slot] < 0 || drawLayer[slot + 1u] < 0)
                    continue;
                const auto &a = drawBox[slot], &b = drawBox[slot + 1u];
                if (std::fabs(a[0] - b[0]) < 0.1f && std::fabs(a[1] - b[1]) < 0.1f && std::fabs(a[2] - b[2]) < 0.1f && std::fabs(a[3] - b[3]) < 0.1f)
                    drawMenu[slot] = drawMenu[slot + 1u] = static_cast<uint8_t>(Placement::Stretch);
            }
        for (size_t slot = 0; slot < frame.draws.size(); ++slot)
        {
            const auto *screen = std::get_if<ScreenDraw>(&frame.draws[slot]);
            if (!screen || screen->vertices.empty() || drawLayer[slot] < 0)
                continue;
            const ScreenLayer &layer = layers[static_cast<size_t>(drawLayer[slot])];
            if (!layer.mixed || drawMenu[slot] != kMenuNone)
                continue;
            const LayerTexture *texture = drawLayerTexture[slot] >= 0 ? &layerTextures[static_cast<size_t>(drawLayerTexture[slot])] : nullptr;
            const float sw = screen->sourceWidth, sh = screen->sourceHeight;
            const float x0 = drawBox[slot][0], x1 = drawBox[slot][1];
            Placement placement = Placement::Centre;
            uint8_t flags = 0;
            // A backdrop: draws of one texture (or all untextured ones of the layer) that cover the screen
            // between them, edge to edge. Flat, gradient or abstract: stretching it is the right thing.
            const float coverage = texture ? texture->area : layer.untexturedArea;
            const float gx0 = texture ? texture->x0 : layer.untexturedX0, gx1 = texture ? texture->x1 : layer.untexturedX1;
            if (coverage >= 0.7f * sw * sh && gx0 <= 0.15f * sw && gx1 >= 0.85f * sw &&
                (!menuFrame || (x1 - x0) * (drawBox[slot][3] - drawBox[slot][2]) >= 0.1f * sw * sh)) // in a menu not the small pieces drawn at the same Z
                placement = Placement::Stretch;
            else if (x0 <= 0.02f * sw && x1 >= 0.98f * sw) // a strip across the whole screen, edge to edge (its end caps may sit a few units in)
                placement = Placement::Stretch;
            else if (!menuFrame && layer.group == p3fes_hud::kFight && !texture) // the bar behind the help line: it touches the command wheel
                placement = Placement::Stretch;
            else if (!menuFrame)
            {
                // HUD: placed by cluster below, except the sprites that follow the 3-D world (light and glow
                // quads: a small texture magnified several times, or a render target), whose positions were
                // projected with the widened camera: they move with the stretched picture.
                if (isWorldSprite(*screen, slot))
                    drawMenu[slot] = static_cast<uint8_t>(Placement::Stretch);
                continue;
            }
            else if (calendarPiece(*screen, slot)) // the days slide by as one row: a digit that reaches an edge stays with the others
                placement = Placement::Centre;
            else if (menuFrame && drawGroup[slot] == p3fes_hud::kCalendar && texture) // both pieces of a bar, so that no seam shows while it fades
                placement = Placement::Stretch;
            else if (x1 > 0.5f && x0 < sw - 0.5f)
            {
                if (x0 <= 0.5f) // touches or overhangs the left edge
                {
                    if (flatEdge(*screen, true)) flags = kMenuBleedLeft; // stays centred (clipped to the source area)
                    else placement = Placement::Left;
                }
                else if (x1 >= sw - 0.5f)
                {
                    if (flatEdge(*screen, false)) flags = kMenuBleedRight;
                    else placement = Placement::Right;
                }
            }
            drawMenu[slot] = static_cast<uint8_t>(static_cast<uint8_t>(placement) | flags);
        }
        if (menuFrame)
            return;
        // HUD (the world shows behind): a layer that reaches both edges is several elements, not one. What is
        // left after the backdrops and strips is grouped into clusters (draws whose boxes overlap or touch: a
        // gauge and its icon, the command ring and its labels), and each cluster goes to the side it is on:
        // left, right, or centred when it is in the middle or as wide as the screen.
        for (size_t layerIndex = 0; layerIndex < layers.size(); ++layerIndex)
        {
            if (!layers[layerIndex].mixed)
                continue;
            panelSlots.clear();
            for (size_t slot = 0; slot < frame.draws.size(); ++slot)
                if (drawLayer[slot] == static_cast<int32_t>(layerIndex) && drawMenu[slot] == kMenuNone)
                    panelSlots.push_back(static_cast<int32_t>(slot));
            if (panelSlots.empty() || tooMany(panelSlots, 512u))
                continue;
            panelRoot.resize(panelSlots.size());
            for (size_t i = 0; i < panelRoot.size(); ++i)
                panelRoot[i] = static_cast<int32_t>(i);
            const auto find = [&](int32_t i) {
                while (panelRoot[static_cast<size_t>(i)] != i)
                    i = panelRoot[static_cast<size_t>(i)] = panelRoot[static_cast<size_t>(panelRoot[static_cast<size_t>(i)])];
                return i;
            };
            constexpr float kJoin = 6.0f;
            // A menu has 300 pieces, which makes 45,000 pairs: compared on a compact copy.
            static std::vector<std::array<float, 4>> boxes;
            boxes.resize(panelSlots.size());
            for (size_t i = 0; i < panelSlots.size(); ++i)
                for (size_t k = 0; k < 4u; ++k)
                    boxes[i][k] = drawBox[static_cast<size_t>(panelSlots[i])][k];
            for (size_t i = 0; i < panelSlots.size(); ++i)
                for (size_t j = i + 1; j < panelSlots.size(); ++j)
                {
                    const std::array<float, 4> &a = boxes[i], &b = boxes[j];
                    if ((a[0] <= b[1] + kJoin) & (b[0] <= a[1] + kJoin) & (a[2] <= b[3] + kJoin) & (b[2] <= a[3] + kJoin))
                        panelRoot[static_cast<size_t>(find(static_cast<int32_t>(i)))] = find(static_cast<int32_t>(j));
                }
            static std::vector<std::array<float, 2>> clusterX; // x0, x1 per root
            clusterX.assign(panelSlots.size(), {1e9f, -1e9f});
            for (size_t i = 0; i < panelSlots.size(); ++i)
            {
                auto &extent = clusterX[static_cast<size_t>(find(static_cast<int32_t>(i)))];
                extent[0] = std::min(extent[0], drawBox[static_cast<size_t>(panelSlots[i])][0]);
                extent[1] = std::max(extent[1], drawBox[static_cast<size_t>(panelSlots[i])][1]);
            }
            for (size_t i = 0; i < panelSlots.size(); ++i)
            {
                const auto &extent = clusterX[static_cast<size_t>(find(static_cast<int32_t>(i)))];
                const float sw = layers[layerIndex].width;
                const float visible = std::min(extent[1], sw) - std::max(extent[0], 0.0f);
                const float centre = 0.5f * (extent[0] + extent[1]);
                Placement placement = Placement::Centre;
                if (visible < 0.6f * sw)
                {
                    if (centre < 0.4f * sw) placement = Placement::Left;
                    else if (centre > 0.6f * sw) placement = Placement::Right;
                }
                drawMenu[static_cast<size_t>(panelSlots[i])] = static_cast<uint8_t>(placement);
            }
        }
    };
    // Corner elements spread over several layers (see p3fes_panels::pinCorners). Runs only when a plain layer would
    // be centred. Dialogue layers keep their own rules. P3FES_WS_CORNERS=0 turns it off.
    static const bool g_pinCorners = [] {
        const char *v = std::getenv("P3FES_WS_CORNERS");
        return !v || *v != '0';
    }();
    const auto pinCornerElements = [&] {
        bool centred = false;
        for (const ScreenLayer &layer : layers)
        {
            const bool compact = std::min(layer.x1, layer.width) - std::max(layer.x0, 0.0f) <= 0.6f * layer.width;
            centred = centred || (!layer.mixed && !layer.hasStrip && !(compact && (layer.x0 <= 0.5f || layer.x1 >= layer.width - 0.5f)));
        }
        if (!centred)
            return;
        float width = 640.0f;
        panelSlots.clear();
        for (size_t slot = 0; slot < frame.draws.size(); ++slot)
        {
            if (drawLayer[slot] < 0 || drawMenu[slot] != kMenuNone)
                continue;
            const ScreenLayer &layer = layers[static_cast<size_t>(drawLayer[slot])];
            const auto *screen = std::get_if<ScreenDraw>(&frame.draws[slot]);
            if (layer.mixed || layer.hasStrip || !screen || isWorldSprite(*screen, slot))
                continue;
            width = layer.width;
            panelSlots.push_back(static_cast<int32_t>(slot));
        }
        if (panelSlots.empty() || tooMany(panelSlots, 256u))
            return;
        static std::vector<std::array<float, 4>> extent;
        static std::vector<p3fes_panels::Side> side;
        // group by group
        static std::vector<int32_t> part;
        while (!panelSlots.empty())
        {
            const uint32_t group = drawGroup[static_cast<size_t>(panelSlots.front())];
            part.clear();
            size_t left = 0u;
            for (const int32_t slot : panelSlots)
                if (drawGroup[static_cast<size_t>(slot)] == group)
                    part.push_back(slot);
                else
                    panelSlots[left++] = slot;
            panelSlots.resize(left);
            p3fes_panels::pinCorners(part, drawBox, width, panelRoot, extent, side);
            for (size_t i = 0; i < part.size(); ++i)
                if (side[i] != p3fes_panels::Side::None)
                    drawMenu[static_cast<size_t>(part[i])] = static_cast<uint8_t>(
                        side[i] == p3fes_panels::Side::Left ? Renderer::ScreenPlacement::Left : Renderer::ScreenPlacement::Right);
        }
    };
    // The placement of one screen draw and, for menu draws, which side to extend.
    struct ScreenPlace
    {
        Renderer::ScreenPlacement placement = Renderer::ScreenPlacement::Centre;
        bool bleedLeft = false, bleedRight = false;
    };
    const auto choosePlacement = [&](const ScreenDraw &screen, size_t slot) {
        using Placement = Renderer::ScreenPlacement;
        ScreenPlace result;
        if (screen.projected)
        {
            result.placement = Placement::Stretch;
            return result;
        }
        if (screen.pinnedRight)
        {
            result.placement = Placement::Right;
            return result;
        }
        if (slot < drawMenu.size() && drawMenu[slot] != kMenuNone)
        {
            result.placement = static_cast<Placement>(drawMenu[slot] & kMenuPlacementMask);
            result.bleedLeft = (drawMenu[slot] & kMenuBleedLeft) != 0;
            result.bleedRight = (drawMenu[slot] & kMenuBleedRight) != 0;
            return result;
        }
        Placement placement = Placement::Centre;
        if (!screen.vertices.empty() && slot < drawLayer.size() && drawLayer[slot] >= 0)
        {
            const ScreenLayer &layer = layers[static_cast<size_t>(drawLayer[slot])];
            const bool left = layer.x0 <= 0.5f, right = layer.x1 >= layer.width - 0.5f;
            // Only a compact layer is a corner element (location banner, date panel).
            const float visible = std::min(layer.x1, layer.width) - std::max(layer.x0, 0.0f);
            const bool compact = visible <= 0.6f * layer.width;
            const bool dialogue = layer.hasStrip && layer.group == p3fes_hud::kMessage;
            if (left && right && !dialogue)
                placement = Placement::Stretch;
            else if (left && compact)
                placement = Placement::Left;
            else if (right && compact)
                placement = Placement::Right;
            else if (left && layer.group == p3fes_hud::kMessage && layer.x0 < -0.5f && !dialogue)
                placement = Placement::Left; // the banner of the navigator comes in from the left edge
            else if (layer.hasStrip)
            {
                // A wide panel with content on it (the dialogue box): the panel's own
                // texture is stretched across the screen, what hangs over the right edge
                // (the speaker's portrait) is pinned to the right undeformed, and the rest
                // (name and text glyphs) keeps its shape and follows the panel's left end.
                // A panel of the same texture that does not run across the screen (the choice box) and what
                // is inside it stay together, centred.
                const int32_t piece = slot < drawStripPanel.size() ? drawStripPanel[slot] : -1;
                float x1 = screen.vertices[0].x, y0 = screen.vertices[0].y, y1 = y0, x0 = x1;
                for (const ScreenVertex &v : screen.vertices)
                {
                    x0 = std::min(x0, v.x); x1 = std::max(x1, v.x);
                    y0 = std::min(y0, v.y); y1 = std::max(y1, v.y);
                }
                bool inLoosePanel = piece < 0 && x1 <= layer.width + 0.5f &&
                    p3fes_panels::insideLoosePanel(stripPanels, layer.z, {x0, x1, y0, y1}, static_cast<int32_t>(slot));
                // A choice box may reach down over the name in the message box: a line of letters belongs where its first one is.
                if (inLoosePanel)
                {
                    const size_t first = p3fes_panels::startOfLine(drawBox, drawLayer, slot);
                    inLoosePanel = first == slot || p3fes_panels::insideLoosePanel(stripPanels, layer.z, drawBox[first], static_cast<int32_t>(first));
                }
                if (piece >= 0 && (stripPanels[static_cast<size_t>(piece)].spanning || p3fes_panels::smallOnBox(stripPanels, stripPanels[static_cast<size_t>(piece)])))
                    placement = Placement::Stretch;
                else if (piece >= 0 || inLoosePanel)
                    placement = Placement::Centre;
                else if (x1 > layer.width + 0.5f)
                    placement = Placement::Right;
                else
                    placement = Placement::Left;
            }
        }
        result.placement = placement;
        return result;
    };
    // Extends the quad `screen` sideways to the edge of the framebuffer by repeating its column of texels at the
    // edge of the source area (the sliver is one column wide and reaches far out; Wide placement shows as much of
    // it as there is room for). The quad itself is drawn centred and clipped to the source area.
    const auto drawBleed = [&](const ScreenDraw &screen, bool left) {
        static std::vector<ScreenVertex> sliver;
        sliver = screen.vertices;
        float xl = sliver[0].x, xr = sliver[0].x;
        for (const ScreenVertex &v : sliver)
        {
            xl = std::min(xl, v.x);
            xr = std::max(xr, v.x);
        }
        if (xr - xl < 1.0f) return;
        float uL = 0.0f, uR = 0.0f;
        for (const ScreenVertex &v : screen.vertices)
            (std::fabs(v.x - xl) <= 0.01f ? uL : uR) = v.u;
        const float edge = left ? std::max(xl, 0.0f) : std::min(xr, screen.sourceWidth);
        float edgeU = uL + (edge - xl) / (xr - xl) * (uR - uL);
        // half a texel inside, so that point sampling (and the atlas neighbours of a small texture) cannot reach past the column
        if (const TextureDefinition *definition = screen.textureName.empty() ? nullptr : findHostTexture(screen.textureName))
            if (definition->texture.width > 0)
            {
                const float half = 0.5f / static_cast<float>(definition->texture.width);
                const bool increasing = uR >= uL;
                edgeU += ((left == increasing) ? half : -half);
            }
        const float far = left ? edge - 1000.0f : edge + 1000.0f;
        for (ScreenVertex &v : sliver)
        {
            const bool onEdgeSide = std::fabs(v.x - (left ? xl : xr)) <= 0.01f;
            // the colour is that of the vertex on the edge side of the same row (a vertical gradient stays one)
            const ScreenVertex *row = &v;
            for (const ScreenVertex &e : screen.vertices)
                if (std::fabs(e.x - (left ? xl : xr)) <= 0.01f && std::fabs(e.y - v.y) <= 0.01f) { row = &e; break; }
            v.color = row->color;
            v.u = edgeU;
            // outer side (reaching out) and inner side (on the edge of the source area)
            v.x = onEdgeSide ? far : edge;
        }
        g_renderer->setScreenPlacement(Renderer::ScreenPlacement::Wide);
        g_renderer->drawScreenTriangles(sliver, screen.sourceWidth, screen.sourceHeight, screen.textureName, screen.state);
    };
    lap(g_timing.prepass);
    const auto placeScreenDraw = [&](const ScreenDraw &screen, size_t slot) {
        if (frame.wantsShown && screen.textureName == kShownPicture) // the whole screen, as it was
        {
            g_renderer->setScreenPlacement(Renderer::ScreenPlacement::Stretch);
            return;
        }
        const ScreenPlace place = choosePlacement(screen, slot);
        if (place.bleedLeft && !screen.lines) drawBleed(screen, true);
        if (place.bleedRight && !screen.lines) drawBleed(screen, false);
        g_renderer->setScreenPlacement(place.placement);
    };
    const FrameDiag diag = frameDiagFor(g_presentedFrames);
    if (diag.capture) requestCapture();
#if defined(PS2X_P3FES_FRAME_TRACE)
    const uint64_t texturePreloadStartNs = traceFrame ? p3fes_frame_trace::nowNs() : 0u;
    const uint64_t textureUploadsBefore = g_textureUploads;
#endif
    buildHostTextureIndex();
    const bool hdOn = p3fes_hd_textures::available() && p3fes_hd_textures::on();
    if (p3fes_hd_textures::available())
    {
        p3fes_hd_textures::update(*g_renderer);
        g_renderer->setHdForScreen(false);
    }
    if (p3fes_hd_textures::dumping())
        noteTextureUses(frame, [&](size_t slot) { return std::find(hazeSlots.begin(), hazeSlots.end(), static_cast<int32_t>(slot)) != hazeSlots.end(); });
    if (widescreen == 2 && anyMixed)
        classifyMixedDraws();
    if (widescreen == 2 && !menuFrame && g_pinCorners)
        pinCornerElements();
    if (diag.dump)
    {
        static const char *const kNames[] = {"centre", "left", "right", "stretch", "wide"};
        dumpFrame(frame, [&](const ScreenDraw &screen, size_t slot) {
            if (widescreen != 2) return std::string();
            const ScreenPlace place = choosePlacement(screen, slot);
            std::string text = kNames[static_cast<size_t>(place.placement)];
            if (place.bleedLeft) text += "+bleedL";
            if (place.bleedRight) text += "+bleedR";
            if (slot < drawMenu.size() && drawMenu[slot] != kMenuNone) text += "(mixed)";
            return text;
        });
        if (widescreen == 2)
            std::fprintf(stderr, "[p3fes-frame] menuFrame=%d polygonBackdrop=%d mixedLayers=%d\n", menuFrame ? 1 : 0, polygonBackdrop ? 1 : 0,
                         anyMixed ? 1 : 0);
    }
    for (const TextureDefinition *definition : g_hostTextureList)
        if (!stillReady(*definition))
            ensureTexture(definition->texture.name);
#if defined(PS2X_P3FES_FRAME_TRACE)
    if (traceFrame)
        p3fes_frame_trace::texturePreload(traceHandle,
            p3fes_frame_trace::nowNs() - texturePreloadStartNs,
            g_textureUploads - textureUploadsBefore);
#endif
    lap(g_timing.preload);
    uint64_t transientIndex = 0u;
    g_lastFrameDraws = static_cast<uint32_t>(frame.draws.size());
    g_lastFrameMeshes = g_lastFrameColorClearsAfterMesh = 0u;
    g_lastFrameCamera = frame.camera;
    // Two replays of the same list: first only the render-to-texture brackets (before the display
    // frame begins, so the display scene is never split), then everything outside them.
    const auto runDraws = [&](const bool targetPass, size_t rangeBegin = 0u, size_t rangeEnd = static_cast<size_t>(-1)) {
#if defined(PS2X_P3FES_FRAME_TRACE)
    uint32_t drawIndex = static_cast<uint32_t>(rangeBegin);
#endif
    bool inTarget = false;
    size_t drawSlot = rangeBegin - 1u;
    // Draws of the same small mesh one after the other go to the renderer as a group (Renderer::beginCopies).
    constexpr size_t kFewestCopies = 6u;
    size_t groupChecked = 0u, groupEnd = 0u; // draws up to groupChecked are known to start no group
    struct Group
    {
        bool open = false;
        ~Group() { end(); }
        void end() { if (open) g_renderer->endCopies(); open = false; }
    } group;
    for (size_t rangeIndex = rangeBegin; rangeIndex < frame.draws.size() && rangeIndex < rangeEnd; ++rangeIndex)
    {
        const Draw &draw = frame.draws[rangeIndex];
        ++drawSlot;
        if (group.open && rangeIndex >= groupEnd)
            group.end();
        if (const auto *target = std::get_if<TargetDraw>(&draw))
        {
            if (targetPass)
            {
                if (inTarget) g_renderer->endTextureTarget();
                if (target->begin)
                    g_renderer->beginTextureTarget(target->name, static_cast<int>(target->width),
                                                   static_cast<int>(target->height));
            }
            inTarget = target->begin;
#if defined(PS2X_P3FES_FRAME_TRACE)
            ++drawIndex;
#endif
            continue;
        }
        if (inTarget != targetPass)
        {
#if defined(PS2X_P3FES_FRAME_TRACE)
            ++drawIndex;
#endif
            continue;
        }
#if defined(PS2X_P3FES_FRAME_TRACE)
        const bool traceDraw = traceFrame;
        if (traceDraw) p3fes_frame_trace::beginDraw(traceHandle, drawInfo(frame, draw, drawIndex));
        const uint64_t ensureStartNs = traceDraw ? p3fes_frame_trace::nowNs() : 0u;
        uint64_t submitStartNs = 0u;
#endif
        const uint64_t drawStartUs = timing ? nowUs() : 0u;
        if (const auto *mesh = std::get_if<MeshDraw>(&draw); mesh || std::holds_alternative<SharedMeshDraw>(draw))
        {
            // MeshDraw and SharedMeshDraw replay the same way; the shared one draws its retained state, with the colour
            // override patched in when the draw has one.
            const SharedMeshDraw *shared = mesh ? nullptr : &std::get<SharedMeshDraw>(draw);
            const MeshId meshId = mesh ? mesh->id : shared->id;
            ++g_lastFrameMeshes;
            static const std::vector<MeshId> &skipped = skippedMeshes();
            if (!skipped.empty() && std::find(skipped.begin(), skipped.end(), meshId) != skipped.end())
                continue;
            if (timing) ++g_timing.meshDraws;
            const bool meshReady = ensureMesh(meshId);
            const uint64_t meshEnsuredUs = timing ? nowUs() : 0u;
            if (timing) g_timing.meshEnsure += meshEnsuredUs - drawStartUs;
#if defined(PS2X_P3FES_FRAME_TRACE)
            if (traceDraw) submitStartNs = p3fes_frame_trace::nowNs();
#endif
            if (meshReady && shared && !group.open && rangeIndex >= groupChecked)
            {
                size_t end = rangeIndex;
                for (; end < frame.draws.size() && end < rangeEnd; ++end)
                    if (const auto *next = std::get_if<SharedMeshDraw>(&frame.draws[end]); !next || next->id != meshId || !next->palette.empty())
                        break;
                groupChecked = end;
                if (end >= rangeIndex + kFewestCopies)
                {
                    g_renderer->beginCopies(meshId, end - rangeIndex);
                    group.open = true;
                    groupEnd = end;
                }
            }
            if (meshReady)
            {
                uint64_t meshPatchedUs = meshEnsuredUs;
                if (mesh)
                    g_renderer->drawMesh(mesh->id, mesh->model, mesh->state);
                else if (shared->colorCount || !shared->palette.empty() || shared->light || shared->uv)
                {
                    // retained state with this draw's own material colours: patch a copy (host thread only)
                    static MeshDrawState patched;
                    // P3FES_PATCH_CACHE=1: draws of one retained state follow each other (particles): copy it once per
                    // frame and only reset + patch the colours for the next draw.
                    static const bool patchCache = [] { const char *v = std::getenv("P3FES_PATCH_CACHE"); return v && *v == '1'; }();
                    static const MeshDrawState *patchedFrom = nullptr;
                    static uint64_t patchedSequence = 0;
                    if (patchCache && patchedFrom == shared->state.get() && patchedSequence == frame.sequence)
                    {
                        for (size_t i = 0; i < patched.materialColors.size() && i < shared->state->materialColors.size(); ++i)
                            patched.materialColors[i] = shared->state->materialColors[i];
                    }
                    else
                    {
                        patched = *shared->state;
                        patchedFrom = shared->state.get();
                        patchedSequence = frame.sequence;
                    }
                    for (uint32_t i = 0; i < shared->colorCount && i < patched.materialColors.size(); ++i)
                        std::memcpy(patched.materialColors[i].data(), &shared->colorOverride[i], 4);
                    if (shared->light)
                    {
                        shared->light->applyTo(patched);
                        patchedFrom = nullptr;
                    }
                    if (shared->uv)
                    {
                        patched.materialUvTransforms = *shared->uv;
                        patchedFrom = nullptr;
                    }
                    if (timing) { meshPatchedUs = nowUs(); g_timing.meshPatch += meshPatchedUs - meshEnsuredUs; }
                    patched.skinPalette.swap(shared->palette);
                    g_renderer->drawMesh(shared->id, shared->model, patched);
                    patched.skinPalette.swap(shared->palette);
                }
                else
                    g_renderer->drawMesh(shared->id, shared->model, *shared->state);
                if (timing) g_timing.meshBackend += nowUs() - meshPatchedUs;
            }
        }
        else if (const auto *transient = std::get_if<TransientMeshDraw>(&draw))
        {
            ++g_lastFrameMeshes;
            bool texturesReady = true;
            for (const Material &material : transient->mesh.materials)
                if (!ensureTexture(material.textureName))
                    texturesReady = false;
            bool uploaded = false;
            MeshId id = 0;
            if (texturesReady)
            {
                // Bit 62 is outside the persistent atomic/sector ID spaces used by
                // this port. The mesh is removed immediately after the draw.
                id = (1ull << 62u) | ((frame.sequence & 0x3FFFFFFFull) << 20u) |
                     (transientIndex++ & 0xFFFFFull);
                std::string error;
                uploaded = g_renderer->uploadMesh(id, transient->mesh, error);
                if (!uploaded && g_errors++ < 8u)
                    std::fprintf(stderr, "[p3fes-native] transient mesh upload failed: %s\n", error.c_str());
            }
#if defined(PS2X_P3FES_FRAME_TRACE)
            if (traceDraw) submitStartNs = p3fes_frame_trace::nowNs();
#endif
            if (uploaded)
            {
                g_renderer->drawMesh(id, transient->model, transient->state);
                g_renderer->removeMesh(id);
            }
            if (timing) ++g_timing.meshDraws;
        }
        else if (const auto *lines = std::get_if<WorldLineDraw>(&draw))
        {
            const bool textureReady = ensureTexture(lines->textureName);
#if defined(PS2X_P3FES_FRAME_TRACE)
            if (traceDraw) submitStartNs = p3fes_frame_trace::nowNs();
#endif
            if (textureReady)
                g_renderer->drawWorldLines(lines->vertices, lines->model, lines->textureName, lines->state);
            if (timing) ++g_timing.meshDraws;
        }
        else if (const auto *screen = std::get_if<ScreenDraw>(&draw))
        {
            const bool textureReady = ensureTexture(screen->textureName);
            if (textureReady && !targetPass && g_anyFramebufferTexture.load(std::memory_order_acquire) &&
                screen->textureName.compare(0, 3, "rt.") == 0)
            {
                // A draw that samples the display frame buffer: take the copy once per presented frame, before the first one.
                FramebufferTexture copy{};
                bool wanted = false;
                {
                    std::lock_guard<std::mutex> lock(g_mutex);
                    const auto found = g_framebufferTextures.find(screen->textureName);
                    if (found != g_framebufferTextures.end() && (found->second.snapshotFrame != g_presentedFrames || g_fbPerDraw))
                    {
                        found->second.snapshotFrame = g_presentedFrames;
                        copy = found->second;
                        wanted = true;
                    }
                }
                if (wanted)
                    g_renderer->snapshotFramebuffer(screen->textureName, static_cast<int>(copy.texWidth), static_cast<int>(copy.texHeight),
                                                    static_cast<int>(copy.srcWidth), static_cast<int>(copy.srcHeight));
            }
            const uint64_t ensuredUs = timing ? nowUs() : 0u;
#if defined(PS2X_P3FES_FRAME_TRACE)
            if (traceDraw) submitStartNs = p3fes_frame_trace::nowNs();
#endif
            uint64_t placedUs = ensuredUs;
            if (hdOn && !targetPass)
                chooseHd(*screen, !hazeSlots.empty() && std::find(hazeSlots.begin(), hazeSlots.end(), static_cast<int32_t>(drawSlot)) != hazeSlots.end());
            if (textureReady)
            {
                if (widescreen == 2 && !targetPass) placeScreenDraw(*screen, drawSlot);
                if (timing) placedUs = nowUs();
                if (screen->lines)
                    g_renderer->drawScreenLines(screen->vertices, screen->sourceWidth, screen->sourceHeight,
                                                screen->textureName, screen->state);
                else if (widescreen == 2 && !targetPass && calendarPiece(*screen, drawSlot) &&
                         (drawBox[drawSlot][0] < 24.0f || drawBox[drawSlot][1] > screen->sourceWidth - 24.0f))
                {
                    // Where a 4:3 screen ends there is more picture here: the days fade there instead of being cut.
                    static std::vector<ScreenVertex> faded;
                    faded = screen->vertices;
                    for (ScreenVertex &v : faded)
                        v.color[3] = static_cast<uint8_t>(static_cast<float>(v.color[3]) *
                                                          std::clamp(std::min(v.x, screen->sourceWidth - v.x) / 24.0f, 0.0f, 1.0f));
                    g_renderer->drawScreenTriangles(faded, screen->sourceWidth, screen->sourceHeight, screen->textureName, screen->state);
                }
                else
                    g_renderer->drawScreenTriangles(screen->vertices, screen->sourceWidth, screen->sourceHeight,
                                                    screen->textureName, screen->state);
            }
            if (timing && !targetPass)
            {
                const uint64_t doneUs = nowUs();
                g_timing.screenEnsure += ensuredUs - drawStartUs;
                g_timing.screenPlace += placedUs - ensuredUs;
                g_timing.screenDraw += doneUs - placedUs;
                ++g_timing.screenDraws;
                g_timing.screenVertices += static_cast<uint32_t>(screen->vertices.size());
            }
        }
        else if (const auto *clear = std::get_if<ClearDraw>(&draw))
        {
            if (clear->colorBuffer && g_lastFrameMeshes) ++g_lastFrameColorClearsAfterMesh;
#if defined(PS2X_P3FES_FRAME_TRACE)
            if (traceDraw) submitStartNs = p3fes_frame_trace::nowNs();
#endif
            g_renderer->clear(clear->color, clear->colorBuffer, clear->depthBuffer);
        }
        else if (const auto *camera = std::get_if<CameraDraw>(&draw))
        {
#if defined(PS2X_P3FES_FRAME_TRACE)
            if (traceDraw) submitStartNs = p3fes_frame_trace::nowNs();
#endif
            g_renderer->setCamera(camera->camera);
            g_lastFrameCamera = camera->camera;
        }
        if (timing && !targetPass)
        {
            // mesh-like draws and the rest; the screen draws account for themselves
            if (std::holds_alternative<MeshDraw>(draw) || std::holds_alternative<SharedMeshDraw>(draw) ||
                std::holds_alternative<TransientMeshDraw>(draw) || std::holds_alternative<WorldLineDraw>(draw))
                g_timing.meshes += nowUs() - drawStartUs;
            else if (!std::holds_alternative<ScreenDraw>(draw))
                g_timing.other += nowUs() - drawStartUs;
        }
#if defined(PS2X_P3FES_FRAME_TRACE)
        if (traceDraw)
        {
            const uint64_t endNs = p3fes_frame_trace::nowNs();
            const uint64_t submitNs = submitStartNs ? endNs - submitStartNs : 0u;
            const uint64_t ensureNs = submitStartNs ? submitStartNs - ensureStartNs : endNs - ensureStartNs;
            p3fes_frame_trace::endDraw(traceHandle, ensureNs, submitNs);
        }
#endif
#if defined(PS2X_P3FES_FRAME_TRACE)
        ++drawIndex;
#endif
    }
    if (targetPass && inTarget) g_renderer->endTextureTarget();
    };
    timingMark = timing ? nowUs() : 0u;
    if (frame.hasTargets) runDraws(true);
    if (frame.wantsShown) g_renderer->copyShownPicture(kShownPicture);
    lap(g_timing.targets);
#if defined(PS2X_P3FES_FRAME_TRACE)
    const uint64_t beginFrameStartNs = traceFrame ? p3fes_frame_trace::nowNs() : 0u;
#endif
    g_renderer->beginFrame(frame.camera, frame.clear);
    lap(g_timing.beginFrame);
#if defined(PS2X_P3FES_FRAME_TRACE)
    const uint64_t beginFrameNs = traceFrame
        ? p3fes_frame_trace::nowNs() - beginFrameStartNs : 0u;
#endif
    if (backdropFrom < backdropTo && widescreen == 2 && menuFrame && g_menuBackdropEdges)
    {
        // The polygon backdrop of a menu: drawn in the centred 4:3 area like the rest of the menu (the 2-D content is
        // laid out for it), then replayed into each side margin with its outermost columns magnified. A backend
        // without world placements (setWorldPlacement returns false) draws it once, over the whole framebuffer.
        runDraws(false, 0u, backdropFrom);
        const bool placed = g_renderer->setWorldPlacement(Renderer::WorldPlacement::Centre);
        runDraws(false, backdropFrom, backdropTo);
        if (placed)
        {
            g_renderer->setWorldPlacement(Renderer::WorldPlacement::EdgeLeft);
            runDraws(false, backdropFrom, backdropTo);
            g_renderer->setWorldPlacement(Renderer::WorldPlacement::EdgeRight);
            runDraws(false, backdropFrom, backdropTo);
            g_renderer->setWorldPlacement(Renderer::WorldPlacement::Full);
        }
        runDraws(false, backdropTo);
    }
    else
        runDraws(false);
    timingMark = timing ? nowUs() : 0u;
#if defined(PS2X_P3FES_FRAME_TRACE)
    const uint64_t endFrameStartNs = traceFrame ? p3fes_frame_trace::nowNs() : 0u;
#endif
#if defined(PLATFORM_VITA)
    ps2x_vita_pace_tag(frame.release); // the swap below shows the picture of this game frame (raylib_vita.cpp, pace110)
#endif
    g_renderer->endFrame();
    lap(g_timing.endFrame);
#if defined(PS2X_P3FES_FRAME_TRACE)
    const uint64_t endFrameNs = traceFrame
        ? p3fes_frame_trace::nowNs() - endFrameStartNs : 0u;
#endif
    ++g_presentedFrames;
    const uint64_t lateSequence = frame.sequence;
    if (diag.capture) finishCapture();
    // Hand the drawn states (and their vectors' storage) back to the producer: it picks them up in
    // one lock at the next beginFrame instead of allocating per draw.
    std::vector<MeshDrawState> recycled;
    static std::vector<std::vector<Matrix4>> palettes; // host thread
    for (Draw &draw : g_hostFrame->draws)
        if (auto *mesh = std::get_if<MeshDraw>(&draw))
        {
            resetForReuse(mesh->state);
            recycled.push_back(std::move(mesh->state));
        }
        else if (auto *shared = std::get_if<SharedMeshDraw>(&draw); shared && !shared->palette.empty())
            palettes.emplace_back().swap(shared->palette);
        else if (auto *transient = std::get_if<TransientMeshDraw>(&draw); transient && recycleTransientStates())
        {
            resetForReuse(transient->state);
            recycled.push_back(std::move(transient->state));
        }
    g_hostFrame.reset();
    lap(g_timing.postFree);
    if (!palettes.empty())
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_palettePool.empty())
            g_palettePool.swap(palettes);
        else
            for (auto &palette : palettes)
                if (g_palettePool.size() < kStatePoolLimit)
                    g_palettePool.emplace_back().swap(palette);
    }
    palettes.clear();
    if (!recycled.empty())
    {
        // Pushed in one go so the lock is held for a few instructions (the vector's storage is the host's).
        std::vector<MeshDrawState> pool;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            pool.swap(g_statePool);
        }
        for (MeshDrawState &state : recycled)
            if (pool.size() < kStatePoolLimit)
                pool.push_back(std::move(state));
        std::lock_guard<std::mutex> lock(g_mutex);
        // The producer may have taken (and emptied) the pool meanwhile: put ours back behind what is there now.
        if (g_statePool.empty())
            g_statePool.swap(pool);
        else
            for (MeshDrawState &state : pool)
                if (g_statePool.size() < kStatePoolLimit)
                    g_statePool.push_back(std::move(state));
    }
    recycled.clear();
    collectRetiredTextures();
    lap(g_timing.post);
    if (timing)
    {
        ++g_timing.frames;
        const uint64_t endUs = nowUs();
        g_timing.total += endUs - timingStart;
        // A picture that came late, with what this thread did for it (ms): `waited` is the time before the game had one ready.
        if (const uint64_t gap = endUs - lastPictureUs; lastPictureUs != 0u && gap > 45000u && gap < 5000000u)
        {
            const HostTiming &a = timingBefore, &b = g_timing;
            const auto ms = [](uint64_t from, uint64_t to) { return static_cast<double>(to - from) / 1000.0; };
            std::fprintf(stderr, "[late-picture] seq=%llu gap=%.1f waited=%.1f prepass=%.1f preload=%.1f targets=%.1f begin=%.1f meshes=%.1f(%u, ensure %.1f) screen=%.1f(%u, ensure %.1f) end=%.1f post=%.1f uploads=%llu\n",
                         static_cast<unsigned long long>(lateSequence), ms(lastPictureUs, endUs), timingStart > lastPictureUs ? ms(lastPictureUs, timingStart) : 0.0,
                         ms(a.prepass, b.prepass), ms(a.preload, b.preload), ms(a.targets, b.targets), ms(a.beginFrame, b.beginFrame), ms(a.meshes, b.meshes),
                         b.meshDraws - a.meshDraws, ms(a.meshEnsure, b.meshEnsure), ms(a.screenEnsure + a.screenPlace + a.screenDraw, b.screenEnsure + b.screenPlace + b.screenDraw),
                         b.screenDraws - a.screenDraws, ms(a.screenEnsure, b.screenEnsure), ms(a.endFrame, b.endFrame), ms(a.post, b.post),
                         static_cast<unsigned long long>(g_textureUploads - uploadsBefore));
        }
        lastPictureUs = endUs;
    }
    reportResources();
    // P3FES_PRESENT_STATS=1: every 10 s, from this (host) thread, how many game frames were
    // submitted, how many of them were replaced before being shown, and how many were presented.
    {
        static const bool stats = [] {
            const char *value = std::getenv("P3FES_PRESENT_STATS");
            return value && *value == '1';
        }();
        if (stats)
        {
            static auto windowStart = std::chrono::steady_clock::now();
            static unsigned presented = 0u, lastSubmitted = 0u, lastSuperseded = 0u;
            ++presented;
            const auto now = std::chrono::steady_clock::now();
            // Interval between consecutive presents in display refreshes (16.68 ms): an even
            // 30 fps is all "2"; a mix of 1 and 3 is the same average shown unevenly.
            static auto lastPresent = now;
            static unsigned intervals[5] = {};
            {
                const double ms = std::chrono::duration<double, std::milli>(now - lastPresent).count();
                const int fields = static_cast<int>(ms / 16.683 + 0.5);
                ++intervals[fields <= 0 ? 0 : fields >= 4 ? 4 : fields];
                lastPresent = now;
            }
            const double seconds = std::chrono::duration<double>(now - windowStart).count();
            if (seconds >= 10.0)
            {
                const unsigned submitted = g_submittedFrames.load(std::memory_order_relaxed);
                const unsigned superseded = g_supersededFrames.load(std::memory_order_relaxed);
                std::fprintf(stderr, "[native-present] stats %.1fs submitted=%u superseded=%u presented=%u intervals 0:%u 1:%u 2:%u 3:%u 4+:%u\n",
                             seconds, submitted - lastSubmitted, superseded - lastSuperseded, presented,
                             intervals[0], intervals[1], intervals[2], intervals[3], intervals[4]);
                for (unsigned &count : intervals) count = 0u;
                lastSubmitted = submitted; lastSuperseded = superseded; presented = 0u; windowStart = now;
            }
        }
    }
#if defined(PS2X_P3FES_FRAME_TRACE)
    if (traceFrame)
    {
        p3fes_frame_trace::resourceActivity(traceHandle,
            g_textureUploads - traceUploadsBefore, g_textureDeletes - traceDeletesBefore);
        p3fes_frame_trace::endRender(traceHandle, beginFrameNs, endFrameNs);
    }
#endif
#if defined(PLATFORM_VITA)
#if defined(PS2X_P3FES_FRAME_TRACE)
    if (traceFrame && p3fes_frame_trace::captureScreenshot(traceHandle))
    {
        sceDisplayWaitVblankStartMulti(2);
        sceClibPrintf("VITA3K_SCREENSHOT p3fes-frame-trace\n");
    }
#endif
    // The local Vita3K accepts named screenshots from sceClibPrintf. Capture
    // early UI frames deterministically: wall-time screenshots can miss the
    // short memory-card check entirely. Enable only for visual checks, since
    // waiting for the display/screenshot deliberately pauses this thread.
    static const bool capture = [] {
        const char *value = std::getenv("P3FES_VITA3K_CAPTURE");
        return value && *value == '1';
    }();
    if (capture)
    {
        static unsigned capturedFrame = 0;
        ++capturedFrame;
        if (capturedFrame == 1 || capturedFrame == 4 || capturedFrame == 8 ||
            capturedFrame == 16 || capturedFrame == 32 || capturedFrame == 64 ||
            capturedFrame == 96 || capturedFrame == 97 || capturedFrame == 128 || capturedFrame == 129 ||
            capturedFrame == 160 || capturedFrame == 161 || capturedFrame == 192 || capturedFrame == 193)
        {
            sceDisplayWaitVblankStartMulti(2);
            sceClibPrintf("VITA3K_SCREENSHOT p3fes-ui-%03u\n", capturedFrame);
        }
    }
#endif
    return true;
}

void shutdownHost()
{
    p3fes_native_movie::shutdownHost();
    if (g_renderer)
        g_renderer->close();
    g_renderer.reset();
    g_uploaded.clear();
    g_uploadedTextures.clear();
    ++g_uploadEpoch;
    g_presentedFrames = g_textureUploads = g_textureDeletes = 0;
    g_textureUploadLogged = false;
    g_textureUpdateLogged = false;
    g_hostFrame.reset();
    g_hostTextureIndex.clear();
    g_hostTextureList.clear();
    g_active.store(false, std::memory_order_release);
    // The producer-private frame and texture table are dropped by the producer itself at its next
    // call (syncProducer), which also clears the shared mesh/retired/state tables.
    g_resetEpoch.fetch_add(1u, std::memory_order_acq_rel);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_pending.reset();
    }
    g_hostPresentationPaused.store(false, std::memory_order_release);
    ps2x::gs::setPrimitiveRasterSuppressed(false);
}
} // namespace p3fes_native_present

#endif
