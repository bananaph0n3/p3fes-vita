#pragma once

#if defined(__ANDROID__)

namespace p3fes_native_present
{
inline bool active() { return false; }
inline bool renderHostFrame() { return false; }
inline void shutdownHost() {}
}

#else

#include "native_renderer/renderer.h"

#include <memory>
#include <string>
#include <vector>

namespace p3fes_native_present
{
namespace nr = p3fes::native_renderer;

// Producer side (guest GameThread): CPU-only command recording.
void setActive(bool active);
bool active();
void setHostPresentationPaused(bool paused);
// A default-initialised draw state that may reuse storage returned by the presentation thread.
// Producer thread only; falls back to a fresh state when nothing is available.
// keepPoseStorage is only for a caller overwriting every palette entry.
nr::MeshDrawState acquireDrawState(bool keepPoseStorage = false);
// In-place variant of acquireDrawState + drawMesh (P3FES_CUT_HANDOFF): stockDrawState() returns a clean state that
// the caller fills where it lies (the back of the stock, or a scratch state when the stock is empty), and
// drawMeshFromStock() then moves it into the frame once. Instead of drawMeshFromStock, a caller that moved the state
// elsewhere (a transient draw) or abandons it calls dropStockDrawState(). Exactly one of the three must follow each
// stockDrawState(); nothing else may record draws or take states in between.
nr::MeshDrawState &stockDrawState();
void drawMeshFromStock(nr::MeshId id, const nr::Matrix4 &model);
void dropStockDrawState();
// Draws mesh `id` with a retained, immutable state that the caller keeps and re-submits frame after frame (the
// static-atomic cache in p3fes_renderware.cpp). The frame holds a reference; the host reads it and never mutates or
// recycles it. Equivalent to drawMesh(id, model, copy of *state), without the copy.
// `colors` (colorCount <= 32, or null): the draw's own material colours, one RGBA word per material, replacing the
// state's materialColors for this draw only (the retained state is never modified).
// Light and fog of one draw, when they are not the ones its retained state holds (a skill darkens the whole scene, a little
// more every frame). Shared by all draws that see the same.
struct DrawLight
{
    bool lightingEnabled = false;
    std::array<float, 3> ambientLight{};
    std::vector<nr::MeshDrawState::DirectionalLight> directionalLights;
    std::vector<nr::MeshDrawState::LocalLight> localLights;
    nr::FogState fog{};
    void applyTo(nr::MeshDrawState &state) const;
};
// The same for textures that move over a part: MeshDrawState::materialUvTransforms
using DrawUv = std::vector<nr::MeshDrawState::UvTransform>;
// Copies `state` into a retained record for drawMeshShared (the only way to make one: it carries the producer's cached
// texture lookups next to the state).
std::shared_ptr<const nr::MeshDrawState> makeRetainedState(const nr::MeshDrawState &state);
void drawMeshShared(nr::MeshId id, const nr::Matrix4 &model, const std::shared_ptr<const nr::MeshDrawState> &state,
                    const uint32_t *colors = nullptr, uint32_t colorCount = 0,
                    std::vector<nr::Matrix4> *palette = nullptr,
                    const std::shared_ptr<const DrawLight> &light = {}, const std::shared_ptr<const DrawUv> &uv = {}); // swapped into the frame
// Storage for such a palette: an old one whose size and contents are left as they were, or an empty one.
std::vector<nr::Matrix4> acquirePalette();
void beginFrame(const nr::Camera &camera, nr::ClearColor clear = {});
void setCamera(const nr::Camera &camera);
// Producer side: bumped whenever the camera recorded in the frame under construction can have changed (frame begin
// and end, a recorded setCamera, a render-target bracket, a producer reset). While it is unchanged, calling setCamera
// again with the camera passed last time records nothing, so the caller can skip the call.
uint64_t cameraEpoch();
// Measurement only (P3FES_CUT_ALTERNATE in p3fes_renderware.cpp): turns the producer-side cuts of this file off and
// back on at run time, so one run can compare both settings in the same scene.
void setCutsEnabled(bool enabled);
// Verification of that statement: true when setCamera(camera) would record nothing right now.
bool setCameraWouldBeNoop(const nr::Camera &camera);
void clear(nr::ClearColor clear, bool colorBuffer, bool depthBuffer);
// Render-to-texture bracket inside the frame being recorded: world draws, setCamera and clear up to
// endTextureTarget go to a width x height target that any draw of the same frame can sample under
// `name` (the host renders brackets before the rest of the frame). Returns false when no frame is
// open or a bracket already is.
bool beginTextureTarget(const std::string &name, uint32_t width, uint32_t height);
void endTextureTarget();
bool inTextureTarget();
// Widescreen mode of the host renderer (see Renderer::setWidescreen).
void setWidescreen(int mode);
// Screen draws recorded from now on belong to a HUD element that keeps to the right edge of the screen, whatever else is
// drawn over or next to it (the party panels in a fight). Game thread only.
void setPinnedRight(bool pinned);
// Screen draws already projected by the game camera use its full viewport. Game thread only.
void setProjectedScreen(bool projected);
// Every screen draw remembers which part of the game drew it: the task that runs (kwlnTaskUpdate 0x193EC0 keeps it at
// gp-0x4C68), by its name. `ram` is the guest's memory. Game thread only.
void setGuestMemory(const uint8_t *ram);
// Did the message task draw in the last finished frame, and a number that changes with what it drew. Game thread only.
struct MessageSeen
{
    bool open = false;
    uint32_t content = 0u;
    bool date = false;    // the date panel and no save screen over it
    uint32_t choice = 0u; // a box with answers is open: the places of all letters, the same whenever the same question comes back
    bool save = false;
    bool camp = false;
};
MessageSeen messageSeen();
void defineMesh(nr::MeshId id, const nr::MeshData &mesh);
void defineMeshShared(nr::MeshId id, std::shared_ptr<const nr::MeshData> mesh); // the same without a copy
// Forgets a mesh whose guest geometry was destroyed. The id must not be used again. The host deletes the GPU copy once
// a frame recorded after this call replaces those that may still draw it.
void retireMesh(nr::MeshId id);
// Leaves these meshes out of every frame from now on, in place of the P3FES_SKIP_MESH list. Any thread.
void setSkippedMeshes(std::vector<nr::MeshId> ids);
// Writes the draw lists of `count` frames to the log, one frame in ten. Any thread.
void logFrames(int count);
// Saves the next picture as frame-<number>.p3fb next to the log. Any thread.
void requestShot(int number);
void defineTexture(const nr::TextureData &texture, uint64_t revision);
void defineTexture(nr::TextureData &&texture, uint64_t revision); // takes the pixels over instead of copying them
// Marks the texture `name` as the display frame buffer itself (a camera raster at GS address 0): before the first draw that
// samples it in a frame the host copies the picture drawn so far into it (Renderer::snapshotFramebuffer into a
// texWidth x texHeight texture holding the srcWidth x srcHeight picture). Producer side; idempotent.
void markFramebufferTexture(const std::string &name, uint32_t texWidth, uint32_t texHeight, uint32_t srcWidth, uint32_t srcHeight);
// Release the owner's reference; queued frames retain their own definitions.
// The host deletes GPU storage after the last referencing frame is consumed.
void retireTexture(const std::string &name);
void drawMesh(nr::MeshId id, const nr::Matrix4 &model, nr::MeshDrawState state = {});
// One-frame geometry such as RenderWare Im3D. This deliberately bypasses the
// persistent mesh-definition cache: the host uploads, draws and destroys it
// while consuming the frame so transient UI/effect batches cannot accumulate.
void drawTransientMesh(nr::MeshData mesh, const nr::Matrix4 &model, nr::MeshDrawState state = {});
void drawWorldLines(std::vector<nr::Vertex> vertices, const nr::Matrix4 &model,
                    std::string textureName = {}, nr::MeshDrawState state = {});
// A sprite drawn as two triangles: the mark of the first one (0: none), and the second one put into the same draw if
// nothing was drawn in between. The picture is that of two draws.
uint64_t screenDrawMark();
bool joinScreenHalf(uint64_t mark, const nr::ScreenVertex (&half)[3]);
// The same with both triangles at hand (six vertices)
// Draws with the picture that is on the screen while this one is made (RpSkyGetDisplayBufferRaster): what a fight's beginning freezes
// and moves closer. u and v from 0 to 1 over that picture.
constexpr const char *kShownPicture = "rt.shown";
void drawShownPicture(std::vector<nr::ScreenVertex> vertices, float sourceWidth, float sourceHeight, nr::ScreenDrawState state);
void drawScreenHalves(std::vector<nr::ScreenVertex> vertices, float sourceWidth, float sourceHeight, std::string textureName,
                      const nr::ScreenDrawState &state);
void drawScreenTriangles(std::vector<nr::ScreenVertex> vertices, float sourceWidth, float sourceHeight,
                         std::string textureName = {}, nr::ScreenDrawState state = {});
void drawScreenLines(std::vector<nr::ScreenVertex> vertices, float sourceWidth, float sourceHeight,
                     std::string textureName = {}, nr::ScreenDrawState state = {});
void endFrame();

// Consumer side (host presentation thread): owns every graphics API call.
bool renderHostFrame();
void shutdownHost();
}

#endif
