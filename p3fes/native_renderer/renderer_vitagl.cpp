// Vita native renderer: the same GPU-neutral contract as the desktop proof,
// drawn through the vitaGL/GXM context already owned by the Celosia host shim.
#include "renderer.h"
#include "lighting.h"
#include "skinning.h"
#include "uv_transform.h"
#include "mesh_compaction.h"
#include "static_vertex_cache.h"
#include "mesh_regen.h"
#include "gpu_skin_batches.h"
#include "screen_batch.h"
#include "swizzle.h"
#include "overlay.h"
#if defined(PS2X_P3FES_FRAME_TRACE)
#include "../../ps2xRuntime/src/lib/game_overrides/p3fes_frame_trace.h"
#endif

#include <raylib.h>
#include <vitaGL.h>
#if defined(__vita__)
#include <psp2/kernel/processmgr.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// The Celosia-derived Vita host shim serializes all vitaGL access through
// this recursive lock; mesh/texture uploads can happen outside BeginDrawing.
std::recursive_mutex &ps2xVitaGlMutex();

extern std::atomic<bool> g_ps2Measuring; // ps2_runtime.cpp
extern std::atomic<bool> g_ps2SolidParts, g_ps2SwizzleTextures, g_ps2GpuMeshes, g_ps2MeshPhases; // p3fes_debug_warp.cpp
extern std::atomic<int> g_ps2MeshGlCache; // p3fes_debug_warp.cpp: -1 as P3FES_MESH_GLCACHE says

namespace p3fes::native_renderer
{
namespace
{
// Position, uv, colour: the CPU shading never needs the normal in the vertex buffer (see mesh_regen.h).
using GpuVertex = detail::MeshGpuVertex;

struct GpuSkinVertex
{
    float position[3];
    float normal[3];
    float uv[2];
    std::uint8_t color[4];
    std::uint8_t bones[4];
    float weights[4];
};

struct GpuSkinPart
{
    GLuint vertexBuffer = 0;
    GLuint indexBuffer = 0;
    GLsizei indexCount = 0;
    std::vector<std::uint8_t> paletteBones;
    const void *vertexPlace = nullptr, *indexPlace = nullptr; // where the GPU reads the buffers, once drawn in batches
};

bool resourceDiagEnabled()
{
    static const bool enabled = [] {
        const char *value = std::getenv("P3FES_RESOURCE_DIAG");
        return value && *value == '1';
    }();
    return enabled && g_ps2Measuring.load(std::memory_order_relaxed);
}

// P3FES_MESH_FAST=0: scalar reference regeneration (skinning.h / lighting.h) instead of the NEON kernel.
// P3FES_MESH_REUSE=0: skinned parts regenerate every draw (the cache only serves unskinned parts).
bool meshFastRegenEnabled()
{
    static const bool enabled = [] {
        const char *value = std::getenv("P3FES_MESH_FAST");
        return !(value && *value == '0');
    }();
    return enabled;
}

bool gpuSkinDbgRigidOnly()
{
    static const bool enabled = [] {
        const char *value = std::getenv("P3FES_GPU_SKIN_DBG");
        return value && *value == '1';
    }();
    return enabled;
}

bool meshVerifyEnabled()
{
    static const bool enabled = [] {
        const char *value = std::getenv("P3FES_MESH_VERIFY");
        return value && *value == '1';
    }();
    return enabled;
}

bool meshBenchEnabled()
{
    static const bool enabled = [] {
        const char *value = std::getenv("P3FES_MESH_BENCH");
        return value && *value == '1';
    }();
    return enabled;
}

// P3FES_MESH_INSTANCES=0: one baked vertex buffer per mesh part, as before.
bool meshInstancesEnabled()
{
    static const bool enabled = [] {
        const char *value = std::getenv("P3FES_MESH_INSTANCES");
        return !(value && *value == '0');
    }();
    return enabled;
}

bool meshReuseEnabled()
{
    static const bool enabled = [] {
        const char *value = std::getenv("P3FES_MESH_REUSE");
        return !(value && *value == '0');
    }();
    return enabled;
}

// P3FES_MESH_GLCACHE=1: the mesh path remembers the GL state it set and skips redundant calls (each vitaGL
// enable / pointer / client-state call marks the fixed-function programs dirty, so a draw re-resolves them);
// the reset to the baseline state is deferred to the end of a run of consecutive mesh draws.
bool meshGlCacheEnabled()
{
    static const bool enabled = [] {
        const char *value = std::getenv("P3FES_MESH_GLCACHE");
        return value && *value == '1';
    }();
    return enabled;
}

// P3FES_MESH_MERGE=1 (implies the GL cache): consecutive small unskinned parts that share every piece of draw
// state are baked in world space into one client-array draw. P3FES_MESH_MERGE_VERTS = largest part merged.
bool meshMergeEnabled()
{
    static const bool enabled = [] {
        const char *value = std::getenv("P3FES_MESH_MERGE");
        return value && *value == '1';
    }();
    return enabled;
}

std::size_t meshMergeMaxVerts()
{
    static const std::size_t limit = [] {
        const char *value = std::getenv("P3FES_MESH_MERGE_VERTS");
        const long parsed = value ? std::strtol(value, nullptr, 10) : 256;
        return static_cast<std::size_t>(parsed > 0 ? std::min(parsed, 4096l) : 256l);
    }();
    return limit;
}

// P3FES_MESH_COPIES=0: every copy of a small mesh is a draw of its own, as before. See VitaGlRenderer::addCopy.
constexpr std::size_t kCopyMaxVerts = 128u;
bool meshCopiesEnabled()
{
    static const bool enabled = [] {
        const char *value = std::getenv("P3FES_MESH_COPIES");
        return !(value && *value == '0') && meshFastRegenEnabled();
    }();
    return enabled;
}

bool meshPhasesEnabled() // also: live request `phases`
{
    static const bool enabled = [] {
        const char *value = std::getenv("P3FES_MESH_PHASES");
        return value && *value == '1';
    }();
    return enabled || g_ps2MeshPhases.load(std::memory_order_relaxed);
}

// ScreenVertex already has the client-array layout required by vitaGL.
// Keep frame-owned data intact and let glDrawArrays consume it directly.
static_assert(std::is_standard_layout_v<ScreenVertex> && sizeof(ScreenVertex) == 24u &&
              offsetof(ScreenVertex, x) == 0u && offsetof(ScreenVertex, u) == 12u &&
              offsetof(ScreenVertex, color) == 20u);

struct FitViewport
{
    int x = 0;
    int y = 0;
    int width = 1;
    int height = 1;
};

FitViewport fitViewport(float sourceWidth, float sourceHeight)
{
    const int hostWidth = std::max(GetScreenWidth(), 1);
    const int hostHeight = std::max(GetScreenHeight(), 1);
    if (!(sourceWidth > 0.0f) || !(sourceHeight > 0.0f))
        return {0, 0, hostWidth, hostHeight};

    const float scale = std::min(hostWidth / sourceWidth, hostHeight / sourceHeight);
    const int width = std::clamp(static_cast<int>(std::lround(sourceWidth * scale)), 1, hostWidth);
    const int height = std::clamp(static_cast<int>(std::lround(sourceHeight * scale)), 1, hostHeight);
    return {(hostWidth - width) / 2, (hostHeight - height) / 2, width, height};
}

FitViewport ps2Viewport()
{
    // NTSC 640x448 is a storage raster with non-square pixels. The unpatched
    // guest camera expects a 4:3 display. vitaGL halves the viewport width
    // with an integer shift, but glScissor keeps the full width, so use the
    // closest even width (726 at 544 high) for both geometry and clears.
    const int hostWidth = std::max(GetScreenWidth(), 1);
    const int hostHeight = std::max(GetScreenHeight(), 1);
    constexpr float aspect = 4.0f / 3.0f;
    const auto nearestEven = [](float pixels) { return 2 * static_cast<int>(std::lround(pixels / 2)); };
    const int width = std::min(hostWidth, nearestEven(hostHeight * aspect));
    const int height = std::min(hostHeight, nearestEven(hostWidth / aspect));
    return {(hostWidth - width) / 2, (hostHeight - height) / 2, width, height};
}

struct GpuRigidVertex
{
    float position[3];
    float uv[2];
    std::uint8_t color[4];
    std::int16_t normal[4];
    float uv1[2]; // of a second texture
};

struct DrawPart
{
    GLuint vertexBuffer = 0;
    GLuint indexBuffer = 0;
    GLsizei indexCount = 0;
    std::array<std::uint8_t, 4> color{255, 255, 255, 255};
    std::string textureName;
    std::uint32_t materialIndex = 0;
    Material material{};
    std::vector<Vertex> sourceVertices;
    std::vector<GpuVertex> gpuVertices;
    std::vector<GpuSkinPart> gpuSkinParts;
    detail::StaticVertexCacheKey staticVertexCache;
    // One mesh is often drawn several times a frame with different model matrices (shop props).
    // The baked colours depend on the model matrix, so a single buffer per part was re-baked
    // for every copy, every frame. Other copies' buffers are parked here with their keys;
    // vertexBuffer / staticVertexCache above are the slot in use.
    //
    // A second texture layer (dual or environment pass) has its own copy of the vertices, with its own coordinates.
    // Writing those over the first layer's meant baking and uploading both again for every draw.
    struct LayerCopy
    {
        GLuint vertexBuffer = 0;
        std::uint64_t bake = 0; // the bake of the first layer it was made from, 0: none
        MeshDrawState::UvTransform uvTransform{};                      // dual pass
        Matrix4 model{};                                               // environment pass, from here on
        std::array<float, 3> frameRight{}, frameUp{};
        float coefficient = 0.0f;
        bool frameBufferAlpha = false;
    };
    struct Layers
    {
        std::uint64_t bake = 0; // number of the bake in vertexBuffer
        LayerCopy dual, env;
    };
    struct Instance
    {
        GLuint vertexBuffer = 0;
        detail::StaticVertexCacheKey key;
        std::uint32_t usedFrame = 0;
        Layers layers;
    };
    Layers layers;
    std::uint64_t cpuBake = 0; // the bake gpuVertices holds
    std::vector<Instance> instances;
    std::uint32_t slotUsedFrame = 0;
    // Lit rigid parts that move or change their light: the places and coordinates stay in vertexBuffer, the colours have a buffer
    // of their own, one for each copy drawn in a picture (drawColors).
    struct Colors
    {
        GLuint buffer = 0;
        detail::StaticVertexCacheKey key;
        std::uint32_t usedFrame = 0;
    };
    std::vector<Colors> colors;
    std::vector<detail::LitVertex> lit; // made with the first of them
    // The vertices of a rigid part with their directions, for the GPU (recordRigid), made at its first draw.
    GLuint gpuBuffer = 0;
    const void *gpuPlace = nullptr, *gpuIndexPlace = nullptr; // where the GPU reads this buffer and indexBuffer
    std::uint32_t draws = 0; // so far, up to 2
    bool gpuTried = false, gpuUsable = false, gpuSecondUv = false;
    std::vector<std::uint16_t> cpuIndices; // small unskinned parts only: triangle list, for the merged draws
    GLuint copyIndexBuffer = 0;            // the same list for `copyCapacity` copies one after the other (addCopy)
    std::uint32_t copyCapacity = 0;
    std::vector<std::uint8_t> usedBones; // skinned: bones with a usable weight in this part
    detail::SkinLayout skinLayout;       // skinned: rigid runs per bone, then blended vertices (mesh_regen.h)
    bool lighting = false;
    bool hasPrelight = false;
    bool hasNormals = false;
    bool skinned = false;
    bool solidVertices = false; // alpha 255 everywhere
};

struct SkinProgram
{
    GLuint program = 0;
    GLint mvp = -1, modelRows = -1, skinRows = -1, skinCount = -1;
    GLint uvRows = -1, materialColor = -1, materialTerms = -1, ambient = -1;
    GLint directionalCount = -1, directionalDirections = -1, directionalColors = -1;
    GLint localCount = -1, localPositions = -1, localDirections = -1, localCones = -1, localColors = -1;
    GLint sampler = -1, useTexture = -1, alphaEnabled = -1, alphaFunction = -1, alphaReference = -1;
    GLint fogEnabled = -1, fogRange = -1, fogColor = -1;
};

using Vec3 = std::array<float, 3>;

std::string textureKey(std::string_view name)
{
    std::string out(name);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char ch)
                   { return static_cast<char>(std::tolower(ch)); });
    return out;
}

GLenum rwWrapMode(MeshDrawState::SamplerState::Address address)
{
    switch (address)
    {
    case MeshDrawState::SamplerState::Address::Mirror: return GL_MIRRORED_REPEAT;
    case MeshDrawState::SamplerState::Address::Clamp: return GL_CLAMP_TO_EDGE;
    case MeshDrawState::SamplerState::Address::Wrap:
    default: return GL_REPEAT;
    }
}

struct ResolvedSampler
{
    GLenum wrapS = GL_REPEAT, wrapT = GL_REPEAT;
    bool linear = true;
    bool operator==(const ResolvedSampler &) const = default;
};

ResolvedSampler resolveMeshSampler(const MeshDrawState &state, const MeshDrawState::SamplerState *sampler)
{
    const bool materialSampler = sampler && sampler->valid;
    ResolvedSampler out;
    out.wrapS = materialSampler ? rwWrapMode(sampler->u) : (state.clampU ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    out.wrapT = materialSampler ? rwWrapMode(sampler->v) : (state.clampV ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    out.linear = materialSampler ? sampler->linearFilter : state.linearFilter;
    return out;
}

void applyMeshSampler(GLuint texture, const MeshDrawState &state,
                      const MeshDrawState::SamplerState *sampler = nullptr)
{
    if (!texture)
        return;
    const ResolvedSampler resolved = resolveMeshSampler(state, sampler);
    const GLenum wrapS = resolved.wrapS, wrapT = resolved.wrapT;
    const bool linear = resolved.linear;
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrapS);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrapT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
}

GLenum rwBlendFactor(std::uint8_t factor)
{
    switch (factor)
    {
    case 1u: return GL_ZERO;
    case 2u: return GL_ONE;
    case 3u: return GL_SRC_COLOR;
    case 4u: return GL_ONE_MINUS_SRC_COLOR;
    case 5u: return GL_SRC_ALPHA;
    case 6u: return GL_ONE_MINUS_SRC_ALPHA;
    case 7u: return GL_DST_ALPHA;
    case 8u: return GL_ONE_MINUS_DST_ALPHA;
    case 9u: return GL_DST_COLOR;
    case 10u: return GL_ONE_MINUS_DST_COLOR;
    case 11u: return GL_SRC_ALPHA_SATURATE;
    default: return GL_ONE;
    }
}

GLenum gsAlphaFunc(std::uint8_t function)
{
    switch (function & 0x7u)
    {
    case 0u: return GL_NEVER;
    case 1u: return GL_ALWAYS;
    case 2u: return GL_LESS;
    case 3u: return GL_LEQUAL;
    case 4u: return GL_EQUAL;
    case 5u: return GL_GEQUAL;
    case 6u: return GL_GREATER;
    case 7u: return GL_NOTEQUAL;
    default: return GL_ALWAYS;
    }
}

void applyAlphaTest(const AlphaTestState &alpha)
{
    if (!alpha.enabled)
    {
        glDisable(GL_ALPHA_TEST);
        return;
    }
    glEnable(GL_ALPHA_TEST);
    glAlphaFunc(gsAlphaFunc(alpha.function), alpha.reference / 255.0f);
}

void applyFog(const FogState &fog)
{
    if (!fog.enabled)
    {
        glDisable(GL_FOG);
        return;
    }
    const GLfloat color[4]{fog.color[0] / 255.0f, fog.color[1] / 255.0f, fog.color[2] / 255.0f, 1.0f};
    glEnable(GL_FOG);
    glFogi(GL_FOG_MODE, GL_LINEAR);
    glFogf(GL_FOG_START, fog.start);
    glFogf(GL_FOG_END, fog.end);
    glFogfv(GL_FOG_COLOR, color);
}

void applyShadeMode(bool gouraud)
{
    glShadeModel(gouraud ? GL_SMOOTH : GL_FLAT);
}

Vec3 subtract(const Vec3 &a, const Vec3 &b)
{
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

float dot(const Vec3 &a, const Vec3 &b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

Vec3 cross(const Vec3 &a, const Vec3 &b)
{
    return {
        a[1] * b[2] - a[2] * b[1],
        a[2] * b[0] - a[0] * b[2],
        a[0] * b[1] - a[1] * b[0],
    };
}

Vec3 normalized(const Vec3 &v)
{
    const float length = std::sqrt(dot(v, v));
    if (!(length > 1.0e-8f))
        return {0.0f, 0.0f, -1.0f};
    return {v[0] / length, v[1] / length, v[2] / length};
}

const char *kGpuSkinVertexCg = R"(
float3 safeNormalize(float3 v, float3 fallback)
{
    float n2 = dot(v, v);
    return n2 > 1.0e-16 ? v * rsqrt(n2) : fallback;
}
void main(float3 aPos, float3 aNormal, float2 aTex,
          float4 aColor, float4 aBones, float4 aWeights,
          uniform float4 uMVP[4], uniform float4 uModelRows[3],
          uniform float4 uSkinRows[72], uniform int uSkinCount,
          uniform float4 uUvRows[2], uniform float4 uMaterialColor,
          uniform float4 uMaterialTerms, uniform float4 uAmbient,
          uniform int uDirectionalCount, uniform float4 uDirectionalDirections[4],
          uniform float4 uDirectionalColors[4], uniform int uLocalCount,
          uniform float4 uLocalPositions[4], uniform float4 uLocalDirections[4],
          uniform float4 uLocalCones[4], uniform float4 uLocalColors[4],
          float4 out oPosition : POSITION, float2 out vTex : TEXCOORD0,
          float4 out vColor : COLOR)
{
    float3 p = aPos;
    float3 n = aNormal;
    float weightSum = 0.0;
    float3 skinnedPosition = float3(0.0, 0.0, 0.0);
    float3 skinnedNormal = float3(0.0, 0.0, 0.0);
@@SKIN_LOOP@@
    if (weightSum > 1.0e-8)
    {
        p = skinnedPosition / weightSum;
        if (dot(skinnedNormal, skinnedNormal) > 1.0e-16)
            n = safeNormalize(skinnedNormal, n);
    }

    float4 p4 = float4(p, 1.0);
    float4 clip;
    clip.x = dot(uMVP[0], p4);
    clip.y = dot(uMVP[1], p4);
    clip.z = dot(uMVP[2], p4);
    clip.w = dot(uMVP[3], p4);
    oPosition = clip;

    float2 uv;
    uv.x = dot(uUvRows[0].xy, aTex) + uUvRows[0].z;
    uv.y = dot(uUvRows[1].xy, aTex) + uUvRows[1].z;
    vTex = uv;

    float3 transformedNormal = float3(dot(uModelRows[0].xyz, n),
                                     dot(uModelRows[1].xyz, n),
                                     dot(uModelRows[2].xyz, n));
    float3 worldNormal = dot(transformedNormal, transformedNormal) > 1.0e-16
        ? safeNormalize(transformedNormal, transformedNormal) : transformedNormal;
    float3 worldPos = float3(dot(uModelRows[0], p4),
                             dot(uModelRows[1], p4),
                             dot(uModelRows[2], p4));
    float3 rgb = float3(0.0, 0.0, 0.0);
    if (uDirectionalCount >= 0)
    {
        rgb += aColor.rgb * uAmbient.w;
        rgb += uAmbient.rgb;
        for (int light = 0; light < 4; ++light)
        {
            if (light < uDirectionalCount)
            {
                float diffuse = max(0.0, -dot(worldNormal, uDirectionalDirections[light].xyz));
                rgb += diffuse * uDirectionalColors[light].rgb * uMaterialTerms.y;
            }
        }
        for (int light = 0; light < 4; ++light)
        {
            if (light < uLocalCount)
            {
                float3 delta = worldPos - uLocalPositions[light].xyz;
                float distance = length(delta);
                float radius = uLocalPositions[light].w;
                if (distance > 1.0e-8 && radius > 1.0e-8)
                {
                    float3 direction = delta / distance;
                    float attenuation = max(0.0, 1.0 - distance / radius);
                    float diffuse = max(0.0, -dot(worldNormal, direction));
                    float kind = uLocalDirections[light].w;
                    if (kind > 0.5)
                    {
                        float coneCos = -uLocalCones[light].x;
                        float denom = 1.0 - coneCos;
                        float pointCos = dot(direction, uLocalDirections[light].xyz);
                        float falloff = abs(denom) > 1.0e-6 ? (pointCos - coneCos) / denom : 0.0;
                        if (falloff < 0.0)
                            diffuse = 0.0;
                        float hardSpot = kind < 1.5 ? 1.0 : 0.0;
                        diffuse *= max(falloff, hardSpot);
                    }
                    rgb += diffuse * uLocalColors[light].rgb * attenuation * uMaterialTerms.y;
                }
            }
        }
    }
    else
        rgb = aColor.rgb;

    float3 materialRgb = floor(saturate(rgb) * uMaterialColor.rgb * 255.0 + 0.5) / 255.0;
    float materialAlpha = floor(aColor.a * uMaterialColor.a * 255.0 + 0.5) / 255.0;
    vColor = float4(materialRgb, materialAlpha);
}
)";

const char *kGpuSkinFragmentCg = R"(
float4 main(float2 vTex : TEXCOORD0, float4 vColor : COLOR, float4 coords : WPOS,
            uniform sampler2D uTexture, uniform int uUseTexture,
            uniform int uAlphaEnabled, uniform int uAlphaFunction, uniform float uAlphaReference,
            uniform int uFogEnabled, uniform float2 uFogRange, uniform float4 uFogColor) : COLOR
{
    float4 color = vColor;
    if (uUseTexture != 0)
        color *= tex2D(uTexture, vTex);
    if (uAlphaEnabled != 0)
    {
        float alpha = color.a;
        float reference = uAlphaReference;
        bool passes = uAlphaFunction == 0 ? false :
                    uAlphaFunction == 1 ? true :
                    uAlphaFunction == 2 ? alpha < reference :
                    uAlphaFunction == 3 ? alpha <= reference :
                    uAlphaFunction == 4 ? alpha == reference :
                    uAlphaFunction == 5 ? alpha >= reference :
                    uAlphaFunction == 6 ? alpha > reference : alpha != reference;
        if (!passes)
            discard;
    }
    if (uFogEnabled != 0)
    {
        float range = uFogRange.y - uFogRange.x;
        float fogDistance = coords.z / coords.w;
        float amount = abs(range) > 1.0e-8 ? saturate((uFogRange.y - fogDistance) / range) : 0.0;
        color.rgb = lerp(uFogColor.rgb, color.rgb, amount);
    }
    return color;
}
)";

// The same for a solid part (see solidPart): a shader that can discard costs the GPU its early depth test.
const char *kGpuSkinSolidFragmentCg = R"(
float4 main(float2 vTex : TEXCOORD0, float4 vColor : COLOR, float4 coords : WPOS,
            uniform sampler2D uTexture, uniform int uFogEnabled, uniform float2 uFogRange, uniform float4 uFogColor) : COLOR
{
    float4 color = vColor * tex2D(uTexture, vTex);
    if (uFogEnabled != 0)
    {
        float range = uFogRange.y - uFogRange.x;
        float fogDistance = coords.z / coords.w;
        float amount = abs(range) > 1.0e-8 ? saturate((uFogRange.y - fogDistance) / range) : 0.0;
        color.rgb = lerp(uFogColor.rgb, color.rgb, amount);
    }
    return color;
}
)";

// P3FES_GPU_SKIN_DBG=2 unrolls the four influences with constant component selectors instead of indexing the
// attribute vectors with the loop counter (bisecting the garbled GPU skinning).
std::string gpuSkinVertexSource()
{
    std::string source = kGpuSkinVertexCg;
    const char *loop = R"(    for (int influence = 0; influence < 4; ++influence)
    {
        float weight = aWeights[influence];
        int bone = (int)aBones[influence];
        if (weight > 0.0 && bone >= 0 && bone < uSkinCount)
        {
            int base = bone * 3;
            float4 p4 = float4(p, 1.0);
            skinnedPosition.x += dot(uSkinRows[base], p4) * weight;
            skinnedPosition.y += dot(uSkinRows[base + 1], p4) * weight;
            skinnedPosition.z += dot(uSkinRows[base + 2], p4) * weight;
            float4 n4 = float4(n, 0.0);
            skinnedNormal.x += dot(uSkinRows[base], n4) * weight;
            skinnedNormal.y += dot(uSkinRows[base + 1], n4) * weight;
            skinnedNormal.z += dot(uSkinRows[base + 2], n4) * weight;
            weightSum += weight;
        }
    }
)";
    std::string body = loop;
    const char *dbg = std::getenv("P3FES_GPU_SKIN_DBG");
    if (dbg && *dbg == '2')
    {
        body.clear();
        for (const char *c : {"x", "y", "z", "w"})
        {
            body += std::string("    {\n        float weight = aWeights.") + c + ";\n        int bone = (int)(aBones." + c +
                    ");\n        if (weight > 0.0 && bone >= 0 && bone < uSkinCount)\n        {\n"
                    "            int base = bone * 3;\n            float4 p4 = float4(p, 1.0);\n"
                    "            skinnedPosition.x += dot(uSkinRows[base], p4) * weight;\n"
                    "            skinnedPosition.y += dot(uSkinRows[base + 1], p4) * weight;\n"
                    "            skinnedPosition.z += dot(uSkinRows[base + 2], p4) * weight;\n"
                    "            float4 n4 = float4(n, 0.0);\n"
                    "            skinnedNormal.x += dot(uSkinRows[base], n4) * weight;\n"
                    "            skinnedNormal.y += dot(uSkinRows[base + 1], n4) * weight;\n"
                    "            skinnedNormal.z += dot(uSkinRows[base + 2], n4) * weight;\n"
                    "            weightSum += weight;\n        }\n    }\n";
        }
    }
    const std::string marker = "@@SKIN_LOOP@@\n";
    source.replace(source.find(marker), marker.size(), body);
    return source;
}

GLuint compileCg(GLenum type, const char *source)
{
    GLuint shader = glCreateShader(type);
    if (!shader)
        return 0;
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
        char log[2048]{};
        GLsizei length = 0;
        glGetShaderInfoLog(shader, sizeof(log), &length, log);
        std::fprintf(stderr, "[native-skin] shader compile failed: %.*s\n", static_cast<int>(length), log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

bool initializeSkinProgram(SkinProgram &skin, bool solid = false)
{
    const std::string vertexSource = gpuSkinVertexSource();
    const GLuint vertex = compileCg(GL_CG_VERTEX_SHADER_EXT, vertexSource.c_str());
    const GLuint fragment = compileCg(GL_CG_FRAGMENT_SHADER_EXT, solid ? kGpuSkinSolidFragmentCg : kGpuSkinFragmentCg);
    if (!vertex || !fragment)
    {
        if (vertex) glDeleteShader(vertex);
        if (fragment) glDeleteShader(fragment);
        return false;
    }
    GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glBindAttribLocation(program, 0, "aPos");
    glBindAttribLocation(program, 1, "aTex");
    glBindAttribLocation(program, 2, "aColor");
    glBindAttribLocation(program, 3, "aBones");
    glBindAttribLocation(program, 4, "aWeights");
    glBindAttribLocation(program, 5, "aNormal");
    glLinkProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked)
    {
        char log[2048]{};
        GLsizei length = 0;
        glGetProgramInfoLog(program, sizeof(log), &length, log);
        std::fprintf(stderr, "[native-skin] program link failed: %.*s\n", static_cast<int>(length), log);
        glDeleteProgram(program);
        return false;
    }
    skin.program = program;
    const auto uniformLocation = [program](const char *name) {
        GLint location = glGetUniformLocation(program, name);
        if (location < 0)
        {
            std::string base(name);
            const std::size_t suffix = base.find("[0]");
            if (suffix != std::string::npos)
                location = glGetUniformLocation(program, base.substr(0, suffix).c_str());
        }
        return location;
    };
#define SKIN_LOC(field, name) skin.field = uniformLocation(name)
    SKIN_LOC(mvp, "uMVP[0]"); SKIN_LOC(modelRows, "uModelRows[0]"); SKIN_LOC(skinRows, "uSkinRows[0]");
    SKIN_LOC(skinCount, "uSkinCount"); SKIN_LOC(uvRows, "uUvRows[0]");
    SKIN_LOC(materialColor, "uMaterialColor"); SKIN_LOC(materialTerms, "uMaterialTerms"); SKIN_LOC(ambient, "uAmbient");
    SKIN_LOC(directionalCount, "uDirectionalCount"); SKIN_LOC(directionalDirections, "uDirectionalDirections[0]");
    SKIN_LOC(directionalColors, "uDirectionalColors[0]"); SKIN_LOC(localCount, "uLocalCount");
    SKIN_LOC(localPositions, "uLocalPositions[0]"); SKIN_LOC(localDirections, "uLocalDirections[0]");
    SKIN_LOC(localCones, "uLocalCones[0]");
    SKIN_LOC(localColors, "uLocalColors[0]"); SKIN_LOC(sampler, "uTexture"); SKIN_LOC(useTexture, "uUseTexture");
    SKIN_LOC(alphaEnabled, "uAlphaEnabled"); SKIN_LOC(alphaFunction, "uAlphaFunction");
    SKIN_LOC(alphaReference, "uAlphaReference"); SKIN_LOC(fogEnabled, "uFogEnabled");
    SKIN_LOC(fogRange, "uFogRange"); SKIN_LOC(fogColor, "uFogColor");
#undef SKIN_LOC
    const GLint required[] = {skin.mvp, skin.modelRows, skin.skinRows, skin.skinCount, skin.uvRows,
                              skin.materialColor, skin.materialTerms, skin.ambient,
                              skin.directionalCount, skin.directionalDirections, skin.directionalColors,
                              skin.localCount, skin.localPositions, skin.localDirections, skin.localCones,
                              skin.localColors, skin.sampler, skin.fogEnabled, skin.fogRange, skin.fogColor,
                              solid ? 0 : skin.useTexture, solid ? 0 : skin.alphaEnabled,
                              solid ? 0 : skin.alphaFunction, solid ? 0 : skin.alphaReference};
    for (GLint location : required)
        if (location < 0)
        {
            std::fprintf(stderr, "[native-skin] required shader uniform was optimized out\n");
            glDeleteProgram(program);
            skin = {};
            return false;
        }
    return true;
}

// Lit parts whole on the GPU: rigid ones, bent ones, and the reflection drawn over them. All numbers of a draw go over in one
// call (uDraw), for the calls cost more than the numbers. The lights come in the part's own directions, so a rigid part
// needs no matrix but the one of the picture. One light source text for all, so that a reflection lies exactly on its part.
//   0-3 rows of the whole transform, 4 material colour, then
//   colours:    5, 6 texture transform, 7 ambient light (w: 1 with colours of the vertices), 8-11 directions, 12-15 colours
//   reflection: 5 right (w: strength), 6 up (w: 1 when the alpha of the part counts), 7 y: 0
//   plain:      5, 6 texture transform, 7: 0. No light: the colours of the vertices
// Bent: 16-87 three rows for each of up to 24 bones.
// Not plain: the w of 8-10 and 12-14 are what the model does to the length of a normal (a part can be stretched one way).
std::string gpuMeshVertexSource(bool bent, bool reflection, bool plain = false)
{
    std::string source = "void main(float3 aPos, float2 aTex, float4 aColor, float4 aNormal,\n";
    if (bent)
        source += "          float4 aBones, float4 aWeights,\n";
    source += std::string("          uniform float4 uDraw[") + (plain ? "8" : bent ? "88" : "16") + R"(],
          float4 out vPosition : POSITION, float2 out vTex : TEXCOORD0, float4 out vColor : COLOR)
{
    float4 p = float4(aPos, 1.0);
    float3 n = aNormal.xyz;
)";
    if (bent)
        source += R"(    float4 q = float4(n, 0.0);
    float3 place = float3(0.0, 0.0, 0.0), direction = float3(0.0, 0.0, 0.0);
    float weights = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        int bone = (int)aBones[i] * 3 + 16;
        float w = aWeights[i];
        place += float3(dot(uDraw[bone], p), dot(uDraw[bone + 1], p), dot(uDraw[bone + 2], p)) * w;
        direction += float3(dot(uDraw[bone], q), dot(uDraw[bone + 1], q), dot(uDraw[bone + 2], q)) * w;
        weights += w;
    }
    p = float4(place / weights, 1.0);
    n = direction * rsqrt(max(dot(direction, direction), 1.0e-16));
)";
    source += "    vPosition = float4(dot(uDraw[0], p), dot(uDraw[1], p), dot(uDraw[2], p), dot(uDraw[3], p));\n";
    if (!plain)
        source += R"(    n *= rsqrt(max(dot(float3(uDraw[8].w, uDraw[9].w, uDraw[10].w), n * n) + dot(float3(uDraw[12].w, uDraw[13].w, uDraw[14].w), n.xxy * n.yzz), 1.0e-16));
)";
    if (reflection)
        source += R"(    vTex = float2(0.5 * dot(uDraw[5].xyz, n) + 0.5, 0.5 - 0.5 * dot(uDraw[6].xyz, n)) + aTex * uDraw[7].y;
    float level = uDraw[5].w * (uDraw[6].w > 0.5 ? aColor.a * uDraw[4].a : 1.0);
    vColor = float4(level, level, level, 1.0);
}
)";
    else if (plain)
        source += R"(    vTex = float2(dot(uDraw[5].xy, aTex) + uDraw[5].z, dot(uDraw[6].xy, aTex) + uDraw[6].z) + n.xy * uDraw[7].x;
    vColor = aColor * uDraw[4];
}
)";
    else
        source += R"(    vTex = float2(dot(uDraw[5].xy, aTex) + uDraw[5].z, dot(uDraw[6].xy, aTex) + uDraw[6].z);
    float3 light = aColor.rgb * uDraw[7].w + uDraw[7].rgb;
    light += max(0.0, dot(uDraw[8].xyz, n)) * uDraw[12].rgb;
    light += max(0.0, dot(uDraw[9].xyz, n)) * uDraw[13].rgb;
    light += max(0.0, dot(uDraw[10].xyz, n)) * uDraw[14].rgb;
    light += max(0.0, dot(uDraw[11].xyz, n)) * uDraw[15].rgb;
    vColor = float4(saturate(light) * uDraw[4].rgb, aColor.a * uDraw[4].a);
}
)";
    return source;
}
// test: 0 none, 1 alpha >= uTest, 2 alpha > uTest, 3 alpha < uTest, 4 alpha <= uTest
std::string gpuMeshFragmentSource(int test, bool fog)
{
    const char *type = test ? "float4" : "half4";
    std::string source = std::string("half4 main(float2 vTex : TEXCOORD0, ") + type + " vColor : COLOR, uniform sampler2D uTexture";
    if (fog)
        source += ", float4 coords : WPOS, uniform float4 uFog[2]";
    if (test)
        source += ", uniform float uTest";
    source += std::string(") : COLOR\n{\n    ") + type + " color = vColor * tex2D<" + type + ">(uTexture, vTex);\n";
    if (test)
    {
        const char *const fails[] = {"", "<", "<=", ">=", ">"};
        source += std::string("    if (color.a ") + fails[test] + " uTest) discard;\n";
    }
    if (fog)
        source += "    float amount = saturate((uFog[1].x - coords.z / coords.w) * uFog[1].y);\n    color.rgb = lerp(uFog[0].rgb, color.rgb, amount);\n";
    return source + "    return color;\n}\n";
}
struct GpuMeshProgram
{
    GLuint program = 0;
    GLint draw = -1, fog = -1, test = -1;
    bool tried = false;
};

// Two-step sprites in one (see offerVeil)
const char *kVeilVertexCg = R"(
void main(float3 aPos, float2 aShape, float2 aPicture, float4 aColor, uniform float4 uPlace,
          float4 out vPosition : POSITION, float2 out vShape : TEXCOORD0, float2 out vPicture : TEXCOORD1, float4 out vColor : COLOR)
{
    vPosition = float4(aPos.x * uPlace.x + uPlace.y, aPos.y * uPlace.z + uPlace.w, 1.0 - 2.0 * aPos.z, 1.0);
    vShape = aShape;
    vPicture = aPicture;
    vColor = aColor;
}
)";
const char *kVeilFragmentCg = R"(
half4 main(float2 vShape : TEXCOORD0, float2 vPicture : TEXCOORD1, half4 vColor : COLOR,
           uniform sampler2D uShape, uniform sampler2D uPicture) : COLOR
{
    half shape = tex2D<half4>(uShape, vShape).a;
    half3 picture = tex2D<half4>(uPicture, vPicture).rgb;
    return half4(picture * vColor.rgb, shape * vColor.a);
}
)";
struct VeilProgram
{
    GLuint program = 0;
    GLint place = -1, shape = -1, picture = -1;
};
bool initializeVeilProgram(VeilProgram &veil)
{
    const GLuint vertex = compileCg(GL_CG_VERTEX_SHADER_EXT, kVeilVertexCg);
    const GLuint fragment = vertex ? compileCg(GL_CG_FRAGMENT_SHADER_EXT, kVeilFragmentCg) : 0u;
    if (!fragment)
    {
        if (vertex) glDeleteShader(vertex);
        return false;
    }
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glBindAttribLocation(program, 0, "aPos");
    glBindAttribLocation(program, 1, "aShape");
    glBindAttribLocation(program, 2, "aPicture");
    glBindAttribLocation(program, 3, "aColor");
    glLinkProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    veil = {program, glGetUniformLocation(program, "uPlace"), glGetUniformLocation(program, "uShape"), glGetUniformLocation(program, "uPicture")};
    if (linked && veil.place >= 0 && veil.shape >= 0 && veil.picture >= 0)
        return true;
    std::fprintf(stderr, "[native-veil] the program cannot be used\n");
    glDeleteProgram(program);
    veil = {};
    return false;
}

std::array<float, 16> lookAt(const Camera &camera)
{
    const Vec3 eye = camera.position;
    const Vec3 forward = normalized(subtract(camera.target, eye));
    Vec3 side = normalized(cross(forward, camera.up));
    if (!(dot(side, side) > 0.5f))
        side = {1.0f, 0.0f, 0.0f};
    const Vec3 up = cross(side, forward);

    // Column-major OpenGL view matrix.
    return {
        side[0], up[0], -forward[0], 0.0f,
        side[1], up[1], -forward[1], 0.0f,
        side[2], up[2], -forward[2], 0.0f,
        -dot(side, eye), -dot(up, eye), dot(forward, eye), 1.0f,
    };
}

bool appendIndex(std::vector<std::uint16_t> &out, std::uint32_t index, std::string &error)
{
    if (index > std::numeric_limits<std::uint16_t>::max())
    {
        error = "Vita backend currently supports 16-bit mesh indices";
        return false;
    }
    out.push_back(static_cast<std::uint16_t>(index));
    return true;
}

std::vector<std::uint16_t> triangleList(const MeshData &mesh, const Submesh &submesh, std::string &error)
{
    const std::size_t begin = submesh.firstIndex;
    if (begin > mesh.indices.size() || submesh.indexCount > mesh.indices.size() - begin)
    {
        error = "submesh index range is outside the mesh index buffer";
        return {};
    }
    const std::size_t end = begin + submesh.indexCount;
    std::vector<std::uint16_t> out;
    if (!mesh.triangleStrip)
    {
        out.reserve(submesh.indexCount);
        for (std::size_t i = begin; i < end; ++i)
            if (!appendIndex(out, mesh.indices[i], error))
                return {};
        return out;
    }

    for (std::size_t i = begin + 2; i < end; ++i)
    {
        std::uint32_t a = mesh.indices[i - 2];
        std::uint32_t b = mesh.indices[i - 1];
        const std::uint32_t c = mesh.indices[i];
        if (a == b || b == c || a == c)
            continue;
        if (((i - begin) & 1u) != 0u)
            std::swap(a, b);
        if (!appendIndex(out, a, error) || !appendIndex(out, b, error) || !appendIndex(out, c, error))
            return {};
    }
    return out;
}

struct BufferGone
{
    GLuint buffer;
    std::uint32_t pictures; // until it can go
};
std::vector<BufferGone> g_buffersGone;

void deleteParts(std::vector<DrawPart> &parts)
{
    for (DrawPart &part : parts)
    {
        for (GpuSkinPart &skin : part.gpuSkinParts)
        {
            for (const GLuint buffer : {skin.vertexBuffer, skin.indexBuffer})
                if (buffer && skin.vertexPlace) // see gpuBuffer below
                    g_buffersGone.push_back({buffer, 6u});
                else if (buffer)
                    glDeleteBuffers(1, &buffer);
        }
        if (part.vertexBuffer)
            glDeleteBuffers(1, &part.vertexBuffer);
        const auto deleteLayers = [](DrawPart::Layers &layers) {
            for (DrawPart::LayerCopy *copy : {&layers.dual, &layers.env})
                if (copy->vertexBuffer)
                    glDeleteBuffers(1, &copy->vertexBuffer);
        };
        deleteLayers(part.layers);
        for (DrawPart::Instance &instance : part.instances)
        {
            if (instance.vertexBuffer)
                glDeleteBuffers(1, &instance.vertexBuffer);
            deleteLayers(instance.layers);
        }
        if (part.gpuBuffer)
        {
            // Drawn in batches that vitaGL knows only the first buffer of: it would give the memory away under the GPU's eyes.
            g_buffersGone.push_back({part.gpuBuffer, 6u});
            g_buffersGone.push_back({part.indexBuffer, 6u});
            part.indexBuffer = 0;
        }
        for (DrawPart::Colors &colors : part.colors)
            if (colors.buffer)
                glDeleteBuffers(1, &colors.buffer);
        if (part.indexBuffer)
            glDeleteBuffers(1, &part.indexBuffer);
        if (part.copyIndexBuffer)
            glDeleteBuffers(1, &part.copyIndexBuffer);
    }
    parts.clear();
}

class VitaGlRenderer final : public Renderer
{
public:
    ~VitaGlRenderer() override { close(); }

    bool open(int width, int height, const char *title, std::string &error) override
    {
        if (m_open)
            return true;
        m_merge.enabled = meshMergeEnabled();
        m_gl.on = meshGlCacheEnabled() || m_merge.enabled;
        // In the Vita runtime vitaGL is already initialized by the host shim.
        // Borrow that one global context; only the standalone viewer creates
        // and later destroys its own window/context.
        if (!IsWindowReady())
        {
            SetConfigFlags(FLAG_VSYNC_HINT);
            InitWindow(width, height, title);
            m_ownsWindow = true;
        }
        if (!IsWindowReady())
        {
            error = "vitaGL host window did not initialize";
            return false;
        }
        // GPU skinning + lighting (default on; P3FES_GPU_SKIN=0 keeps the CPU path). It was garbled until the
        // bone index was read as (int)(aBones + 0.5): the runtime shader compiler runs with fast integer math, whose
        // float->int conversion rounds to nearest, so the +0.5 moved every bone index to a neighbour.
        const char *gpuSkin = std::getenv("P3FES_GPU_SKIN");
        if (!(gpuSkin && *gpuSkin == '0'))
        {
            std::lock_guard<std::recursive_mutex> lock(ps2xVitaGlMutex());
            GLint uniformVectors = 0, vertexAttributes = 0;
            glGetIntegerv(GL_MAX_VERTEX_UNIFORM_VECTORS, &uniformVectors);
            glGetIntegerv(GL_MAX_VERTEX_ATTRIBS, &vertexAttributes);
            std::fprintf(stderr, "[native-skin] limits vertex-uniform-vec4=%d attributes=%d batch-bones=24\n",
                         uniformVectors, vertexAttributes);
            // Budget includes 72 palette rows and the remaining camera,
            // material and four directional/four local light parameters.
            if (uniformVectors >= 111 && vertexAttributes >= 6)
            {
                m_gpuSkinEnabled = initializeSkinProgram(m_skinProgram);
                if (m_gpuSkinEnabled)
                    initializeSkinProgram(m_skinSolidProgram, true); // without it the other one is used
            }
            else
                std::fprintf(stderr, "[native-skin] insufficient shader limits; keeping CPU skinning\n");
            if (!m_gpuSkinEnabled)
                std::fprintf(stderr, "[native-skin] GPU route unavailable; keeping CPU skinning\n");
        }
        if (const char *veil = std::getenv("P3FES_VEILS"); !(veil && *veil == '0'))
        {
            std::lock_guard<std::recursive_mutex> lock(ps2xVitaGlMutex());
            initializeVeilProgram(m_veilProgram);
        }
        if (const char *v = std::getenv("P3FES_GPU_MESHES"); !(v && *v == '0'))
        {
            std::lock_guard<std::recursive_mutex> lock(ps2xVitaGlMutex());
            compileGpuMeshes();
        }
        m_open = true;
        return true;
    }

    void close() override
    {
        if (!m_open)
            return;
        reportSkinStats();
        {
            std::lock_guard<std::recursive_mutex> lock(ps2xVitaGlMutex());
            for (auto &[id, parts] : m_meshes)
                deleteParts(parts);
            m_meshes.clear();
            for (auto &[name, target] : m_targets)
                if (target.framebuffer)
                    glDeleteFramebuffers(1, &target.framebuffer);
            m_targets.clear();
            for (SpareTarget &spare : m_spareTargets)
            {
                glDeleteFramebuffers(1, &spare.target.framebuffer);
                glDeleteTextures(1, &spare.texture);
            }
            m_spareTargets.clear();
            m_target = nullptr;
            flushScreenBatch();
            for (GLuint &buffer : m_copies.buffers)
                if (buffer)
                {
                    glDeleteBuffers(1, &buffer);
                    buffer = 0;
                }
            for (const GLuint page : m_atlasPages)
                glDeleteTextures(1, &page);
            m_atlasPages.clear();
            m_atlas.clear();
            closeHd();
            deleteGone(true);
            m_smallTextures.clear();
            for (auto &[name, texture] : m_textures)
                if (texture)
                    glDeleteTextures(1, &texture);
            m_textures.clear();
            m_textureSizes.clear();
            if (m_skinProgram.program)
                glDeleteProgram(m_skinProgram.program);
            m_skinProgram = {};
            if (m_skinSolidProgram.program)
                glDeleteProgram(m_skinSolidProgram.program);
            m_skinSolidProgram = {};
            if (m_veilProgram.program)
                glDeleteProgram(m_veilProgram.program);
            m_veilProgram = {};
            m_gpuSkinEnabled = false;
            m_gpuSkinReportFrames = 0;
            m_gpuSkinDraws = 0;
            m_gpuSkinCpuFallbacks = 0;
            m_gpuSkinFallbackReasons.fill(0u);
        }
        if (m_ownsWindow)
            CloseWindow();
        m_ownsWindow = false;
        m_open = false;
    }

    bool shouldClose() const override { return !m_open || WindowShouldClose(); }
    void setTargetFps(int fps) override { SetTargetFPS(fps); }

    bool uploadTexture(const TextureData &source, std::string &error) override
    {
        if (!m_open)
        {
            error = "renderer is not open";
            return false;
        }
        if (source.name.empty() || !source.complete())
        {
            error = "invalid RGBA texture payload";
            return false;
        }

        std::lock_guard<std::recursive_mutex> lock(ps2xVitaGlMutex());
        flushScreenBatch(); // pending quads sample the old pixels
        const std::string key = textureKey(source.name);
        if (m_targets.find(key) != m_targets.end())
            return true; // the name is a render target: its pixels come from beginTextureTarget passes
        if (source.compact())
        {
            if (m_textures.find(key) != m_textures.end())
                removeTextureLocked(source.name);
            else
            {
                leaveMesh();
                dropSmallTexture(key);
            }
            void *memory = nullptr;
            const GLuint texture = makeCompact(source, memory);
            if (!texture)
            {
                error = "no memory for a compact texture";
                return false;
            }
            m_textures.emplace(key, texture);
            m_compactMemory[texture] = memory;
            m_textureSizes.emplace(key, std::array<std::uint32_t, 2>{source.width, source.height});
            if (source.lowestAlpha == 255u)
                m_solidTextures.insert(texture);
            else
                m_solidTextures.erase(texture);
            return true;
        }
        const auto existing = m_textures.find(key);
        const auto size = m_textureSizes.find(key);
        if (existing != m_textures.end() && m_compactMemory.count(existing->second) == 0u && size != m_textureSizes.end() &&
            size->second[0] == source.width && size->second[1] == source.height)
        {
            glBindTexture(GL_TEXTURE_2D, existing->second);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(source.width),
                            static_cast<GLsizei>(source.height), GL_RGBA, GL_UNSIGNED_BYTE,
                            m_swizzledTextures.count(existing->second) != 0u ? swizzled(source) : source.rgba.data());
            markSolid(existing->second, source);
            storeSmallTexture(key, source);
            return true;
        }
        if (existing != m_textures.end())
            removeTextureLocked(source.name);
        else // its HD picture may be there already
        {
            leaveMesh();
            dropSmallTexture(key);
        }
        GLuint texture = 0;
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        const bool inSquares = texture != 0u && g_ps2SwizzleTextures.load(std::memory_order_relaxed) && detail::canSwizzle(source.width, source.height);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(source.width), static_cast<GLsizei>(source.height),
                     0, GL_RGBA, GL_UNSIGNED_BYTE, inSquares ? swizzled(source) : source.rgba.data());
        m_swizzledTextures.erase(texture);
        if (SceGxmTexture *const gxm = inSquares ? vglGetGxmTexture(GL_TEXTURE_2D) : nullptr)
        {
            // Only the type in the texture's words differs (3 bits: 3 linear, 5 swizzled), so vitaGL's own handling goes on.
            std::uint32_t words[4];
            static_assert(sizeof(words) == sizeof(*gxm));
            std::memcpy(words, gxm, sizeof(words));
            words[1] = (words[1] & 0x1FFFFFFFu) | 0xA0000000u;
            std::memcpy(gxm, words, sizeof(words));
            m_swizzledTextures.insert(texture);
        }
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        if (!texture)
        {
            error = "vitaGL failed to allocate texture";
            return false;
        }
        m_textures.emplace(key, texture);
        markSolid(texture, source);
        m_textureSizes.emplace(key, std::array<std::uint32_t, 2>{source.width, source.height});
        storeSmallTexture(key, source);
        return true;
    }

    std::shared_ptr<HdMemory> beginHdTexture(std::string_view name, std::uint32_t width, std::uint32_t height, bool ahead) override
    {
        std::lock_guard<std::recursive_mutex> lock(ps2xVitaGlMutex());
        const std::string key = textureKey(name);
        const std::size_t bytes = static_cast<std::size_t>(width) * height;
        const auto twoToThe = [](std::uint32_t v) { return v >= 8u && v <= 2048u && (v & (v - 1u)) == 0u; };
        if (!twoToThe(width) || !twoToThe(height) || (!ahead && m_textures.find(key) == m_textures.end()) || m_hd.count(key) != 0u ||
            (ahead && m_hdBytes + bytes > kHdMostAhead) || hdFree() < bytes + (ahead ? 2u : 1u) * kHdLeaveFree)
            return nullptr;
        auto memory = std::make_shared<HdMemory>();
        const GLuint texture = makeHdObject(width, height, memory->pixels);
        if (!texture)
            return nullptr;
        m_hd.emplace(key, HdTexture{texture, memory, bytes, m_frameNumber});
        m_hdBytes += bytes;
        return memory;
    }

    bool placeHdSmall(std::string_view name, std::uint32_t width, std::uint32_t height, const std::uint8_t *blocks) override
    {
        std::lock_guard<std::recursive_mutex> lock(ps2xVitaGlMutex());
        const std::string key = textureKey(name);
        if (!detail::screenAtlasEnabled() || m_textures.find(key) == m_textures.end() || m_hdSmall.count(key) != 0u)
            return false;
        const int w = static_cast<int>(width / 2u), h = static_cast<int>(height / 2u); // in blocks
        const detail::AtlasSlot slot = m_hdAtlas.allocate(w, h, m_frameNumber);
        if (!slot.valid())
            return false;
        while (static_cast<int>(m_hdPages.size()) <= slot.page)
        {
            HdPage page;
            if (hdFree() >= kHdPageBlocks * kHdPageBlocks * 16u + kHdLeaveFree)
                page.texture = makeHdObject(kHdPageBlocks * 4u, kHdPageBlocks * 4u, page.pixels);
            if (!page.texture)
            {
                m_hdAtlas.release(slot, m_frameNumber);
                return false;
            }
            m_hdPages.push_back(page);
            m_hdBytes += kHdPageBlocks * kHdPageBlocks * 16u;
        }
        // The slot is unused by every picture under way (AtlasAllocator::kReuseDelay), so the page is written in place.
        std::uint8_t *const page = static_cast<std::uint8_t *>(m_hdPages[static_cast<std::size_t>(slot.page)].pixels);
        const auto spread = [](std::uint32_t v) {
            v = (v | v << 8u) & 0x00FF00FFu;
            v = (v | v << 4u) & 0x0F0F0F0Fu;
            v = (v | v << 2u) & 0x33333333u;
            return (v | v << 1u) & 0x55555555u;
        };
        for (int y = 0; y < h + 2; ++y)
            for (int x = 0; x < w + 2; ++x, blocks += 16)
                std::memcpy(page + 16u * (spread(static_cast<std::uint32_t>(slot.x - 1 + x)) << 1u | spread(static_cast<std::uint32_t>(slot.y - 1 + y))), blocks, 16u);
        m_hdSmall.emplace(key, slot);
        return true;
    }

    void forgetHdAhead(std::string_view name) override
    {
        std::lock_guard<std::recursive_mutex> lock(ps2xVitaGlMutex());
        const std::string key = textureKey(name);
        if (m_textures.find(key) == m_textures.end()) // else it goes with the texture
            dropHd(key);
    }
    HdState hdState(std::string_view name) const override
    {
        const std::string key = textureKey(name);
        if (const auto found = m_hd.find(key); found != m_hd.end())
            return found->second.memory->state.load(std::memory_order_acquire) == HdMemory::Written ? HdState::There : HdState::Coming;
        return m_hdSmall.count(key) != 0u ? HdState::There : HdState::None;
    }
    void setHdForScreen(bool on) override { m_hdForScreen = on; }
    HdUse hdUse() const override
    {
        return {static_cast<unsigned>(m_hd.size()), static_cast<unsigned>(m_hdPages.size()), m_hdEvictions, m_hdBytes};
    }

    void removeTexture(std::string_view name) override
    {
        std::lock_guard<std::recursive_mutex> lock(ps2xVitaGlMutex());
        removeTextureLocked(name);
    }

    bool uploadMesh(MeshId id, const MeshData &source, std::string &error) override
    {
        leaveMesh();
        if (!m_open)
        {
            error = "renderer is not open";
            return false;
        }
        if (source.vertices.empty())
        {
            error = "mesh has no vertices";
            return false;
        }

        std::vector<Submesh> submeshes = source.submeshes;
        if (submeshes.empty())
            submeshes.push_back({0u, static_cast<std::uint32_t>(source.indices.size()), 0u});

        std::lock_guard<std::recursive_mutex> lock(ps2xVitaGlMutex());
        removeMeshLocked(id);
        std::vector<DrawPart> parts;
        parts.reserve(submeshes.size());
        for (const Submesh &submesh : submeshes)
        {
            if (!source.materials.empty() && submesh.materialIndex >= source.materials.size())
            {
                error = "submesh material index is outside the material list";
                deleteParts(parts);
                return false;
            }
            std::vector<std::uint16_t> indices = triangleList(source, submesh, error);
            if (indices.empty())
            {
                if (!error.empty())
                {
                    deleteParts(parts);
                    return false;
                }
                continue;
            }

            DrawPart part;
            part.materialIndex = submesh.materialIndex;
            std::vector<std::uint16_t> compactIndices;
            const auto compactResult = detail::compactIndexedVertices(
                std::span<const Vertex>(source.vertices.data(), source.vertices.size()),
                std::span<const std::uint16_t>(indices.data(), indices.size()),
                part.sourceVertices,
                compactIndices);
            if (compactResult != detail::MeshCompactionResult::Success)
            {
                error = compactResult == detail::MeshCompactionResult::IndexOutOfRange
                            ? "submesh index is outside the source vertex list"
                            : "Vita backend currently supports at most 65,536 unique mesh vertices per submesh";
                deleteParts(parts);
                return false;
            }
            indices.swap(compactIndices);
            part.lighting = source.lighting && source.hasNormals;
            part.hasPrelight = source.hasPrelight;
            part.hasNormals = source.hasNormals;
            part.skinned = source.skinned;
            if (!source.materials.empty())
            {
                part.color = source.materials[submesh.materialIndex].color;
                part.textureName = source.materials[submesh.materialIndex].textureName;
                part.material = source.materials[submesh.materialIndex];
            }
            else
                part.material.color = part.color;
            if (part.skinned && meshFastRegenEnabled())
                detail::orderSkinnedVertices(part.sourceVertices, indices, part.skinLayout);
            part.solidVertices = std::all_of(part.sourceVertices.begin(), part.sourceVertices.end(), [](const Vertex &v) { return v.color[3] == 255u; });
            std::vector<GpuVertex> vertices(part.sourceVertices.size());
            for (std::size_t i = 0; i < part.sourceVertices.size(); ++i)
            {
                const Vertex &in = part.sourceVertices[i];
                GpuVertex &out = vertices[i];
                std::copy(in.position.begin(), in.position.end(), out.position);
                std::copy(in.texCoord.begin(), in.texCoord.end(), out.uv);
                std::copy(in.color.begin(), in.color.end(), out.color);
            }
            part.gpuVertices = vertices;
            if (part.skinned)
            {
                std::array<bool, 256> used{};
                for (const Vertex &in : part.sourceVertices)
                    for (std::size_t k = 0; k < in.weights.size(); ++k)
                        if (in.weights[k] > 0.0f)
                            used[in.bones[k]] = true;
                for (std::size_t b = 0; b < used.size(); ++b)
                    if (used[b])
                        part.usedBones.push_back(static_cast<std::uint8_t>(b));
            }

            if (m_gpuSkinEnabled && part.skinned)
            {
                std::vector<detail::GpuSkinBatch> batches;
                const auto batchResult = detail::buildGpuSkinBatches(
                    part.sourceVertices, indices, source.boneCount, 24u, batches);
                if (batchResult == detail::SkinBatchResult::Success)
                {
                    for (detail::GpuSkinBatch &batch : batches)
                    {
                        GpuSkinPart skinPart;
                        skinPart.paletteBones = std::move(batch.paletteBones);
                        std::vector<GpuSkinVertex> skinVertices(batch.vertices.size());
                        for (std::size_t i = 0; i < batch.vertices.size(); ++i)
                        {
                            const Vertex &in = batch.vertices[i];
                            GpuSkinVertex &out = skinVertices[i];
                            std::copy(in.position.begin(), in.position.end(), out.position);
                            std::copy(in.normal.begin(), in.normal.end(), out.normal);
                            std::copy(in.texCoord.begin(), in.texCoord.end(), out.uv);
                            std::copy(in.color.begin(), in.color.end(), out.color);
                            std::copy(in.bones.begin(), in.bones.end(), out.bones);
                            std::copy(in.weights.begin(), in.weights.end(), out.weights);
                        }
                        glGenBuffers(1, &skinPart.vertexBuffer);
                        glBindBuffer(GL_ARRAY_BUFFER, skinPart.vertexBuffer);
                        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizei>(skinVertices.size() * sizeof(GpuSkinVertex)),
                                     skinVertices.data(), GL_STATIC_DRAW);
                        glGenBuffers(1, &skinPart.indexBuffer);
                        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, skinPart.indexBuffer);
                        glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                                     static_cast<GLsizei>(batch.indices.size() * sizeof(std::uint16_t)),
                                     batch.indices.data(), GL_STATIC_DRAW);
                        skinPart.indexCount = static_cast<GLsizei>(batch.indices.size());
                        if (!skinPart.vertexBuffer || !skinPart.indexBuffer)
                        {
                            if (skinPart.vertexBuffer) glDeleteBuffers(1, &skinPart.vertexBuffer);
                            if (skinPart.indexBuffer) glDeleteBuffers(1, &skinPart.indexBuffer);
                            for (GpuSkinPart &made : part.gpuSkinParts)
                            {
                                if (made.vertexBuffer) glDeleteBuffers(1, &made.vertexBuffer);
                                if (made.indexBuffer) glDeleteBuffers(1, &made.indexBuffer);
                            }
                            part.gpuSkinParts.clear();
                            break;
                        }
                        part.gpuSkinParts.push_back(std::move(skinPart));
                    }
                }
            }

            glGenBuffers(1, &part.vertexBuffer);
            glBindBuffer(GL_ARRAY_BUFFER, part.vertexBuffer);
            glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizei>(vertices.size() * sizeof(GpuVertex)),
                         vertices.data(), GL_STATIC_DRAW);
            glGenBuffers(1, &part.indexBuffer);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, part.indexBuffer);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizei>(indices.size() * sizeof(std::uint16_t)),
                         indices.data(), GL_STATIC_DRAW);
            part.indexCount = static_cast<GLsizei>(indices.size());
            if (!part.skinned && part.sourceVertices.size() <= (meshMergeEnabled() ? meshMergeMaxVerts() : meshCopiesEnabled() ? kCopyMaxVerts : 0u))
                part.cpuIndices = indices;
            if (!part.vertexBuffer || !part.indexBuffer)
            {
                error = "vitaGL failed to allocate mesh buffers";
                for (GpuSkinPart &skinPart : part.gpuSkinParts)
                {
                    if (skinPart.vertexBuffer) glDeleteBuffers(1, &skinPart.vertexBuffer);
                    if (skinPart.indexBuffer) glDeleteBuffers(1, &skinPart.indexBuffer);
                }
                if (part.vertexBuffer)
                    glDeleteBuffers(1, &part.vertexBuffer);
                if (part.indexBuffer)
                    glDeleteBuffers(1, &part.indexBuffer);
                deleteParts(parts);
                return false;
            }
            parts.push_back(std::move(part));
        }

        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        if (parts.empty())
        {
            error = "mesh has no drawable triangles";
            return false;
        }
        m_meshes.emplace(id, std::move(parts));
        if (source.skinned && resourceDiagEnabled())
        {
            std::array<std::uint32_t, 5> influenceCounts{};
            std::uint32_t singleUnitWeight0 = 0;
            for (const Vertex &vertex : source.vertices)
            {
                std::uint32_t active = 0;
                for (std::size_t i = 0; i < vertex.weights.size(); ++i)
                {
                    const float weight = vertex.weights[i];
                    if (weight > 0.0f && std::isfinite(weight) && vertex.bones[i] < source.boneCount)
                        ++active;
                }
                if (active <= 4)
                    ++influenceCounts[active];

                bool unitSingle = vertex.weights[0] == 1.0f && vertex.bones[0] < source.boneCount;
                for (std::size_t i = 1; unitSingle && i < vertex.weights.size(); ++i)
                {
                    const float weight = vertex.weights[i];
                    if (weight > 0.0f && std::isfinite(weight) && vertex.bones[i] < source.boneCount)
                        unitSingle = false;
                }
                if (unitSingle)
                    ++singleUnitWeight0;
            }
            std::fprintf(stderr,
                         "[native-skin] mesh=%llu vertices=%u influences0=%u 1=%u 2=%u 3=%u 4=%u fast-w0-unit=%u\n",
                         static_cast<unsigned long long>(id), static_cast<unsigned>(source.vertices.size()),
                         influenceCounts[0], influenceCounts[1], influenceCounts[2], influenceCounts[3],
                         influenceCounts[4], singleUnitWeight0);
        }
        return true;
    }

    void removeMesh(MeshId id) override
    {
        std::lock_guard<std::recursive_mutex> lock(ps2xVitaGlMutex());
        removeMeshLocked(id);
    }

    void beginTextureTarget(std::string_view name, int width, int height) override
    {
        if (!m_open || width <= 0 || height <= 0)
            return;
        flushScreenBatch();
        if (m_target)
            endTextureTarget();
        // Held until endTextureTarget, like BeginDrawing/EndDrawing hold it for the display frame.
        ps2xVitaGlMutex().lock();
        const std::string key = textureKey(name);
        auto target = m_targets.find(key);
        if (target == m_targets.end() || target->second.width != width || target->second.height != height)
        {
            removeTextureLocked(name); // a placeholder upload or a target of another size
            Target created;
            created.width = width;
            created.height = height;
            GLuint texture = 0;
            bool kept = false;
            for (auto spare = m_spareTargets.begin(); spare != m_spareTargets.end(); ++spare)
                if (spare->target.width == width && spare->target.height == height)
                {
                    created = spare->target;
                    texture = spare->texture;
                    m_spareTargets.erase(spare);
                    kept = true;
                    break;
                }
            if (kept)
            {
                glBindFramebuffer(GL_FRAMEBUFFER, created.framebuffer);
                glDisable(GL_SCISSOR_TEST);
                glViewport(0, 0, width, height);
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
                glClear(GL_COLOR_BUFFER_BIT); // nothing of the last picture
            }
            else
            {
            glGenTextures(1, &texture);
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glGenFramebuffers(1, &created.framebuffer);
            glBindFramebuffer(GL_FRAMEBUFFER, created.framebuffer);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
            glBindTexture(GL_TEXTURE_2D, 0);
            }
            target = m_targets.emplace(key, created).first;
            m_textures[key] = texture;
            m_solidTextures.erase(texture);
            m_textureSizes[key] = {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)};
            std::fprintf(stderr, "[p3fes-native] render target %s %dx%d fbo=%u texture=%u%s, %u of them\n", key.c_str(), width, height,
                         created.framebuffer, texture, kept ? " (kept)" : "", static_cast<unsigned>(m_targets.size()));
        }
        m_target = &target->second;
        glBindFramebuffer(GL_FRAMEBUFFER, m_target->framebuffer);
        // The pass is rendered upside down (see setCamera), which mirrors the winding.
        glFrontFace(targetFlipEnabled() ? GL_CW : GL_CCW);
        glDisable(GL_SCISSOR_TEST);
        glViewport(0, 0, width, height);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_TRUE);
        glEnable(GL_BLEND);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ZERO);
        m_in3D = false;
    }

    bool copyShownPicture(std::string_view name) override
    {
        const int width = std::max(GetScreenWidth(), 1), height = std::max(GetScreenHeight(), 1);
        {
            std::lock_guard<std::recursive_mutex> lock(ps2xVitaGlMutex());
            glReadBuffer(GL_FRONT); // the screen's buffers can only be chosen while no other framebuffer is bound
        }
        beginTextureTarget(name, width, height);
        if (!m_target)
            return false;
        glBlitNamedFramebuffer(0, m_target->framebuffer, 0, height, width, 0, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST); // top row first
        // The screen's own alpha is what the last draws left there. (vitaGL's glClear does not look at the colour mask.)
        const auto corner = [](float x, float y) {
            ScreenVertex v{};
            v.x = x;
            v.y = y;
            v.color = {255, 255, 255, 255};
            return v;
        };
        ScreenDrawState opaque;
        opaque.blend = ScreenBlend::Opaque;
        opaque.alphaOnlyWrite = true;
        opaque.depthTest = opaque.depthWrite = false;
        const float w = static_cast<float>(width), h = static_cast<float>(height);
        drawScreenPrimitive({corner(0, 0), corner(w, 0), corner(0, h), corner(0, h), corner(w, 0), corner(w, h)}, w, h, {}, opaque, GL_TRIANGLES);
        endTextureTarget();
        return true;
    }

    void endTextureTarget() override
    {
        flushScreenBatch();
        if (!m_target)
            return;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glFrontFace(GL_CCW);
        m_target = nullptr;
        m_in3D = false;
        ps2xVitaGlMutex().unlock();
    }

    void setWidescreen(int mode) override
    {
        flushScreenBatch();
        m_widescreen = mode;
    }
    void setScreenPlacement(ScreenPlacement placement) override { m_screenPlacement = placement; }
    bool setWorldPlacement(WorldPlacement placement) override
    {
        const bool supported = m_widescreen == 2 && !m_target;
        flushScreenBatch();
        m_worldPlacement = supported ? placement : WorldPlacement::Full;
        if (m_in3D)
            apply3D();
        return supported;
    }

    void beginFrame(const Camera &camera, ClearColor clear) override
    {
        leaveMesh();
        const int glCache = g_ps2MeshGlCache.load(std::memory_order_relaxed);
        m_gl.on = (glCache < 0 ? meshGlCacheEnabled() : glCache != 0) || m_merge.enabled;
        ++m_instanceFrame;
        m_screenZLayers.clear();
        m_camera = camera;
        BeginDrawing(); // holds ps2xVitaGlMutex until EndDrawing
        ++m_frameNumber;
        tidyHd();
        if (!m_gone.empty())
            deleteGone(false);
        for (std::size_t i = 0; i < g_buffersGone.size();)
            if (--g_buffersGone[i].pictures != 0u)
                ++i;
            else
            {
                glDeleteBuffers(1, &g_buffersGone[i].buffer);
                g_buffersGone[i] = g_buffersGone.back();
                g_buffersGone.pop_back();
            }
        const int hostWidth = std::max(GetScreenWidth(), 1);
        const int hostHeight = std::max(GetScreenHeight(), 1);
        const FitViewport viewport = worldViewport();
        glDisable(GL_SCISSOR_TEST);
        glViewport(0, 0, hostWidth, hostHeight);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClearDepthf(1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_SCISSOR_TEST);
        glScissor(viewport.x, viewport.y, viewport.width, viewport.height);
        glClearColor(clear.r / 255.0f, clear.g / 255.0f, clear.b / 255.0f, clear.a / 255.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
        glViewport(viewport.x, viewport.y, viewport.width, viewport.height);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_TRUE);
        glDisable(GL_CULL_FACE); // RenderWare materials may be two-sided.
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

        apply3D();
    }

    void clear(ClearColor clear, bool colorBuffer, bool depthBuffer) override
    {
        if (!colorBuffer && !depthBuffer)
            return;
        flushScreenBatch();
        const FitViewport viewport = worldViewport();
        glEnable(GL_SCISSOR_TEST);
        glScissor(viewport.x, viewport.y, viewport.width, viewport.height);
        GLbitfield mask = 0u;
        if (colorBuffer)
        {
            glClearColor(clear.r / 255.0f, clear.g / 255.0f, clear.b / 255.0f, clear.a / 255.0f);
            mask |= GL_COLOR_BUFFER_BIT;
        }
        if (depthBuffer)
        {
            glDepthMask(GL_TRUE);
            glClearDepthf(1.0f);
            mask |= GL_DEPTH_BUFFER_BIT;
        }
        glClear(mask);
        glDisable(GL_SCISSOR_TEST);
        glViewport(viewport.x, viewport.y, viewport.width, viewport.height);
        applyWorldScissor();
    }

    void setCamera(const Camera &camera) override
    {
        leaveMesh(); // a pending merged batch is drawn with the old camera
        m_camera = camera;
        // A colour attachment stores its bottom row first, while the game samples its camera
        // textures like any other raster (v = 0 is the top row): render target passes upside down.
        if (m_target && targetFlipEnabled())
            for (const int element : {1, 5, 9, 13})
                m_camera.projection[element] = -m_camera.projection[element];
        // A camera transition invalidates the loaded world matrices, but has
        // no framebuffer effect. apply3D() reloads them on the next mesh.
        m_in3D = false;
    }

    void drawMesh(MeshId id, const Matrix4 &model, const MeshDrawState &state) override
    {
        if (!resourceDiagEnabled())
        {
            drawMeshImpl(id, model, state);
            return;
        }
        const std::uint64_t t0 = diagNowUs();
        drawMeshImpl(id, model, state);
        const std::uint64_t dt = diagNowUs() - t0;
        MeshTiming &t = m_target ? m_meshTimingTarget : m_meshTiming;
        t.us += dt;
        ++t.calls;
    }

    void beginCopies(MeshId id, std::size_t count) override
    {
        m_copies.active = false;
        const auto found = m_meshes.find(id);
        // one part, so that a copy is one draw and the order of the draws stays what it was
        if (!meshCopiesEnabled() || m_gl.on || count < 2u || found == m_meshes.end() || found->second.size() != 1u)
            return;
        DrawPart &part = found->second.front();
        if (part.cpuIndices.empty() || part.sourceVertices.size() > kCopyMaxVerts)
            return;
        flushScreenBatch();
        m_copies.active = true;
        m_copies.id = id;
        m_copies.expected = count;
    }
    void endCopies() override
    {
        if (!m_copies.active)
            return;
        flushCopies();
        m_copies.active = false;
    }

    // Nothing shows through: every vertex, the material and the texture have alpha 255, so blending over the picture gives
    // the part's own colour and the alpha test lets all through. Drawn without both, the picture is the same, but the GPU
    // sees that what is behind is hidden and shades each pixel once. The game asks for both on nearly everything.
    static bool solidPart(const DrawPart &part, const MeshDrawState &state, const MeshDrawState::BlendState *blend,
                          std::uint8_t materialAlpha, bool solidTexture)
    {
        if (!part.solidVertices || materialAlpha != 255u || !solidTexture || !g_ps2SolidParts.load(std::memory_order_relaxed))
            return false;
        if (state.blendEnabled && blend && blend->enabled &&
            (blend->subtract || rwBlendFactor(blend->src) != GL_SRC_ALPHA || rwBlendFactor(blend->dst) != GL_ONE_MINUS_SRC_ALPHA))
            return false;
        if (!state.alphaTest.enabled)
            return true;
        const unsigned reference = alphaTestFbOnly(state.alphaTest) && !part.skinned
            ? alphaTestScaledReference(state.alphaTest.reference) : state.alphaTest.reference;
        switch (state.alphaTest.function & 7u)
        {
        case 1u: case 5u: return true;                 // always, >=
        case 3u: case 4u: return reference == 255u;    // <=, ==
        case 6u: case 7u: return reference < 255u;     // >, !=
        default: return false;                         // never, <
        }
    }
    bool solidPart(const DrawPart &part, const MeshDrawState &state, const MeshDrawState::BlendState *blend,
                   std::uint8_t materialAlpha, GLuint texture) const
    {
        return solidPart(part, state, blend, materialAlpha, texture == 0u || m_solidTextures.count(texture) != 0u);
    }
    void markSolid(GLuint texture, const TextureData &source)
    {
        std::uint32_t all = 0xFFFFFFFFu;
        const std::uint8_t *p = source.rgba.data();
        for (std::size_t i = 0; i < source.rgba.size() && all >> 24u == 255u; i += 256u) // a portrait ends it in its first corner
            for (std::size_t k = i, end = std::min(i + 256u, source.rgba.size()); k + 4u <= end; k += 4u)
            {
                std::uint32_t texel;
                std::memcpy(&texel, p + k, 4u);
                all &= texel;
            }
        if (all >> 24u == 255u)
            m_solidTextures.insert(texture);
        else
            m_solidTextures.erase(texture);
    }
    const void *swizzled(const TextureData &source)
    {
        detail::swizzle32(reinterpret_cast<const std::uint32_t *>(source.rgba.data()), source.width, source.height, m_swizzled);
        return m_swizzled.data();
    }
    std::vector<std::uint32_t> m_swizzled;
    std::unordered_set<GLuint> m_swizzledTextures;
    std::unordered_set<GLuint> m_solidTextures;
    std::uint32_t m_solidParts = 0, m_otherParts = 0; // since the last report

    static GLuint compileOnce(GLuint &shader, bool &tried, GLenum type, const std::string &source)
    {
        if (!tried)
        {
            tried = true;
            shader = compileCg(type, source.c_str());
        }
        return shader;
    }
    // All shaders at the start of the game, for they take a tenth of a second each. A program is two of them, put together when needed.
    void compileGpuMeshes()
    {
        for (int kind = 0; kind < 5; ++kind)
            compileOnce(m_gpuMeshVertex[kind], m_gpuMeshVertexTried[kind], GL_CG_VERTEX_SHADER_EXT, gpuMeshVertexSource((kind & 1) != 0, (kind & 2) != 0, kind == 4));
        for (int kind = 0; kind < 10; ++kind)
            compileOnce(m_gpuMeshFragment[kind], m_gpuMeshFragmentTried[kind], GL_CG_FRAGMENT_SHADER_EXT, gpuMeshFragmentSource(kind / 2, (kind & 1) != 0));
        std::vector<std::uint8_t> white(8u * 8u * 4u, 255u);
        glGenTextures(1, &m_whiteTexture);
        glBindTexture(GL_TEXTURE_2D, m_whiteTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, white.data());
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    // `blending`: vitaGL patches a program again whenever it is used with another blending than before, so each has its own.
    const GpuMeshProgram *gpuMeshProgram(bool bent, bool reflection, int test, bool fog, bool blending, bool plain = false)
    {
        const int v = plain ? 4 : (bent ? 1 : 0) | (reflection ? 2 : 0), f = test * 2 + (fog ? 1 : 0);
        GpuMeshProgram &made = m_gpuMeshPrograms[(v * 10 + f) * 2 + (blending ? 1 : 0)];
        if (!made.tried)
        {
            made.tried = true;
            if (!m_gpuMeshVertex[v] || !m_gpuMeshFragment[f])
                return nullptr;
            const GLuint program = glCreateProgram();
            glAttachShader(program, m_gpuMeshVertex[v]);
            glAttachShader(program, m_gpuMeshFragment[f]);
            const char *const names[] = {"aPos", "aTex", "aColor", "aNormal", "aBones", "aWeights"};
            for (GLuint i = 0; i < (bent ? 6u : 4u); ++i)
                glBindAttribLocation(program, i, names[i]);
            glLinkProgram(program);
            GLint linked = 0;
            glGetProgramiv(program, GL_LINK_STATUS, &linked);
            const auto at = [program](const char *name) {
                const GLint location = glGetUniformLocation(program, (std::string(name) + "[0]").c_str());
                return location >= 0 ? location : glGetUniformLocation(program, name);
            };
            GpuMeshProgram ready{program, at("uDraw"), at("uFog"), at("uTest"), true};
            const GLint sampler = glGetUniformLocation(program, "uTexture");
            if (!linked || ready.draw < 0 || sampler < 0 || (fog && ready.fog < 0) || (test && ready.test < 0))
            {
                std::fprintf(stderr, "[native-gpu-mesh] program %d/%d cannot be used\n", v, f);
                glDeleteProgram(program);
                return nullptr;
            }
            made = ready;
            glUseProgram(program);
            glUniform1i(sampler, 0);
            m_gpuMeshUsed = program;
        }
        return made.program ? &made : nullptr;
    }
    void leaveGpuMesh()
    {
        if (m_gpuMeshUsed == 0u)
            return;
        glUseProgram(0);
        for (GLuint attribute = 0; attribute < 6u; ++attribute)
            glDisableVertexAttribArray(attribute);
        m_gpuMeshUsed = 0u;
    }
    static const void *gpuPlace(GLenum target) // of the buffer that is bound
    {
        const void *at = glMapBuffer(target, GL_WRITE_ONLY);
        glUnmapBuffer(target);
        return at;
    }
    // The vertices for recordRigid. False: something the shaders do not cover.
    static bool gpuVertices(DrawPart &part)
    {
        if (part.gpuTried)
            return part.gpuUsable;
        part.gpuTried = true;
        if (part.skinned)
        {
            if (part.gpuSkinParts.empty())
                return false;
            for (const Vertex &v : part.sourceVertices)
            {
                float sum = 0.0f;
                for (const float w : v.weights)
                {
                    if (!(w >= 0.0f && w < 1.0e6f))
                        return false;
                    sum += w;
                }
                if (!(sum > 1.0e-6f))
                    return false;
            }
            for (GpuSkinPart &skin : part.gpuSkinParts)
            {
                if (skin.paletteBones.size() > 24u)
                    return false;
                glBindBuffer(GL_ARRAY_BUFFER, skin.vertexBuffer);
                skin.vertexPlace = gpuPlace(GL_ARRAY_BUFFER);
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, skin.indexBuffer);
                skin.indexPlace = gpuPlace(GL_ELEMENT_ARRAY_BUFFER);
                if (!skin.vertexPlace || !skin.indexPlace)
                    return false;
            }
            return part.gpuUsable = true;
        }
        std::vector<GpuRigidVertex> vertices(part.sourceVertices.size());
        for (std::size_t i = 0; i < vertices.size(); ++i)
        {
            const Vertex &in = part.sourceVertices[i];
            GpuRigidVertex &out = vertices[i];
            std::copy(in.position.begin(), in.position.end(), out.position);
            std::copy(in.texCoord.begin(), in.texCoord.end(), out.uv);
            std::copy(in.color.begin(), in.color.end(), out.color);
            const float length = std::sqrt(in.normal[0] * in.normal[0] + in.normal[1] * in.normal[1] + in.normal[2] * in.normal[2]);
            for (int c = 0; c < 3; ++c)
                out.normal[c] = length > 1.0e-8f ? static_cast<std::int16_t>(std::lround(in.normal[c] / length * 32767.0f)) : 0;
            out.normal[3] = 0;
            const bool second = in.weights[2] == 1.0f; // see decodeNativeMesh
            part.gpuSecondUv = part.gpuSecondUv || second;
            out.uv1[0] = second ? in.weights[0] : in.texCoord[0];
            out.uv1[1] = second ? in.weights[1] : in.texCoord[1];
        }
        glGenBuffers(1, &part.gpuBuffer);
        glBindBuffer(GL_ARRAY_BUFFER, part.gpuBuffer);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizei>(vertices.size() * sizeof(GpuRigidVertex)), vertices.data(), GL_STATIC_DRAW);
        part.gpuPlace = gpuPlace(GL_ARRAY_BUFFER);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, part.indexBuffer);
        part.gpuIndexPlace = gpuPlace(GL_ELEMENT_ARRAY_BUFFER);
        return part.gpuUsable = part.gpuBuffer != 0u && part.gpuPlace && part.gpuIndexPlace;
    }
    // Parts in batches (called rigid, but those that bend are among them). A draw of its own costs 75 to 165 us on the Vita (state, texture, arrays, matrices), and a boss made
    // of plates has 150, a room 60 to 90. Here a draw is first only written down, with its numbers; when something else has to
    // be drawn all of them go out in the same order. Neighbours that need the same settings go out in one call that only
    // changes the numbers and the addresses (vglMultiDrawElementsUniform4fv).
    struct RigidKey
    {
        const GpuMeshProgram *program;
        GLuint texture;
        ResolvedSampler sampler;
        MeshDrawState::CullMode cull;
        bool depthTest, depthWrite, blend, subtract, fog, bias, secondUv, bent;
        GLenum source, destination;
        std::uint8_t reference;
        std::int8_t rows;
        std::array<float, 8> fogRows;
        bool operator==(const RigidKey &) const = default;
    };
    struct RigidDraw
    {
        std::uint32_t numbers; // where they are in the list
        GLsizei count;
        GLuint vertices, indices;
        const std::uint8_t *vertexPlace, *indexPlace;
        std::uint32_t next; // of its run
    };
    struct RigidRun
    {
        RigidKey key;
        std::uint32_t first, last, count;
        bool free;
    };
    struct RigidList
    {
        std::vector<RigidDraw> draws;
        std::vector<RigidRun> runs;
        std::vector<float> numbers;
        // free: the order among such draws does not matter (solid ones, for the depths decide; added light), so one can
        // join an earlier run of its kind as long as only free ones lie between.
        void add(const RigidKey &key, const RigidDraw &draw, bool free)
        {
            const std::uint32_t at = static_cast<std::uint32_t>(draws.size());
            draws.push_back(draw);
            for (std::size_t i = runs.size(), end = i > 96u ? i - 96u : 0u; i > end; --i)
            {
                RigidRun &run = runs[i - 1u];
                if (run.free == free && run.key == key)
                {
                    draws[run.last].next = at;
                    run.last = at;
                    ++run.count;
                    return;
                }
                if (!free || !run.free)
                    break;
            }
            if (!runs.empty())
                ++breaks[free ? 0 : runs.back().free ? 1 : runs.back().key.texture != key.texture ? 2 : runs.back().key.program != key.program ? 3 :
                         runs.back().key.depthWrite != key.depthWrite || runs.back().key.blend != key.blend || runs.back().key.source != key.source ||
                         runs.back().key.destination != key.destination || runs.back().key.subtract != key.subtract ? 4 : 5];
            if (free && resourceDiagEnabled()) // the same settings behind something in between, the same picture with other settings, a new picture
            {
                int why = 2;
                for (const RigidRun &run : runs)
                    if (run.key == key)
                        why = 0;
                    else if (run.key.texture == key.texture && why == 2)
                        why = 1;
                ++solids[why];
            }
            runs.push_back({key, at, at, 1u, free});
        }
        std::uint32_t solids[3]{}, breaks[6]{}; // why a run began, since the last report
        void clear()
        {
            draws.clear();
            runs.clear();
            numbers.clear();
        }
    };
    struct RigidStep // of one mesh, until it is sure that all of its parts can go this way
    {
        RigidKey key;
        RigidDraw draw;
        std::array<float, 64> numbers;
        const DrawPart *part;
        bool layer, solid;
    };
    RigidList m_rigid, m_rigidLayers; // the layers come after all the parts, see recordRigid
    std::vector<RigidStep> m_rigidSteps;
    std::vector<vglMultiDrawCmd> m_rigidCommands;
    std::uint32_t m_rigidRuns = 0, m_rigidDraws = 0, m_rigidFlushes = 0; // since the last report
    std::uint64_t m_rigidUs = 0;

    // The square of a normal's length after the model has turned it, as nine numbers the shader puts together: see gpuMeshVertexSource
    static void stretch(const float *m, float turn, float *numbers)
    {
        const auto both = [&](int a, int b) { return turn * turn * (m[a] * m[b] + m[a + 1] * m[b + 1] + m[a + 2] * m[b + 2]); };
        numbers[35] = both(0, 0);
        numbers[39] = both(4, 4);
        numbers[43] = both(8, 8);
        numbers[51] = 2.0f * both(0, 4);
        numbers[55] = 2.0f * both(0, 8);
        numbers[59] = 2.0f * both(4, 8);
    }
    static int gpuTest(const AlphaTestState &test) // -1: no shader for it
    {
        if (!test.enabled)
            return 0;
        switch (test.function & 7u)
        {
        case 1u: return 0;
        case 2u: return 3;
        case 3u: return 4;
        case 5u: return test.reference == 0u ? 0 : 1;
        case 6u: return 2;
        case 7u: return test.reference == 0u ? 2 : -1;
        default: return -1;
        }
    }
    bool recordRigid(MeshId id, const Matrix4 &model, const MeshDrawState &state)
    {
        if (m_gl.on || m_whiteTexture == 0u || !g_ps2GpuMeshes.load(std::memory_order_relaxed))
            return false;
        const auto found = m_meshes.find(id);
        if (found == m_meshes.end())
            return false;
        const auto no = [&](int why) {
            ++m_gpuMeshNot[why];
            return false;
        };
        for (DrawPart &part : found->second)
        {
            for (const GpuSkinPart &skin : part.gpuSkinParts)
                for (const std::uint8_t bone : skin.paletteBones)
                    if (part.skinned && bone >= state.skinPalette.size())
                        return no(5);
            if (!part.skinned && part.draws < 2u) // things that are made anew for each picture are not worth a buffer
                return ++part.draws, no(0);
        }
        if (!state.gouraudShading)
            return no(1);
        const float *m = model.data();
        const float size = m[0] * m[0] + m[1] * m[1] + m[2] * m[2];
        const bool sized = size > 1.0e-12f && size < 1.0e12f;
        const float turn = sized ? 1.0f / std::sqrt(size) : 1.0f;
        const auto intoPart = [&](const std::array<float, 3> &d, float sign, float *out) {
            for (int c = 0; c < 3; ++c)
                out[c] = sign * turn * (m[c * 4] * d[0] + m[c * 4 + 1] * d[1] + m[c * 4 + 2] * d[2]);
        };
        const auto find = [&](const std::string &name) {
            const auto texture = name.empty() ? m_textures.end() : m_textures.find(textureKey(name));
            return texture == m_textures.end() ? GLuint{0} : texture->second;
        };
        RigidKey base{};
        base.cull = state.cullMode;
        base.depthTest = state.depthTest;
        base.depthWrite = state.depthWrite;
        base.fog = state.fog.enabled;
        if (base.fog)
        {
            const float range = state.fog.end - state.fog.start;
            const bool some = std::fabs(range) > 1.0e-8f;
            base.fogRows = {state.fog.color[0] / 255.0f, state.fog.color[1] / 255.0f, state.fog.color[2] / 255.0f, 1.0f,
                            some ? state.fog.end : 0.0f, some ? 1.0f / range : 0.0f, 0.0f, 0.0f};
        }
        alignas(16) float place[16];
        matrixRows(multiplyMatrix(currentProjection(), multiplyMatrix(currentView(), model)), place);
        m_rigidSteps.clear();
        for (DrawPart &part : found->second)
        {
            const auto &color = part.materialIndex < state.materialColors.size() ? state.materialColors[part.materialIndex] : part.color;
            const MeshDrawState::BlendState *blend = part.materialIndex < state.materialBlends.size() ? &state.materialBlends[part.materialIndex] : nullptr;
            const GLuint texture = find(part.materialIndex < state.materialTextures.size() ? state.materialTextures[part.materialIndex] : part.textureName);
            const MeshDrawState::DualPass *dual = part.materialIndex < state.materialDualPasses.size() && state.materialDualPasses[part.materialIndex].enabled
                ? &state.materialDualPasses[part.materialIndex] : nullptr;
            const MeshDrawState::EnvPass *env = part.materialIndex < state.materialEnvPasses.size() && state.materialEnvPasses[part.materialIndex].enabled && part.hasNormals
                ? &state.materialEnvPasses[part.materialIndex] : nullptr;
            const GLuint dualTexture = dual ? find(dual->textureName) : 0u, envTexture = env ? find(env->textureName) : 0u;
            const bool lit = part.lighting && state.lightingEnabled;
            if (lit && (!state.localLights.empty() || state.directionalLights.size() > 4u))
                return no(1);
            if ((lit || envTexture) && !sized)
                return no(4);
            const bool solid = solidPart(part, state, blend, color[3], texture);
            // one that bends uses the register's own test, in one go
            const bool halves = alphaTestFbOnly(state.alphaTest) && !part.skinned, twice = !solid && halves;
            const AlphaTestState tested = halves ? alphaTestPassOne(state.alphaTest) : state.alphaTest;
            const int test = solid ? 0 : gpuTest(tested), layerTest = dualTexture || envTexture ? gpuTest(tested) : 0;
            const AlphaTestState rest = alphaTestFailPass(state.alphaTest);
            const bool restDrawn = twice && (rest.function & 7u) != 0u && test != 0;
            const int restTest = restDrawn ? gpuTest(rest) : 0;
            if (test < 0 || layerTest < 0 || restTest < 0)
                return no(3);
            if (!gpuVertices(part))
                return no(6);

            RigidStep step;
            step.layer = false;
            step.solid = solid && base.depthTest && base.depthWrite;
            step.part = &part;
            step.draw = {0u, part.indexCount, part.gpuBuffer, part.indexBuffer, static_cast<const std::uint8_t *>(part.gpuPlace), static_cast<const std::uint8_t *>(part.gpuIndexPlace), 0u};
            auto &numbers = step.numbers;
            const auto row = [&](int i) { return numbers.data() + i * 4; };
            const auto uvRows = [&](const MeshDrawState::UvTransform &uv) {
                const float rows[8]{uv.enabled ? uv.rightX : 1.0f, uv.enabled ? uv.upX : 0.0f, uv.enabled ? uv.posX : 0.0f, 0.0f,
                                    uv.enabled ? uv.rightY : 0.0f, uv.enabled ? uv.upY : 1.0f, uv.enabled ? uv.posY : 0.0f, 0.0f};
                std::memcpy(row(5), rows, sizeof(rows));
            };
            std::memcpy(numbers.data(), place, sizeof(place));
            for (int c = 0; c < 4; ++c)
                row(4)[c] = static_cast<float>(color[c]) / 255.0f;
            static const MeshDrawState::UvTransform defaultUv{};
            uvRows(part.materialIndex < state.materialUvTransforms.size() ? state.materialUvTransforms[part.materialIndex] : defaultUv);
            std::memset(row(7), 0, 9u * 4u * sizeof(float));
            stretch(m, turn, numbers.data());
            if (lit)
            {
                for (int c = 0; c < 3; ++c)
                    row(7)[c] = state.ambientLight[c] * part.material.ambient;
                row(7)[3] = part.hasPrelight ? 1.0f : 0.0f;
                for (std::size_t i = 0; i < state.directionalLights.size(); ++i)
                {
                    intoPart(state.directionalLights[i].direction, -1.0f, row(8 + static_cast<int>(i)));
                    for (int c = 0; c < 3; ++c)
                        row(12 + static_cast<int>(i))[c] = state.directionalLights[i].color[c] * part.material.diffuse;
                }
            }
            if (part.skinned && !lit)
                row(7)[3] = 1.0f; // there is no shader of its own for the colours alone
            step.key = base;
            RigidKey &key = step.key;
            key.bent = part.skinned;
            const bool plain = !lit && !part.skinned;
            key.rows = plain ? 8 : part.skinned ? 88 : 16;
            key.texture = texture ? texture : m_whiteTexture;
            key.sampler = resolveMeshSampler(state, part.materialIndex < state.materialSamplers.size() ? &state.materialSamplers[part.materialIndex] : nullptr);
            key.blend = state.blendEnabled && !solid;
            key.source = GL_SRC_ALPHA;
            key.destination = GL_ONE_MINUS_SRC_ALPHA;
            if (key.blend && blend && blend->enabled)
            {
                key.subtract = blend->subtract;
                key.source = rwBlendFactor(blend->src);
                key.destination = rwBlendFactor(blend->dst);
            }
            key.reference = test ? tested.reference : 0u;
            if (!(key.program = gpuMeshProgram(part.skinned, false, test, base.fog, key.blend, plain)))
                return leaveGpuMesh(), no(7);
            m_rigidSteps.push_back(step);
            if (restDrawn) // the pixels that failed the test: drawn all the same, but they do not hide anything
            {
                RigidStep second = step;
                second.key.depthWrite = false;
                second.key.reference = restTest ? rest.reference : 0u;
                if (!(second.key.program = gpuMeshProgram(part.skinned, false, restTest, base.fog, key.blend, plain)))
                    return leaveGpuMesh(), no(7);
                m_rigidSteps.push_back(second);
            }
            step.layer = true;
            key.blend = true;
            key.subtract = false;
            key.reference = layerTest ? tested.reference : 0u;
            if (dualTexture)
            {
                RigidStep second = step;
                second.key.texture = dualTexture;
                second.key.sampler = resolveMeshSampler(state, &dual->sampler);
                second.key.source = rwBlendFactor(dual->srcBlend);
                second.key.destination = rwBlendFactor(dual->dstBlend);
                second.key.secondUv = part.gpuSecondUv;
                const MeshDrawState::UvTransform &uv = dual->uvTransform;
                const float rows[8]{uv.enabled ? uv.rightX : 1.0f, uv.enabled ? uv.upX : 0.0f, uv.enabled ? uv.posX : 0.0f, 0.0f,
                                    uv.enabled ? uv.rightY : 0.0f, uv.enabled ? uv.upY : 1.0f, uv.enabled ? uv.posY : 0.0f, 0.0f};
                std::memcpy(second.numbers.data() + 20, rows, sizeof(rows));
                if (!(second.key.program = gpuMeshProgram(part.skinned, false, layerTest, base.fog, true, plain)))
                    return leaveGpuMesh(), no(7);
                m_rigidSteps.push_back(second);
            }
            if (envTexture)
            {
                RigidStep shine = step;
                shine.key.rows = part.skinned ? 88 : 16;
                shine.key.bias = true;
                shine.key.texture = envTexture;
                shine.key.sampler = resolveMeshSampler(state, &env->sampler);
                shine.key.source = shine.key.destination = GL_ONE;
                float *const n = shine.numbers.data();
                std::memset(n + 20, 0, 12u * sizeof(float));
                intoPart(env->frameRight, 1.0f, n + 20);
                n[23] = std::clamp(env->coefficient, 0.0f, 1.0f);
                intoPart(env->frameUp, 1.0f, n + 24);
                n[27] = env->frameBufferAlpha ? 1.0f : 0.0f;
                if (!(shine.key.program = gpuMeshProgram(part.skinned, true, layerTest, base.fog, true)))
                    return leaveGpuMesh(), no(7);
                m_rigidSteps.push_back(shine);
            }
        }
        leaveGpuMesh(); // a program was made
        if (m_rigid.draws.empty())
        {
            flushScreenBatch(); // what was drawn before
            if (!m_in3D)
                apply3D();
        }
        // A layer lies on its part and hides nothing, so behind solid parts all layers can wait until the last of them is drawn:
        // where another part came in front the depth test leaves it out. Behind anything else they come at once.
        for (const RigidStep &step : m_rigidSteps)
        {
            if (step.layer)
            {
                putRigid(m_rigidLayers, step, state, step.solid && step.key.bias);
                if (!step.solid)
                    flushRigid();
                continue;
            }
            ++(step.solid ? m_solidParts : m_otherParts);
            if (!step.solid && !m_rigidLayers.draws.empty())
                flushRigid();
            putRigid(m_rigid, step, state, step.solid);
        }
        return true;
    }
    // One draw with its numbers. A part that bends is one or more, each with the bones it needs.
    void putRigid(RigidList &list, const RigidStep &step, const MeshDrawState &state, bool free)
    {
        const auto numbers = [&](RigidDraw &draw, std::size_t rows) {
            draw.numbers = static_cast<std::uint32_t>(list.numbers.size());
            list.numbers.resize(draw.numbers + rows * 4u);
            float *const out = list.numbers.data() + draw.numbers;
            std::memcpy(out, step.numbers.data(), std::min<std::size_t>(rows, 16u) * 16u);
            return out;
        };
        RigidDraw draw = step.draw;
        if (!step.key.bent)
        {
            numbers(draw, step.key.rows);
            list.add(step.key, draw, free);
            return;
        }
        for (const GpuSkinPart &skin : step.part->gpuSkinParts)
        {
            float *out = numbers(draw, 88u) + 64;
            for (const std::uint8_t bone : skin.paletteBones)
            {
                matrixRows(state.skinPalette[bone], out, 3);
                out += 12;
            }
            draw.count = skin.indexCount;
            draw.vertices = skin.vertexBuffer;
            draw.indices = skin.indexBuffer;
            draw.vertexPlace = static_cast<const std::uint8_t *>(skin.vertexPlace);
            draw.indexPlace = static_cast<const std::uint8_t *>(skin.indexPlace);
            list.add(step.key, draw, free);
        }
    }
    void flushRigid()
    {
        if (m_rigid.draws.empty() && m_rigidLayers.draws.empty())
            return;
        const std::uint64_t start = resourceDiagEnabled() ? diagNowUs() : 0u;
        ++m_rigidFlushes;
        if (!m_in3D)
            apply3D();
        for (GLuint attribute = 0; attribute < 4u; ++attribute)
            glEnableVertexAttribArray(attribute);
        const RigidKey *last = nullptr;
        for (RigidList *list : {&m_rigid, &m_rigidLayers})
            for (const RigidRun &run : list->runs)
            {
                const RigidKey &key = run.key;
                const auto changed = [&](auto RigidKey::*field) { return !last || !(last->*field == key.*field); };
                if (changed(&RigidKey::program))
                    glUseProgram(key.program->program);
                if (key.fog && (changed(&RigidKey::program) || changed(&RigidKey::fogRows)))
                    glUniform4fv(key.program->fog, 2, key.fogRows.data());
                if (key.program->test >= 0 && (changed(&RigidKey::program) || changed(&RigidKey::reference)))
                    glUniform1f(key.program->test, key.reference / 255.0f);
                if (changed(&RigidKey::depthTest))
                    glsCap(m_gl.depthTest, GL_DEPTH_TEST, key.depthTest);
                if (changed(&RigidKey::depthWrite))
                    glsDepthMask(key.depthWrite);
                if (changed(&RigidKey::cull))
                    glsCull(key.cull);
                if (changed(&RigidKey::blend) || changed(&RigidKey::subtract) || changed(&RigidKey::source) || changed(&RigidKey::destination))
                    glsBlend(key.blend, key.blend && key.subtract, key.source, key.destination);
                if (changed(&RigidKey::bias))
                {
                    if (key.bias)
                    {
                        glEnable(GL_POLYGON_OFFSET_FILL);
                        glPolygonOffset(0.0f, -2.0f);
                    }
                    else
                        glDisable(GL_POLYGON_OFFSET_FILL);
                }
                if (changed(&RigidKey::texture) || changed(&RigidKey::sampler))
                {
                    glBindTexture(GL_TEXTURE_2D, key.texture);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, key.sampler.wrapS);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, key.sampler.wrapT);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, key.sampler.linear ? GL_LINEAR : GL_NEAREST);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, key.sampler.linear ? GL_LINEAR : GL_NEAREST);
                }
                const RigidDraw *const draws = list->draws.data() + run.first;
                const auto at = [](std::size_t offset) { return reinterpret_cast<const void *>(offset); };
                glBindBuffer(GL_ARRAY_BUFFER, draws->vertices);
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, draws->indices);
                if (changed(&RigidKey::bent))
                    for (GLuint attribute = 4u; attribute < 6u; ++attribute)
                        if (key.bent)
                            glEnableVertexAttribArray(attribute);
                        else
                            glDisableVertexAttribArray(attribute);
                if (key.bent)
                {
                    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GpuSkinVertex), at(offsetof(GpuSkinVertex, position)));
                    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(GpuSkinVertex), at(offsetof(GpuSkinVertex, uv)));
                    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(GpuSkinVertex), at(offsetof(GpuSkinVertex, color)));
                    glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, sizeof(GpuSkinVertex), at(offsetof(GpuSkinVertex, normal)));
                    glVertexAttribPointer(4, 4, GL_UNSIGNED_BYTE, GL_FALSE, sizeof(GpuSkinVertex), at(offsetof(GpuSkinVertex, bones)));
                    glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, sizeof(GpuSkinVertex), at(offsetof(GpuSkinVertex, weights)));
                }
                else
                {
                    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GpuRigidVertex), at(offsetof(GpuRigidVertex, position)));
                    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(GpuRigidVertex), at(key.secondUv ? offsetof(GpuRigidVertex, uv1) : offsetof(GpuRigidVertex, uv)));
                    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(GpuRigidVertex), at(offsetof(GpuRigidVertex, color)));
                    glVertexAttribPointer(3, 4, GL_SHORT, GL_TRUE, sizeof(GpuRigidVertex), at(offsetof(GpuRigidVertex, normal)));
                }
                last = &key;
                m_rigidCommands.resize(run.count);
                const RigidDraw *draw = draws;
                for (std::uint32_t i = 0; i < run.count; ++i, draw = list->draws.data() + draw->next)
                {
                    vglMultiDrawCmd &command = m_rigidCommands[i];
                    command = {};
                    command.count = draw->count;
                    // from the start of the bound index buffer, which is the first one's
                    command.indices = reinterpret_cast<const void *>(reinterpret_cast<std::uintptr_t>(draw->indexPlace) - reinterpret_cast<std::uintptr_t>(draws[0].indexPlace));
                    command.uniform_data = list->numbers.data() + draw->numbers;
                    command.vertex_base = i == 0u ? nullptr : draw->vertexPlace;
                }
                vglMultiDrawElementsUniform4fv(GL_TRIANGLES, key.program->draw, key.rows, m_rigidCommands.data(), static_cast<GLsizei>(run.count), 65534u);
                m_gpuMeshDraws += run.count;
                m_rigidDraws += run.count;
                ++m_rigidRuns;
            }
        m_rigid.clear();
        m_rigidLayers.clear();
        glDisable(GL_POLYGON_OFFSET_FILL);
        glBlendEquation(GL_FUNC_ADD);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        meshEpilogue();
        m_gpuMeshUsed = 0u;
        if (start)
            m_rigidUs += diagNowUs() - start;
    }

    GLuint m_gpuMeshVertex[5]{}, m_gpuMeshFragment[10]{}, m_whiteTexture = 0, m_gpuMeshUsed = 0;
    bool m_gpuMeshVertexTried[5]{}, m_gpuMeshFragmentTried[10]{};
    GpuMeshProgram m_gpuMeshPrograms[100]{};
    std::uint32_t m_gpuMeshDraws = 0, m_gpuMeshNot[8]{}; // since the last report

    // The buffer with the colours of this draw, 0: the part takes the usual way (all of it in vertexBuffer).
    GLuint drawColors(DrawPart &part, const Matrix4 &model, const MeshDrawState &state, const std::array<std::uint8_t, 4> &color,
                      const MeshDrawState::UvTransform &uvTransform)
    {
        static const bool on = [] { const char *v = std::getenv("P3FES_COLOR_STREAMS"); return !v || *v != '0'; }();
        if (!on || m_gl.on || part.skinned || !part.lighting || !state.lightingEnabled || uvTransform.enabled ||
            !part.staticVertexCache.valid || part.staticVertexCache.uvTransform.enabled ||
            part.gpuVertices.size() != part.sourceVertices.size() ||
            (part.materialIndex < state.materialDualPasses.size() && state.materialDualPasses[part.materialIndex].enabled) ||
            (part.materialIndex < state.materialEnvPasses.size() && state.materialEnvPasses[part.materialIndex].enabled))
            return 0u;
        const auto fits = [&](const detail::StaticVertexCacheKey &key) {
            return key.materialColor == color && detail::StaticVertexCacheKey::sameDirections(key.model, model) &&
                   key.mismatch(model, part.material, color, part.lighting, part.hasPrelight, state, uvTransform) == 0u;
        };
        if (part.colors.empty() && fits(part.staticVertexCache))
            return 0u; // it has not moved yet
        constexpr std::size_t kMost = 24u;
        DrawPart::Colors *oldest = nullptr;
        for (DrawPart::Colors &colors : part.colors)
        {
            if (fits(colors.key))
            {
                colors.usedFrame = m_instanceFrame;
                ++m_colorsKept;
                return colors.buffer;
            }
            if (colors.usedFrame != m_instanceFrame && (!oldest || colors.usedFrame < oldest->usedFrame))
                oldest = &colors;
        }
        const std::uint64_t start = resourceDiagEnabled() ? diagNowUs() : 0u;
        detail::RegenContext context;
        if (!meshFastRegenEnabled() || !detail::prepareRegenContext(context, model, state.skinPalette, part.material, color, part.lighting,
                                                                    part.hasPrelight, state, uvTransform))
            return 0u;
        if (part.lit.empty())
            detail::litVertices(part.sourceVertices.data(), part.sourceVertices.size(), part.lit);
        detail::litColors(context, part.lit, m_colors);
        const std::uint64_t made = start ? diagNowUs() : 0u;
        const GLsizei bytes = static_cast<GLsizei>(part.lit.size() * 4u);
        if (!oldest && part.colors.size() >= kMost)
            oldest = &part.colors.front(); // vitaGL gives the draw under way its own copy
        if (!oldest)
        {
            oldest = &part.colors.emplace_back();
            glGenBuffers(1, &oldest->buffer);
            glBindBuffer(GL_ARRAY_BUFFER, oldest->buffer);
            glBufferData(GL_ARRAY_BUFFER, bytes, m_colors.data(), GL_STATIC_DRAW);
        }
        else
        {
            glBindBuffer(GL_ARRAY_BUFFER, oldest->buffer);
            glBufferSubData(GL_ARRAY_BUFFER, 0, bytes, m_colors.data());
        }
        oldest->usedFrame = m_instanceFrame;
        oldest->key.capture(model, part.material, color, part.lighting, part.hasPrelight, state, uvTransform);
        ++m_colorsMade;
        if (start)
        {
            MeshTiming &t = m_target ? m_meshTimingTarget : m_meshTiming;
            const std::uint64_t now = diagNowUs();
            t.regenUs += now - start;
            t.computeUs += made - start;
            t.regenVerts += static_cast<std::uint32_t>(part.lit.size());
            ++t.regenStaticParts;
            t.regenStaticVerts += static_cast<std::uint32_t>(part.lit.size());
        }
        return oldest->buffer;
    }
    std::vector<std::uint32_t> m_colors;
    std::uint32_t m_colorsMade = 0, m_colorsKept = 0; // since the last report

    void drawMeshImpl(MeshId id, const Matrix4 &model, const MeshDrawState &state)
    {
        if (m_copies.active)
        {
            if (id == m_copies.id && addCopy(model, state))
                return;
            flushCopies();
        }
        if (recordRigid(id, model, state))
            return;
        PhaseClock phase;
        if (meshPhasesEnabled() && resourceDiagEnabled())
        {
            phase.timing = m_target ? &m_meshTimingTarget : &m_meshTiming;
            phase.last = diagNowUs();
        }
        if (!m_gl.inRun)
            flushScreenBatch();
        if (!m_in3D)
            apply3D();
        auto found = m_meshes.find(id);
        if (found == m_meshes.end())
            return;
        if (m_gl.on && !m_gl.inRun)
        {
            m_gl.baseline();
            m_gl.inRun = true;
        }

        // State shared by all parts of the mesh. With the GL cache it is applied right before each part that is drawn
        // directly (a pending merged batch sets its own, and the shadow keeps the calls that change nothing away).
        const auto meshState = [&] {
            // an FB_ONLY test is set per part with its own reference below
            if (!(m_gl.on && alphaTestFbOnly(state.alphaTest)))
                glsAlpha(state.alphaTest);
            glsFog(state.fog);
            glsShade(state.gouraudShading);
            glsCap(m_gl.depthTest, GL_DEPTH_TEST, state.depthTest);
            glsDepthMask(state.depthWrite);
            glsCull(state.cullMode);
        };
        if (!m_gl.on)
            meshState();

        glMatrixMode(GL_MODELVIEW);
        glPushMatrix();
        glMultMatrixf(model.data());
        glsClient(m_gl.vtxArr, GL_VERTEX_ARRAY, true);
        phase.lap(0);
        bool alphaOff = false;
        for (DrawPart &part : found->second)
        {
            if (m_gl.on)
            {
                if (m_merge.enabled)
                {
                    if (tryMergePart(part, model, state))
                    {
                        phase.lap(5);
                        continue;
                    }
                    flushMerge(&model); // the pending batch comes before this part
                }
                meshState();
            }
            const auto &color = part.materialIndex < state.materialColors.size()
                ? state.materialColors[part.materialIndex]
                : part.color;
            static const MeshDrawState::UvTransform defaultUvTransform{};
            const MeshDrawState::UvTransform &currentUvTransform = part.materialIndex < state.materialUvTransforms.size()
                ? state.materialUvTransforms[part.materialIndex]
                : defaultUvTransform;
            const MeshDrawState::BlendState *blend = part.materialIndex < state.materialBlends.size()
                ? &state.materialBlends[part.materialIndex]
                : nullptr;
            // subtract: Cd - Cs * As; alpha keeps As. The equation is put back to ADD by the next part / pass.
            const auto &partTextureName = part.materialIndex < state.materialTextures.size()
                ? state.materialTextures[part.materialIndex] : part.textureName;
            const auto partTexture = partTextureName.empty() ? m_textures.end() : m_textures.find(textureKey(partTextureName));
            const bool solid = solidPart(part, state, blend, color[3], partTexture == m_textures.end() ? 0u : partTexture->second);
            ++(solid ? m_solidParts : m_otherParts);
            leaveGpuMesh();
            const GLuint colorBuffer = drawColors(part, model, state, color, currentUvTransform);
            // Copies of a part share the vertices as long as they come out the same (an environment layer never does).
            if (colorBuffer == 0u && meshInstancesEnabled() && !part.skinned && part.staticVertexCache.valid &&
                part.staticVertexCache.model != model &&
                part.gpuVertices.size() == part.sourceVertices.size() &&
                (!state.materialEnvPasses.empty() ||
                 part.staticVertexCache.mismatch(model, part.material, color, part.lighting, part.hasPrelight, state,
                                                 currentUvTransform) != 0u))
            {
                constexpr std::size_t kMaxInstances = 24u;
                DrawPart::Instance *hit = nullptr, *oldest = nullptr;
                for (DrawPart::Instance &instance : part.instances)
                {
                    if (instance.key.valid && instance.key.model == model)
                    {
                        hit = &instance;
                        break;
                    }
                    if (instance.usedFrame != m_instanceFrame && (!oldest || instance.usedFrame < oldest->usedFrame))
                        oldest = &instance;
                }
                if (!hit && part.slotUsedFrame == m_instanceFrame)
                {
                    // The slot in use was baked for another copy drawn this frame: park it.
                    if (part.instances.size() < kMaxInstances)
                    {
                        DrawPart::Instance fresh;
                        glGenBuffers(1, &fresh.vertexBuffer);
                        glBindBuffer(GL_ARRAY_BUFFER, fresh.vertexBuffer);
                        m_gl.arrayBuf = fresh.vertexBuffer;
                        glBufferData(GL_ARRAY_BUFFER,
                                     static_cast<GLsizei>(part.gpuVertices.size() * sizeof(GpuVertex)),
                                     part.gpuVertices.data(), GL_STATIC_DRAW);
                        part.instances.push_back(std::move(fresh));
                        hit = &part.instances.back();
                    }
                    else
                        hit = oldest; // may be null: every slot was used this frame, re-bake in place
                }
                if (hit)
                {
                    std::swap(part.vertexBuffer, hit->vertexBuffer);
                    std::swap(part.staticVertexCache, hit->key);
                    std::swap(part.slotUsedFrame, hit->usedFrame);
                    std::swap(part.layers, hit->layers);
                }
            }
            if (colorBuffer == 0u)
                part.slotUsedFrame = m_instanceFrame;
            glsBindArray(part.vertexBuffer);
            glsBindElements(part.indexBuffer);
            if (solid)
                glsAlpha({});
            else if (alphaOff && !m_gl.on && !alphaTestFbOnly(state.alphaTest))
                glsAlpha(state.alphaTest);
            alphaOff = solid;
            if (!state.blendEnabled || solid)
                glsBlend(false, false, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            else if (blend && blend->enabled)
                glsBlend(true, blend->subtract, rwBlendFactor(blend->src), rwBlendFactor(blend->dst));
            else
                glsBlend(true, false, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            phase.lap(1);

            if (m_gpuSkinEnabled && part.skinned)
            {
                const auto gpuTexture = partTexture;
                const MeshDrawState::DualPass *gpuDual = part.materialIndex < state.materialDualPasses.size()
                    ? &state.materialDualPasses[part.materialIndex] : nullptr;
                const MeshDrawState::EnvPass *gpuEnv = part.materialIndex < state.materialEnvPasses.size()
                    ? &state.materialEnvPasses[part.materialIndex] : nullptr;
                bool paletteAvailable = true;
                for (const GpuSkinPart &skinPart : part.gpuSkinParts)
                    for (std::uint8_t bone : skinPart.paletteBones)
                        paletteAvailable = paletteAvailable && bone < state.skinPalette.size();
                const bool rigidOnlyGate = !gpuSkinDbgRigidOnly() ||
                    (part.skinLayout.genericFirst == part.sourceVertices.size() && !part.skinLayout.runs.empty());
                const bool gpuCanDraw = m_gpuSkinEnabled && part.skinned && !part.gpuSkinParts.empty() && rigidOnlyGate &&
                    paletteAvailable && state.gouraudShading && (!part.lighting || !state.lightingEnabled ||
                        (state.directionalLights.size() <= 4u && state.localLights.size() <= 4u)) &&
                    !(gpuDual && gpuDual->enabled) && !(gpuEnv && gpuEnv->enabled);
                if (part.skinned && m_gpuSkinEnabled)
                {
                    if (!gpuCanDraw)
                    {
                        ++m_gpuSkinCpuFallbacks;
                        const std::size_t reason = part.gpuSkinParts.empty() ? 0u :
                            !paletteAvailable ? 1u : !state.gouraudShading ? 2u :
                            (part.lighting && state.lightingEnabled &&
                             (state.directionalLights.size() > 4u || state.localLights.size() > 4u)) ? 3u : 4u;
                        ++m_gpuSkinFallbackReasons[reason];
                    }
                }
                if (gpuCanDraw)
                {
                    const MeshDrawState::SamplerState *sampler = part.materialIndex < state.materialSamplers.size()
                        ? &state.materialSamplers[part.materialIndex] : nullptr;
                    phase.skip();
                    drawGpuSkinPart(part, model, state, color,
                                    gpuTexture == m_textures.end() ? 0u : gpuTexture->second,
                                    sampler, solid);
                    if (m_gl.on)
                    {
                        // the skin path sets its own program, arrays, texture and blend state
                        m_gl.unknown();
                        m_gl.skinTouched = true;
                        m_samplerCache.clear();
                    }
                    phase.lap(7);
                    if (phase.timing) ++phase.timing->partsGpuSkin;
                    continue;
                }
            }
            const bool ownVertices = colorBuffer == 0u && part.gpuVertices.size() == part.sourceVertices.size();
            const MeshDrawState::DualPass *dual = part.materialIndex < state.materialDualPasses.size()
                ? &state.materialDualPasses[part.materialIndex]
                : nullptr;
            const auto dualTexture = dual && dual->enabled && !dual->textureName.empty() && ownVertices
                ? m_textures.find(textureKey(dual->textureName)) : m_textures.end();
            const MeshDrawState::EnvPass *env = part.materialIndex < state.materialEnvPasses.size()
                ? &state.materialEnvPasses[part.materialIndex]
                : nullptr;
            const auto envTexture = env && env->enabled && part.hasNormals && !env->textureName.empty() && ownVertices
                ? m_textures.find(textureKey(env->textureName)) : m_textures.end();
            const auto dualCurrent = [&] {
                const DrawPart::LayerCopy &copy = part.layers.dual;
                return copy.bake != 0u && copy.bake == part.layers.bake &&
                       detail::StaticVertexCacheKey::equal(copy.uvTransform, dual->uvTransform);
            };
            const auto envCurrent = [&] {
                const DrawPart::LayerCopy &copy = part.layers.env;
                return copy.bake != 0u && copy.bake == part.layers.bake && copy.model == model &&
                       copy.frameRight == env->frameRight && copy.frameUp == env->frameUp &&
                       copy.coefficient == env->coefficient && copy.frameBufferAlpha == env->frameBufferAlpha;
            };
            if (ownVertices)
            {
                const std::vector<std::uint8_t> *skinBones = part.skinned ? &part.usedBones : nullptr;
                const std::vector<Matrix4> *skinPalette = part.skinned ? &state.skinPalette : nullptr;
                const bool diag = resourceDiagEnabled();
                const unsigned mismatchReasons = part.staticVertexCache.mismatch(
                    model, part.material, color, part.lighting, part.hasPrelight, state, currentUvTransform,
                    skinBones, skinPalette);
                const bool uploadVertices = meshReuseEnabled()
                    ? !detail::canReuseVertexData(mismatchReasons == 0u)
                    : !detail::canReuseStaticVertexData(part.skinned, mismatchReasons == 0u);
                // A layer to be made anew starts from gpuVertices, which may hold another copy's bake.
                const bool regenerateVertices = uploadVertices ||
                    (part.cpuBake != part.layers.bake &&
                     ((dualTexture != m_textures.end() && !dualCurrent()) || (envTexture != m_textures.end() && !envCurrent())));
                if (diag)
                {
                    MeshTiming &mt = m_target ? m_meshTimingTarget : m_meshTiming;
                    ++mt.reasons[part.skinned ? 1 : 0][mismatchReasons & 0x1ffu];
                    if (!regenerateVertices)
                        ++mt.reusedParts[part.skinned ? 1 : 0];
                }
                if (regenerateVertices)
                {
                    const std::uint64_t regenStart = diag ? diagNowUs() : 0u;
                    std::uint64_t computeEnd = 0u;
                    struct RegenTimer
                    {
                        VitaGlRenderer *self; bool skinned; std::size_t verts; std::uint64_t start; bool target;
                        std::uint64_t *computeEnd;
                        ~RegenTimer()
                        {
                            if (!start) return;
                            const std::uint64_t now = diagNowUs();
                            MeshTiming &t = target ? self->m_meshTimingTarget : self->m_meshTiming;
                            t.regenUs += now - start;
                            t.computeUs += (*computeEnd ? *computeEnd : now) - start;
                            t.regenVerts += static_cast<std::uint32_t>(verts);
                            (skinned ? t.regenSkinnedParts : t.regenStaticParts)++;
                            (skinned ? t.regenSkinnedVerts : t.regenStaticVerts) += static_cast<std::uint32_t>(verts);
                        }
                    } regenTimer{this, part.skinned, part.sourceVertices.size(), regenStart, m_target != nullptr,
                                 &computeEnd};
                    detail::RegenContext fastContext;
                    const bool fast = meshFastRegenEnabled() &&
                        detail::prepareRegenContext(fastContext, model, state.skinPalette, part.material, color,
                                                    part.lighting, part.hasPrelight, state, currentUvTransform);
                    if (fast)
                    {
                        detail::regenerateVertices(fastContext, part.skinned, part.skinned ? &part.skinLayout : nullptr,
                                                   part.sourceVertices.data(),
                                                   part.gpuVertices.data(), part.sourceVertices.size());
                        if (diag && meshVerifyEnabled())
                        {
                            MeshTiming &mt = m_target ? m_meshTimingTarget : m_meshTiming;
                            for (std::size_t i = 0; i < part.sourceVertices.size(); ++i)
                            {
                                const Vertex posed = part.skinned ? poseSkinVertex(part.sourceVertices[i], state.skinPalette)
                                                                  : part.sourceVertices[i];
                                const auto shaded = shadeVertexColor(posed, part.material, color, part.lighting,
                                                                     part.hasPrelight, state, model);
                                const auto uvRef = transformTexCoord(part.sourceVertices[i].texCoord, currentUvTransform);
                                const GpuVertex &got = part.gpuVertices[i];
                                ++mt.verifyVerts;
                                int worst = 0;
                                for (int c = 0; c < 4; ++c)
                                    worst = std::max(worst, std::abs(static_cast<int>(shaded[c]) - static_cast<int>(got.color[c])));
                                mt.verifyColorOff1 += worst == 1 ? 1u : 0u;
                                mt.verifyColorBad += worst > 1 ? 1u : 0u;
                                float pd = 0.0f;
                                for (int c = 0; c < 3; ++c)
                                    pd = std::max(pd, std::fabs(posed.position[c] - got.position[c]));
                                mt.verifyPosMax = std::max(mt.verifyPosMax, pd);
                                mt.verifyPosBad += pd > 1.0e-3f ? 1u : 0u;
                                mt.verifyUvBad += (std::fabs(uvRef[0] - got.uv[0]) > 1.0e-6f ||
                                                   std::fabs(uvRef[1] - got.uv[1]) > 1.0e-6f) ? 1u : 0u;
                            }
                        }
                        if (diag && meshBenchEnabled())
                        {
                            // Same work again with warm caches: tells memory stalls from arithmetic.
                            const std::uint64_t hotStart = diagNowUs();
                            detail::regenerateVertices(fastContext, part.skinned, part.skinned ? &part.skinLayout : nullptr,
                                                       part.sourceVertices.data(),
                                                       part.gpuVertices.data(), part.sourceVertices.size());
                            MeshTiming &mt = m_target ? m_meshTimingTarget : m_meshTiming;
                            mt.hotUs += diagNowUs() - hotStart;
                            mt.hotVerts += static_cast<std::uint32_t>(part.sourceVertices.size());
                        }
                    }
                    else
                    {
                        for (std::size_t i = 0; i < part.sourceVertices.size(); ++i)
                        {
                            const Vertex posed = part.skinned ? poseSkinVertex(part.sourceVertices[i], state.skinPalette)
                                                              : part.sourceVertices[i];
                            std::copy(posed.position.begin(), posed.position.end(), part.gpuVertices[i].position);
                            if (currentUvTransform.enabled)
                            {
                                const auto uv = transformTexCoord(part.sourceVertices[i].texCoord, currentUvTransform);
                                part.gpuVertices[i].uv[0] = uv[0];
                                part.gpuVertices[i].uv[1] = uv[1];
                            }
                            else
                            {
                                part.gpuVertices[i].uv[0] = part.sourceVertices[i].texCoord[0];
                                part.gpuVertices[i].uv[1] = part.sourceVertices[i].texCoord[1];
                            }
                            const auto shaded = shadeVertexColor(posed, part.material, color,
                                                                 part.lighting, part.hasPrelight, state, model);
                            std::copy(shaded.begin(), shaded.end(), part.gpuVertices[i].color);
                        }
                    }
                    if (diag)
                        computeEnd = diagNowUs();
                    if (uploadVertices || part.layers.bake == 0u)
                    {
                        glBufferSubData(GL_ARRAY_BUFFER, 0,
                                        static_cast<GLsizei>(part.gpuVertices.size() * sizeof(GpuVertex)),
                                        part.gpuVertices.data());
                        part.staticVertexCache.capture(model, part.material, color, part.lighting,
                                                       part.hasPrelight, state, currentUvTransform,
                                                       skinBones, skinPalette);
                        part.layers.bake = ++m_bakes;
                    }
                    part.cpuBake = part.layers.bake;
                }
            }
            phase.lap(2);
            glsClient(m_gl.colArr, GL_COLOR_ARRAY, true);
            const auto texture = partTexture;
            glsPointers(part.vertexBuffer, texture != m_textures.end());
            if (colorBuffer != 0u)
            {
                glBindBuffer(GL_ARRAY_BUFFER, colorBuffer);
                glColorPointer(4, GL_UNSIGNED_BYTE, 4, nullptr);
            }
            if (texture != m_textures.end())
            {
                const MeshDrawState::SamplerState *sampler = part.materialIndex < state.materialSamplers.size()
                    ? &state.materialSamplers[part.materialIndex] : nullptr;
                glsTexture(texture->second, resolveMeshSampler(state, sampler));
            }
            else
                glsTexture(0u, ResolvedSampler{});
            // FB_ONLY alpha test (see lighting.h): unskinned parts are drawn twice, skinned ones once.
            const bool alphaTwoPass = alphaTestFbOnly(state.alphaTest) && !part.skinned && !solid &&
                                      alphaTestFailPass(state.alphaTest).function != 0u;
            if (alphaTestFbOnly(state.alphaTest) && !solid)
                glsAlpha(alphaTwoPass ? alphaTestPassOne(state.alphaTest) : alphaTestSinglePass(state.alphaTest));
            phase.lap(3);
            glDrawElements(GL_TRIANGLES, part.indexCount, GL_UNSIGNED_SHORT, nullptr);
            if (phase.timing) { ++phase.timing->partsStatic; ++phase.timing->glDraws; }
            if (alphaTwoPass)
            {
                // The pixels that failed the test: still drawn, Z not written.
                glsAlpha(alphaTestFailPass(state.alphaTest));
                glsDepthMask(false);
                glDrawElements(GL_TRIANGLES, part.indexCount, GL_UNSIGNED_SHORT, nullptr);
                glsDepthMask(state.depthWrite);
                glsAlpha(alphaTestPassOne(state.alphaTest));
                if (phase.timing) ++phase.timing->glDraws;
            }
            phase.lap(4);

            if (solid && (dualTexture != m_textures.end() || envTexture != m_textures.end()))
            {
                // the layers are drawn with the test of the mesh
                const bool twice = alphaTestFbOnly(state.alphaTest) && !part.skinned && alphaTestFailPass(state.alphaTest).function != 0u;
                glsAlpha(!alphaTestFbOnly(state.alphaTest) ? state.alphaTest : twice ? alphaTestPassOne(state.alphaTest) : alphaTestSinglePass(state.alphaTest));
                alphaOff = false;
            }
            if (dualTexture != m_textures.end())
            {
                if (m_gl.on) { m_gl.unknown(); m_samplerCache.clear(); }
                applyMeshSampler(dualTexture->second, state, &dual->sampler);
                DrawPart::LayerCopy &copy = part.layers.dual;
                if (!dualCurrent())
                {
                    m_layerVertices = part.gpuVertices;
                    for (std::size_t i = 0; i < part.sourceVertices.size(); ++i)
                    {
                        // Second texture coordinate set, carried in weights (see decodeNativeMesh).
                        const Vertex &dualSource = part.sourceVertices[i];
                        const bool hasUv1 = !part.skinned && dualSource.weights[2] == 1.0f;
                        const std::array<float, 2> dualBase = hasUv1
                            ? std::array<float, 2>{dualSource.weights[0], dualSource.weights[1]} : dualSource.texCoord;
                        const auto uv = transformTexCoord(dualBase, dual->uvTransform);
                        m_layerVertices[i].uv[0] = uv[0];
                        m_layerVertices[i].uv[1] = uv[1];
                    }
                    uploadLayer(copy, part.layers.bake);
                    copy.uvTransform = dual->uvTransform;
                }
                bindLayer(copy, dualTexture->second);
                glEnable(GL_BLEND);
                glBlendEquation(GL_FUNC_ADD);
                glBlendFunc(rwBlendFactor(dual->srcBlend), rwBlendFactor(dual->dstBlend));
                glDrawElements(GL_TRIANGLES, part.indexCount, GL_UNSIGNED_SHORT, nullptr);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            }

            if (envTexture != m_textures.end())
            {
                if (m_gl.on) { m_gl.unknown(); m_samplerCache.clear(); }
                applyMeshSampler(envTexture->second, state, &env->sampler);
                DrawPart::LayerCopy &copy = part.layers.env;
                if (!envCurrent())
                {
                    m_layerVertices = part.gpuVertices;
                    const float coefficient = std::clamp(env->coefficient, 0.0f, 1.0f);
                    for (std::size_t i = 0; i < part.sourceVertices.size(); ++i)
                    {
                        const Vertex posed = part.skinned ? poseSkinVertex(part.sourceVertices[i], state.skinPalette)
                                                          : part.sourceVertices[i];
                        const auto uv = environmentTexCoord(posed, model, *env);
                        GpuVertex &out = m_layerVertices[i];
                        out.uv[0] = uv[0];
                        out.uv[1] = uv[1];
                        const float alpha = env->frameBufferAlpha ? static_cast<float>(out.color[3]) / 255.0f : 1.0f;
                        const auto level = static_cast<std::uint8_t>(std::lround(255.0f * coefficient * alpha));
                        out.color[0] = level;
                        out.color[1] = level;
                        out.color[2] = level;
                        out.color[3] = 255u;
                    }
                    uploadLayer(copy, part.layers.bake);
                    copy.model = model;
                    copy.frameRight = env->frameRight;
                    copy.frameUp = env->frameUp;
                    copy.coefficient = env->coefficient;
                    copy.frameBufferAlpha = env->frameBufferAlpha;
                }
                bindLayer(copy, envTexture->second);
                glEnable(GL_BLEND);
                glBlendEquation(GL_FUNC_ADD);
                glBlendFunc(GL_ONE, GL_ONE);
                glDrawElements(GL_TRIANGLES, part.indexCount, GL_UNSIGNED_SHORT, nullptr);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            }
            if (!m_gl.on)
            {
                glBlendEquation(GL_FUNC_ADD);
                glEnable(GL_BLEND);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            }
            phase.lap(5);
        }
        if (m_gl.on)
        {
            // the state is put back to the baseline by leaveMesh() when the run of mesh draws ends
            glPopMatrix();
            phase.lap(6);
            return;
        }
        glPopMatrix();
        leaveGpuMesh();
        meshEpilogue();
        phase.lap(6);
    }

    // The state every other drawer starts from (without the state cache of P3FES_MESH_GLCACHE).
    void meshEpilogue()
    {
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glDisableClientState(GL_COLOR_ARRAY);
        glColor4ub(255u, 255u, 255u, 255u);
        glDisableClientState(GL_VERTEX_ARRAY);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glDisable(GL_TEXTURE_2D);
        glUseProgram(0);
        for (GLuint attribute = 0; attribute < 6u; ++attribute)
            glDisableVertexAttribArray(attribute);
        glDisable(GL_ALPHA_TEST);
        glDisable(GL_FOG);
        glShadeModel(GL_SMOOTH);
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        glDisable(GL_CULL_FACE);
    }

    // m_layerVertices into the copy's own buffer.
    void uploadLayer(DrawPart::LayerCopy &copy, std::uint64_t bake)
    {
        const auto bytes = static_cast<GLsizei>(m_layerVertices.size() * sizeof(GpuVertex));
        if (copy.vertexBuffer == 0u)
        {
            glGenBuffers(1, &copy.vertexBuffer);
            glBindBuffer(GL_ARRAY_BUFFER, copy.vertexBuffer);
            glBufferData(GL_ARRAY_BUFFER, bytes, m_layerVertices.data(), GL_STATIC_DRAW);
        }
        else
        {
            glBindBuffer(GL_ARRAY_BUFFER, copy.vertexBuffer);
            glBufferSubData(GL_ARRAY_BUFFER, 0, bytes, m_layerVertices.data());
        }
        copy.bake = bake;
        ++m_layerUploads;
    }
    void bindLayer(const DrawPart::LayerCopy &copy, GLuint texture)
    {
        glBindBuffer(GL_ARRAY_BUFFER, copy.vertexBuffer);
        glVertexPointer(3, GL_FLOAT, sizeof(GpuVertex), reinterpret_cast<const void *>(offsetof(GpuVertex, position)));
        glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(GpuVertex), reinterpret_cast<const void *>(offsetof(GpuVertex, color)));
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, texture);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        glTexCoordPointer(2, GL_FLOAT, sizeof(GpuVertex), reinterpret_cast<const void *>(offsetof(GpuVertex, uv)));
        ++m_layerDraws;
    }
    std::vector<GpuVertex> m_layerVertices;
    std::uint64_t m_bakes = 0;
    std::uint32_t m_layerUploads = 0, m_layerDraws = 0;

    void drawWorldLines(const std::vector<Vertex> &vertices, const Matrix4 &model,
                        std::string_view textureName, const MeshDrawState &state) override
    {
        if (vertices.size() < 2u)
            return;
        flushScreenBatch();
        if (!m_in3D)
            apply3D();

        applyAlphaTest(state.alphaTest);
        applyFog(state.fog);
        applyShadeMode(state.gouraudShading);

        std::vector<GpuVertex> gpu(vertices.size());
        for (std::size_t i = 0; i < vertices.size(); ++i)
        {
            const Vertex &in = vertices[i];
            GpuVertex &out = gpu[i];
            std::copy(in.position.begin(), in.position.end(), out.position);
            std::copy(in.texCoord.begin(), in.texCoord.end(), out.uv);
            std::copy(in.color.begin(), in.color.end(), out.color);
        }

        if (state.depthTest) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
        glDepthMask(state.depthWrite ? GL_TRUE : GL_FALSE);
        glBlendEquation(GL_FUNC_ADD);
        if (!state.blendEnabled)
            glDisable(GL_BLEND);
        else if (!state.materialBlends.empty() && state.materialBlends[0].enabled)
        {
            glEnable(GL_BLEND);
            if (state.materialBlends[0].subtract)
            {
                glBlendEquationSeparate(GL_FUNC_REVERSE_SUBTRACT, GL_FUNC_ADD);
                glBlendFuncSeparate(rwBlendFactor(state.materialBlends[0].src), rwBlendFactor(state.materialBlends[0].dst),
                                    GL_ONE, GL_ZERO);
            }
            else
                glBlendFunc(rwBlendFactor(state.materialBlends[0].src), rwBlendFactor(state.materialBlends[0].dst));
        }
        else
        {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        }

        GLuint texture = 0u;
        if (!textureName.empty())
        {
            const auto found = m_textures.find(textureKey(textureName));
            if (found != m_textures.end())
            {
                texture = found->second;
                applyMeshSampler(texture, state);
            }
        }
        if (texture)
        {
            glEnable(GL_TEXTURE_2D);
            glBindTexture(GL_TEXTURE_2D, texture);
        }
        else
            glDisable(GL_TEXTURE_2D);

        glMatrixMode(GL_MODELVIEW);
        glPushMatrix();
        glMultMatrixf(model.data());
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_COLOR_ARRAY);
        glVertexPointer(3, GL_FLOAT, sizeof(GpuVertex), &gpu[0].position[0]);
        glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(GpuVertex), &gpu[0].color[0]);
        if (texture)
        {
            glEnableClientState(GL_TEXTURE_COORD_ARRAY);
            glTexCoordPointer(2, GL_FLOAT, sizeof(GpuVertex), &gpu[0].uv[0]);
        }
        else
            glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(gpu.size()));
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glDisableClientState(GL_COLOR_ARRAY);
        glDisableClientState(GL_VERTEX_ARRAY);
        glPopMatrix();
        glBindTexture(GL_TEXTURE_2D, 0);
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_ALPHA_TEST);
        glDisable(GL_FOG);
        glShadeModel(GL_SMOOTH);

        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDisable(GL_CULL_FACE);
    }

    void drawScreenTriangles(const std::vector<ScreenVertex> &vertices,
                             float sourceWidth, float sourceHeight,
                             std::string_view textureName,
                             const ScreenDrawState &state) override
    {
        leaveMesh();
        if (!detail::screenBatchEnabled() || m_target || vertices.empty() || sourceWidth <= 0.0f || sourceHeight <= 0.0f)
        {
            flushScreenBatch();
            drawScreenPrimitive(vertices, sourceWidth, sourceHeight, textureName, state, GL_TRIANGLES);
            return;
        }
        // the haze goes with the haze, everything else first waits for what was taken before
        if (offerVeil(vertices, sourceWidth, sourceHeight, textureName, state))
            return;
        submitScreenTriangles(vertices, sourceWidth, sourceHeight, textureName, state);
    }

    void drawScreenLines(const std::vector<ScreenVertex> &vertices,
                         float sourceWidth, float sourceHeight,
                         std::string_view textureName,
                         const ScreenDrawState &state) override
    {
        flushScreenBatch();
        drawScreenPrimitive(vertices, sourceWidth, sourceHeight, textureName, state, GL_LINES);
    }

    std::string drainDiagReport() override
    {
        if (!resourceDiagEnabled() || (m_screenTiming.draws == 0u && m_screenTiming.submits == 0u))
            return {};
        char meshLine[400];
        {
            const MeshTiming &a = m_meshTiming, &b = m_meshTimingTarget;
            std::snprintf(meshLine, sizeof meshLine,
                          "[native-mesh] display: calls=%u us=%llu regen-us=%llu (skinned parts=%u static parts=%u verts=%u) | target passes: calls=%u us=%llu regen-us=%llu (skinned parts=%u static parts=%u verts=%u)\n",
                          a.calls, static_cast<unsigned long long>(a.us), static_cast<unsigned long long>(a.regenUs),
                          a.regenSkinnedParts, a.regenStaticParts, a.regenVerts,
                          b.calls, static_cast<unsigned long long>(b.us), static_cast<unsigned long long>(b.regenUs),
                          b.regenSkinnedParts, b.regenStaticParts, b.regenVerts);
            for (int pass = 0; pass < 2; ++pass)
            {
                const MeshTiming &m = pass ? b : a;
                char reasonLine[600];
                int len = std::snprintf(reasonLine, sizeof reasonLine,
                                        "[native-regen] %s: hot-us=%llu hot-verts=%u compute-us=%llu upload-us=%llu verts skinned=%u static=%u reused skinned=%u static=%u | why static:",
                                        pass ? "target" : "display",
                                        static_cast<unsigned long long>(m.hotUs), m.hotVerts,
                                        static_cast<unsigned long long>(m.computeUs),
                                        static_cast<unsigned long long>(m.regenUs - m.computeUs),
                                        m.regenSkinnedVerts, m.regenStaticVerts, m.reusedParts[1], m.reusedParts[0]);
                for (int kind = 0; kind < 2 && len > 0 && len < static_cast<int>(sizeof reasonLine) - 40; ++kind)
                {
                    if (kind == 1)
                        len += std::snprintf(reasonLine + len, sizeof reasonLine - len, " | skinned:");
                    for (unsigned r = 0; r < 512 && len < static_cast<int>(sizeof reasonLine) - 40; ++r)
                        if (m.reasons[kind][r])
                            len += std::snprintf(reasonLine + len, sizeof reasonLine - len, " 0x%x=%u", r, m.reasons[kind][r]);
                }
                std::fprintf(stderr, "%s\n", reasonLine);
                if (m.verifyVerts)
                    std::fprintf(stderr, "[native-verify] %s: verts=%llu color-off-by-1=%llu color-bad=%llu pos-bad=%llu (max %.2e) uv-bad=%llu\n",
                                 pass ? "target" : "display", static_cast<unsigned long long>(m.verifyVerts),
                                 static_cast<unsigned long long>(m.verifyColorOff1),
                                 static_cast<unsigned long long>(m.verifyColorBad),
                                 static_cast<unsigned long long>(m.verifyPosBad), m.verifyPosMax,
                                 static_cast<unsigned long long>(m.verifyUvBad));
            }
            if (a.phaseUs[0] || a.phaseUs[7] || a.phaseUs[4])
                std::fprintf(stderr,
                             "[native-mesh-phase] display us/frame-window: prologue=%llu bind+blend=%llu regen+rest=%llu pointers+texture=%llu gldraw=%llu dual/env+reset=%llu epilogue=%llu gpuskin=%llu | parts static=%u gpuskin=%u gl-draws=%u\n",
                             static_cast<unsigned long long>(a.phaseUs[0]), static_cast<unsigned long long>(a.phaseUs[1]),
                             static_cast<unsigned long long>(a.phaseUs[2]), static_cast<unsigned long long>(a.phaseUs[3]),
                             static_cast<unsigned long long>(a.phaseUs[4]), static_cast<unsigned long long>(a.phaseUs[5]),
                             static_cast<unsigned long long>(a.phaseUs[6]), static_cast<unsigned long long>(a.phaseUs[7]),
                             a.partsStatic, a.partsGpuSkin, a.glDraws);
            if (a.mergedParts || a.mergeBatches)
                std::fprintf(stderr, "[native-mesh-merge] display: merged parts=%u verts=%u in %u draws\n",
                             a.mergedParts, a.mergedVerts, a.mergeBatches);
            m_meshTiming = {};
            m_meshTimingTarget = {};
        }
        const ScreenTiming &t = m_screenTiming;
        const double n = std::max<double>(t.draws, 1.0);
        const double sn = std::max<double>(t.submits, 1.0);
        char line[500];
        std::snprintf(line, sizeof line,
                      "[native-screen] batch=%d atlas=%d gl-calls: submits=%u draws=%u gl-draws=%u verts/draw=%.1f | per gl call us: total=%.1f state=%.1f texture=%.1f blend=%.1f matrix=%.1f arrays=%.1f gldraw=%.1f restore=%.1f | submit=%.2f us each | atlas writes=%u us=%llu\n",
                      detail::screenBatchEnabled() ? 1 : 0, detail::screenAtlasEnabled() ? 1 : 0,
                      t.submits, t.draws, t.glDraws, t.vertices / n,
                      (t.us[0] + t.us[1] + t.us[2] + t.us[3] + t.us[4] + t.us[5] + t.us[6]) / n,
                      t.us[0] / n, t.us[1] / n, t.us[2] / n, t.us[3] / n, t.us[4] / n, t.us[5] / n, t.us[6] / n,
                      t.submitUs / sn, m_atlasWrites, static_cast<unsigned long long>(m_atlasWriteUs));
        m_atlasWrites = 0;
        m_atlasWriteUs = 0;
        m_screenTiming = {};
        char layerLine[256];
        std::snprintf(layerLine, sizeof layerLine, "[native-layers] second layers drawn=%u made anew=%u | parts solid=%u others=%u | veils=%u in %u draws %u us | colours made=%u kept=%u | whole on the GPU=%u\n", m_layerDraws, m_layerUploads, m_solidParts, m_otherParts,
                      m_veilSprites, m_veilDraws, static_cast<unsigned>(m_veilUs), m_colorsMade, m_colorsKept, m_gpuMeshDraws);
        m_gpuMeshDraws = 0u;
        char whyLine[512];
        std::snprintf(whyLine, sizeof whyLine, "[native-gpu-mesh] not: first draws or unlit=%u flat/local lights=%u test keeps colour=%u other test=%u stretched=%u bones=%u weights=%u program=%u | batches: draws=%u in %u calls %llu us, new ones: solid=%u after solid=%u texture=%u shader=%u blend=%u else=%u | solid: apart=%u settings=%u picture=%u | sent off %u times\n",
                      m_gpuMeshNot[0], m_gpuMeshNot[1], m_gpuMeshNot[2], m_gpuMeshNot[3], m_gpuMeshNot[4], m_gpuMeshNot[5], m_gpuMeshNot[6], m_gpuMeshNot[7], m_rigidDraws, m_rigidRuns,
                      static_cast<unsigned long long>(m_rigidUs), m_rigid.breaks[0], m_rigid.breaks[1], m_rigid.breaks[2], m_rigid.breaks[3], m_rigid.breaks[4], m_rigid.breaks[5],
                      m_rigid.solids[0], m_rigid.solids[1], m_rigid.solids[2], m_rigidFlushes);
        m_rigidFlushes = 0u;
        for (std::uint32_t &n : m_rigid.solids)
            n = 0u;
        for (std::uint32_t &n : m_rigid.breaks)
            n = 0u;
        m_rigidDraws = m_rigidRuns = 0u;
        m_rigidUs = 0u;
        for (std::uint32_t &n : m_gpuMeshNot)
            n = 0u;
        m_colorsMade = m_colorsKept = 0u;
        m_veilSprites = m_veilDraws = 0u;
        m_veilUs = 0u;
        m_layerDraws = m_layerUploads = m_solidParts = m_otherParts = 0u;
        return std::string(meshLine) + line + layerLine + whyLine;
    }

    void endFrame() override
    {
        flushScreenBatch();
        glDisable(GL_DEPTH_TEST);
        for (const Overlay overlay : {g_titleNote.load(std::memory_order_acquire), g_configNote.load(std::memory_order_acquire), g_overlay.load(std::memory_order_acquire)})
            if (overlay)
            drawOverlay(overlay);
        const std::uint64_t swapUs = gpuTimeStart();
        EndDrawing();
        gpuTimeEnd(swapUs);
        m_in3D = false;
        if (m_gpuSkinEnabled && resourceDiagEnabled() && ++m_gpuSkinReportFrames % 120u == 0u)
            reportSkinStats();
    }

private:
    // P3FES_GPU_TIME=1: the GPU's time for one picture in 60. The picture before it is waited for, so the GPU is idle when
    // the measured one is handed over (vitaGL sends a scene when it ends). Texture targets drawn earlier in the frame
    // count only if they are still running then.
    std::uint64_t gpuTimeStart()
    {
        static const bool on = [] { const char *v = std::getenv("P3FES_GPU_TIME"); return v && *v == '1'; }();
        if (!on || !g_ps2Measuring.load(std::memory_order_relaxed) || ++m_gpuTimeFrame % 60u != 0u)
            return 0u;
        return gpuClockUs();
    }
    void gpuTimeEnd(std::uint64_t swapUs)
    {
        if (m_gpuTimeFrame % 60u == 59u && g_ps2Measuring.load(std::memory_order_relaxed))
        {
            std::lock_guard<std::recursive_mutex> lock(ps2xVitaGlMutex());
            glFinish();
        }
        if (swapUs == 0u)
            return;
        {
            std::lock_guard<std::recursive_mutex> lock(ps2xVitaGlMutex());
            glFinish();
        }
        std::fprintf(stderr, "[native-gpu] picture %u: %.1f ms\n", static_cast<unsigned>(m_gpuTimeFrame), static_cast<double>(gpuClockUs() - swapUs) / 1000.0);
    }
    static std::uint64_t gpuClockUs()
    {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    std::uint32_t m_gpuTimeFrame = 0;

    // The state the raylib calls expect. beginFrame sets the renderer's own again.
    void drawOverlay(Overlay overlay)
    {
        leaveMesh();
        const int width = std::max(GetScreenWidth(), 1), height = std::max(GetScreenHeight(), 1);
        glUseProgram(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        glDisableClientState(GL_COLOR_ARRAY);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glViewport(0, 0, width, height);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_ALPHA_TEST);
        glDisable(GL_FOG);
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ZERO);
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        glOrthof(0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, -1.0f, 1.0f);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        overlay(width, height);
        glColor4ub(255u, 255u, 255u, 255u);
        glDepthMask(GL_TRUE);
    }

    void reportSkinStats() const
    {
        if (resourceDiagEnabled() && m_gpuSkinEnabled)
            std::fprintf(stderr, "[native-skin] draws=%llu cpu-fallbacks=%llu reason(no-batch=%llu,palette=%llu,flat=%llu,lights=%llu,dual-env=%llu)\n",
                         static_cast<unsigned long long>(m_gpuSkinDraws),
                         static_cast<unsigned long long>(m_gpuSkinCpuFallbacks),
                         static_cast<unsigned long long>(m_gpuSkinFallbackReasons[0]),
                         static_cast<unsigned long long>(m_gpuSkinFallbackReasons[1]),
                         static_cast<unsigned long long>(m_gpuSkinFallbackReasons[2]),
                         static_cast<unsigned long long>(m_gpuSkinFallbackReasons[3]),
                         static_cast<unsigned long long>(m_gpuSkinFallbackReasons[4]));
    }

    static Matrix4 multiplyMatrix(const Matrix4 &a, const Matrix4 &b)
    {
        Matrix4 out{};
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 4; ++row)
                for (int k = 0; k < 4; ++k)
                    out[column * 4 + row] += a[k * 4 + row] * b[column * 4 + k];
        return out;
    }

    Matrix4 currentProjection() const
    {
        if (m_camera.useMatrices)
            return m_camera.projection;
        const float aspect = 640.0f / 448.0f;
        constexpr float nearPlane = 0.1f;
        constexpr float farPlane = 10000.0f;
        const float radians = m_camera.fovy * 0.008726646259971648f;
        const float top = nearPlane * std::tan(std::max(radians, 0.01f));
        const float right = top * aspect;
        Matrix4 projection{};
        projection[0] = nearPlane / right;
        projection[5] = nearPlane / top;
        projection[10] = -(farPlane + nearPlane) / (farPlane - nearPlane);
        projection[11] = -1.0f;
        projection[14] = -(2.0f * farPlane * nearPlane) / (farPlane - nearPlane);
        return projection;
    }

    Matrix4 currentView() const
    {
        return m_camera.useMatrices ? m_camera.view : lookAt(m_camera);
    }

    static void matrixRows(const Matrix4 &matrix, float *rows, int rowCount = 4)
    {
        for (int row = 0; row < rowCount; ++row)
        {
            rows[row * 4 + 0] = matrix[row];
            rows[row * 4 + 1] = matrix[row + 4];
            rows[row * 4 + 2] = matrix[row + 8];
            rows[row * 4 + 3] = matrix[row + 12];
        }
    }

    void drawGpuSkinPart(DrawPart &part, const Matrix4 &model, const MeshDrawState &state,
                         const std::array<std::uint8_t, 4> &materialColor, GLuint texture,
                         const MeshDrawState::SamplerState *sampler, bool solid)
    {
        const SkinProgram &skin = solid && texture && m_skinSolidProgram.program ? m_skinSolidProgram : m_skinProgram;
        const MeshDrawState::UvTransform *uvTransform = part.materialIndex < state.materialUvTransforms.size()
            ? &state.materialUvTransforms[part.materialIndex] : nullptr;
        const MeshDrawState::UvTransform defaultUv{};
        const MeshDrawState::UvTransform &uv = uvTransform ? *uvTransform : defaultUv;
        const Matrix4 view = currentView();
        const Matrix4 viewModel = multiplyMatrix(view, model);
        const Matrix4 mvp = multiplyMatrix(currentProjection(), viewModel);
        std::array<float, 16> mvpRows{};
        std::array<float, 12> modelRows{};
        matrixRows(mvp, mvpRows.data());
        matrixRows(model, modelRows.data(), 3);

        const auto norm = [](std::uint8_t c) { return static_cast<float>(c) / 255.0f; };
        const GLfloat material[4]{norm(materialColor[0]), norm(materialColor[1]), norm(materialColor[2]), norm(materialColor[3])};
        const GLfloat terms[4]{part.material.ambient, part.material.diffuse, part.material.specular, 0.0f};
        GLfloat ambient[4]{0.0f, 0.0f, 0.0f, part.hasPrelight ? 1.0f : 0.0f};
        const bool useLighting = part.lighting && state.lightingEnabled;
        if (useLighting)
            for (int c = 0; c < 3; ++c)
                ambient[c] = state.ambientLight[c] * part.material.ambient;

        GLfloat dirDirections[16]{}, dirColors[16]{};
        GLfloat localPositions[16]{}, localDirections[16]{}, localCones[16]{}, localColors[16]{};
        if (useLighting)
        {
            for (std::size_t i = 0; i < state.directionalLights.size(); ++i)
                for (int c = 0; c < 3; ++c)
                {
                    dirDirections[i * 4u + c] = state.directionalLights[i].direction[c];
                    dirColors[i * 4u + c] = state.directionalLights[i].color[c];
                }
            for (std::size_t i = 0; i < state.localLights.size(); ++i)
            {
                const auto &light = state.localLights[i];
                for (int c = 0; c < 3; ++c)
                {
                    localPositions[i * 4u + c] = light.position[c];
                    localDirections[i * 4u + c] = light.direction[c];
                    localColors[i * 4u + c] = light.color[c];
                }
                localPositions[i * 4u + 3u] = light.radius;
                localCones[i * 4u] = light.minusCosAngle;
                localDirections[i * 4u + 3u] =
                    light.type == MeshDrawState::LocalLight::Type::Point ? 0.0f :
                    light.type == MeshDrawState::LocalLight::Type::Spot ? 1.0f : 2.0f;
            }
        }

        const GLfloat uvRows[8]{uv.rightX, uv.upX, uv.posX, 0.0f,
                                uv.rightY, uv.upY, uv.posY, 0.0f};
        const GLfloat fogColor[4]{state.fog.color[0] / 255.0f, state.fog.color[1] / 255.0f,
                                  state.fog.color[2] / 255.0f, 1.0f};
        glDisableClientState(GL_VERTEX_ARRAY);
        glDisableClientState(GL_COLOR_ARRAY);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glDisable(GL_ALPHA_TEST);
        glDisable(GL_FOG);
        glUseProgram(skin.program);
        glUniform4fv(skin.mvp, 4, mvpRows.data());
        glUniform4fv(skin.modelRows, 3, modelRows.data());
        glUniform4fv(skin.uvRows, 2, uvRows);
        glUniform4fv(skin.materialColor, 1, material);
        glUniform4fv(skin.materialTerms, 1, terms);
        glUniform4fv(skin.ambient, 1, ambient);
        glUniform1i(skin.directionalCount,
                    useLighting ? static_cast<GLint>(state.directionalLights.size()) : -1);
        glUniform4fv(skin.directionalDirections, 4, dirDirections);
        glUniform4fv(skin.directionalColors, 4, dirColors);
        glUniform1i(skin.localCount,
                    useLighting ? static_cast<GLint>(state.localLights.size()) : 0);
        glUniform4fv(skin.localPositions, 4, localPositions);
        glUniform4fv(skin.localDirections, 4, localDirections);
        glUniform4fv(skin.localCones, 4, localCones);
        glUniform4fv(skin.localColors, 4, localColors);
        glUniform1i(skin.sampler, 0);
        if (&skin == &m_skinProgram)
        {
            glUniform1i(skin.useTexture, texture ? 1 : 0);
            glUniform1i(skin.alphaEnabled, state.alphaTest.enabled && !solid ? 1 : 0);
            glUniform1i(skin.alphaFunction, state.alphaTest.function & 7u);
            glUniform1f(skin.alphaReference, state.alphaTest.reference / 255.0f);
        }
        glUniform1i(skin.fogEnabled, state.fog.enabled ? 1 : 0);
        glUniform2f(skin.fogRange, state.fog.start, state.fog.end);
        glUniform4fv(skin.fogColor, 1, fogColor);
        if (texture)
        {
            glEnable(GL_TEXTURE_2D);
            applyMeshSampler(texture, state, sampler);
        }
        else
            glDisable(GL_TEXTURE_2D);

        for (GpuSkinPart &skinPart : part.gpuSkinParts)
        {
            if (skinPart.paletteBones.size() > 24u)
                continue;
            std::array<GLfloat, 72u * 4u> paletteRows{};
            bool valid = true;
            for (std::size_t bone = 0; bone < skinPart.paletteBones.size(); ++bone)
            {
                const std::uint8_t sourceBone = skinPart.paletteBones[bone];
                if (sourceBone >= state.skinPalette.size())
                {
                    valid = false;
                    break;
                }
                const Matrix4 &matrix = state.skinPalette[sourceBone];
                const std::size_t base = bone * 12u;
                paletteRows[base + 0] = matrix[0]; paletteRows[base + 1] = matrix[4];
                paletteRows[base + 2] = matrix[8]; paletteRows[base + 3] = matrix[12];
                paletteRows[base + 4] = matrix[1]; paletteRows[base + 5] = matrix[5];
                paletteRows[base + 6] = matrix[9]; paletteRows[base + 7] = matrix[13];
                paletteRows[base + 8] = matrix[2]; paletteRows[base + 9] = matrix[6];
                paletteRows[base + 10] = matrix[10]; paletteRows[base + 11] = matrix[14];
            }
            if (!valid)
                return;
            glUniform1i(skin.skinCount, static_cast<GLint>(skinPart.paletteBones.size()));
            glUniform4fv(skin.skinRows, static_cast<GLsizei>(skinPart.paletteBones.size() * 3u), paletteRows.data());
            glBindBuffer(GL_ARRAY_BUFFER, skinPart.vertexBuffer);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, skinPart.indexBuffer);
            for (GLuint attribute = 0; attribute < 6u; ++attribute)
                glEnableVertexAttribArray(attribute);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GpuSkinVertex), reinterpret_cast<const void *>(offsetof(GpuSkinVertex, position)));
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(GpuSkinVertex), reinterpret_cast<const void *>(offsetof(GpuSkinVertex, uv)));
            glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(GpuSkinVertex), reinterpret_cast<const void *>(offsetof(GpuSkinVertex, color)));
            glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_FALSE, sizeof(GpuSkinVertex), reinterpret_cast<const void *>(offsetof(GpuSkinVertex, bones)));
            glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(GpuSkinVertex), reinterpret_cast<const void *>(offsetof(GpuSkinVertex, weights)));
            glVertexAttribPointer(5, 3, GL_FLOAT, GL_FALSE, sizeof(GpuSkinVertex), reinterpret_cast<const void *>(offsetof(GpuSkinVertex, normal)));
            glDrawElements(GL_TRIANGLES, skinPart.indexCount, GL_UNSIGNED_SHORT, nullptr);
            ++m_gpuSkinDraws;
        }
        glUseProgram(0);
        for (GLuint attribute = 0; attribute < 6u; ++attribute)
            glDisableVertexAttribArray(attribute);
        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_COLOR_ARRAY);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        applyAlphaTest(state.alphaTest);
        applyFog(state.fog);
        glBlendEquation(GL_FUNC_ADD);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }

    // The draw shows a whole texture (UV 0..1, so no neighbouring atlas cell can bleed in): filtered even when the
    // game asked for point sampling.
    bool wholeTextureLinear(const std::vector<ScreenVertex> &vertices, const ScreenDrawState &state) const
    {
        if (state.linearFilter)
            return true;
        if (m_target)
            return false;
        float u0 = 1.0f, u1 = 0.0f, v0 = 1.0f, v1 = 0.0f;
        for (const ScreenVertex &v : vertices)
        {
            u0 = std::min(u0, v.u); u1 = std::max(u1, v.u);
            v0 = std::min(v0, v.v); v1 = std::max(v1, v.v);
        }
        return u0 <= 0.01f && u1 >= 0.99f && v0 <= 0.01f && v1 >= 0.99f;
    }

    // Z bias of the next GEQUAL draw at the Z layer of `vertices` (see the comment in drawScreenPrimitive); counts it.
    float screenZBias(const ScreenVertex *vertices, std::size_t count, const ScreenDrawState &state)
    {
        if (m_target || !state.depthTest || state.depthFunction != ScreenDepthFunction::GreaterEqual ||
            !screenZBiasEnabled())
            return 0.0f;
        float zMax = vertices[0].z;
        for (std::size_t i = 1; i < count; ++i)
            zMax = std::max(zMax, vertices[i].z);
        std::uint32_t *counter = nullptr;
        for (auto &layer : m_screenZLayers)
            if (layer.first == vertices[0].z)
            {
                counter = &layer.second;
                break;
            }
        if (!counter)
        {
            m_screenZLayers.emplace_back(vertices[0].z, 0u);
            counter = &m_screenZLayers.back().second;
        }
        // Never past the near plane (Z = 1), and never more than a fraction of a layer.
        const float bias = std::min({static_cast<float>(*counter) * 2.5e-7f, 1.5e-4f, std::max(1.0f - zMax, 0.0f)});
        ++*counter;
        return bias;
    }

    // ---- screen draw batching (screen_batch.h)
    struct SmallTexture
    {
        std::uint32_t width = 0, height = 0;
        std::vector<std::uint8_t> rgba;
        detail::AtlasSlot slot;
    };
    std::unordered_map<std::string, SmallTexture> m_smallTextures;
    detail::AtlasAllocator m_atlas;
    std::vector<GLuint> m_atlasPages;
    detail::ScreenBatch m_batch;
    std::vector<std::uint8_t> m_atlasScratch;
    std::uint64_t m_frameNumber = 0;
    std::uint32_t m_atlasWrites = 0; // P3FES_RESOURCE_DIAG=1
    std::uint64_t m_atlasWriteUs = 0;

    // ---- HD pictures (see HdMemory in renderer.h)
    struct HdTexture
    {
        GLuint texture = 0u;
        std::shared_ptr<HdMemory> memory;
        std::size_t bytes = 0u;
        std::uint64_t used = 0u; // frame
    };
    struct HdPage
    {
        GLuint texture = 0u;
        void *pixels = nullptr;
    };
    struct HdGone
    {
        HdTexture texture;
        std::uint64_t frame;
    };
    static constexpr std::size_t kHdLeaveFree = 8u << 20u, kHdMostAhead = 32u << 20u;
    static constexpr std::uint32_t kHdPageBlocks = 256u; // a page is 1024x1024
    std::unordered_map<std::string, HdTexture> m_hd;
    std::unordered_map<std::string, detail::AtlasSlot> m_hdSmall; // in blocks
    std::vector<HdPage> m_hdPages;
    std::vector<HdGone> m_hdGone;
    detail::AtlasAllocator m_hdAtlas{static_cast<int>(kHdPageBlocks)};
    std::size_t m_hdBytes = 0u;
    unsigned m_hdEvictions = 0u;
    bool m_hdForScreen = false, m_hdFreeKnown = true;

    // Free video memory. The emulator has no real number (more free than there is): there it is what a Vita has in a room, less the HD
    // pictures. P3FES_HD_FREE_MB=n: n instead, to try what happens when it gets short.
    std::size_t hdFree()
    {
        static const std::size_t pretended = [] { const char *v = std::getenv("P3FES_HD_FREE_MB"); return v ? static_cast<std::size_t>(std::atoi(v)) << 20u : std::size_t{0}; }();
        const std::size_t free = vglMemFree(VGL_MEM_VRAM);
        if (free > vglMemTotal(VGL_MEM_VRAM))
            m_hdFreeKnown = false;
        if (m_hdFreeKnown && pretended == 0u)
            return free;
        const std::size_t all = pretended ? pretended : std::size_t{72u << 20u};
        return all > m_hdBytes ? all - m_hdBytes : 0u;
    }

    // A GL texture whose texels lie in memory of our own, so that another thread can fill it. The GL object keeps the 8x8 texels
    // it was made with (as p3fes_native_movie.cpp does for the frames of the movies).
    static GLuint makeHdObject(std::uint32_t width, std::uint32_t height, void *&pixels)
    {
        pixels = vglAlloc(width * height, VGL_MEM_VRAM);
        if (!pixels)
            return 0u;
        GLuint texture = 0u;
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        SceGxmTexture *const gxm = texture ? vglGetGxmTexture(GL_TEXTURE_2D) : nullptr;
        if (!gxm || sceGxmTextureInitSwizzled(gxm, pixels, SCE_GXM_TEXTURE_FORMAT_UBC3_ABGR, width, height, 0) < 0)
        {
            if (texture)
                glDeleteTextures(1, &texture);
            vglFree(pixels);
            pixels = nullptr;
            texture = 0u;
        }
        glBindTexture(GL_TEXTURE_2D, 0);
        return texture;
    }

    // A picture as numbers and 256 colours (TextureData::compact) in memory of our own.
    static GLuint makeCompact(const TextureData &source, void *&memory)
    {
        const std::size_t pixels = static_cast<std::size_t>(source.width) * source.height;
        for (const vglMemType type : {VGL_MEM_VRAM, VGL_MEM_RAM})
            if ((memory = vglAlloc(pixels + 1024u + SCE_GXM_PALETTE_ALIGNMENT, type)))
                break;
        if (!memory)
            return 0u;
        auto *const out = static_cast<std::uint8_t *>(memory);
        auto *const palette = reinterpret_cast<std::uint8_t *>((reinterpret_cast<std::uintptr_t>(out + pixels) + SCE_GXM_PALETTE_ALIGNMENT - 1u) & ~std::uintptr_t{SCE_GXM_PALETTE_ALIGNMENT - 1u});
        detail::swizzle8(source.numbers.data(), source.width, source.height, out);
        std::memcpy(palette, source.palette.data(), 1024u);
        GLuint texture = 0u;
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        SceGxmTexture *const gxm = texture ? vglGetGxmTexture(GL_TEXTURE_2D) : nullptr;
        if (!gxm || sceGxmTextureInitSwizzled(gxm, out, SCE_GXM_TEXTURE_FORMAT_P8_ABGR, source.width, source.height, 0) < 0 ||
            sceGxmTextureSetPalette(gxm, palette) < 0)
        {
            if (texture)
                glDeleteTextures(1, &texture);
            vglFree(memory);
            memory = nullptr;
            return 0u;
        }
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        return texture;
    }
    std::unordered_map<GLuint, void *> m_compactMemory;

    void dropHd(const std::string &key)
    {
        if (const auto found = m_hd.find(key); found != m_hd.end())
        {
            m_hdGone.push_back({std::move(found->second), m_frameNumber});
            m_hd.erase(found);
        }
        if (const auto found = m_hdSmall.find(key); found != m_hdSmall.end())
        {
            m_hdAtlas.release(found->second, m_frameNumber);
            m_hdSmall.erase(found);
        }
    }

    // Frees what no picture under way and no loader needs any more. When memory gets short, the picture that was not seen for the
    // longest time goes first.
    void tidyHd()
    {
        for (std::size_t i = 0; i < m_hdGone.size();)
        {
            HdGone &gone = m_hdGone[i];
            if (gone.frame + detail::AtlasAllocator::kReuseDelay > m_frameNumber ||
                gone.texture.memory->state.load(std::memory_order_acquire) == HdMemory::Writing)
            {
                ++i;
                continue;
            }
            glDeleteTextures(1, &gone.texture.texture);
            vglFree(gone.texture.memory->pixels);
            m_hdBytes -= gone.texture.bytes;
            gone = std::move(m_hdGone.back());
            m_hdGone.pop_back();
        }
        for (auto it = m_hd.begin(); it != m_hd.end();) // not in the pack
            if (it->second.memory->state.load(std::memory_order_acquire) == HdMemory::Failed)
            {
                m_hdGone.push_back({std::move(it->second), m_frameNumber});
                it = m_hd.erase(it);
            }
            else
                ++it;
        if (m_hd.empty() || m_frameNumber % 16u != 0u)
            return;
        const std::size_t free = hdFree();
        if (free >= kHdLeaveFree + (4u << 20u))
            return;
        auto oldest = m_hd.begin();
        for (auto it = m_hd.begin(); it != m_hd.end(); ++it)
            if (it->second.used < oldest->second.used)
                oldest = it;
        if (oldest->second.used + 60u < m_frameNumber || free < kHdLeaveFree / 2u) // the game itself needs it
        {
            ++m_hdEvictions;
            dropHd(std::string(oldest->first));
        }
    }

    void closeHd()
    {
        for (auto &[key, texture] : m_hd)
            m_hdGone.push_back({std::move(texture), 0u});
        m_hd.clear();
        m_hdSmall.clear();
        m_hdAtlas.clear();
        tidyHd();
        for (HdPage &page : m_hdPages)
        {
            glDeleteTextures(1, &page.texture);
            vglFree(page.pixels);
        }
        m_hdPages.clear();
    }

    // The HD texture for a screen draw, 0: none
    GLuint hdTextureFor(const std::string &key)
    {
        if (!m_hdForScreen || m_target || m_hd.empty())
            return 0u;
        const auto found = m_hd.find(key);
        if (found == m_hd.end() || found->second.memory->state.load(std::memory_order_acquire) != HdMemory::Written)
            return 0u;
        found->second.used = m_frameNumber;
        return found->second.texture;
    }

    void storeSmallTexture(const std::string &key, const TextureData &source)
    {
        if (!detail::screenAtlasEnabled() || !detail::AtlasAllocator::eligible(source.width, source.height))
            return;
        SmallTexture &small = m_smallTextures[key];
        small.width = source.width;
        small.height = source.height;
        small.rgba = source.rgba;
        // Already placed: the new pixels get a place of their own on first use. Pictures under way still sample the old one.
        m_atlas.release(small.slot, m_frameNumber);
        small.slot = {};
    }

    void dropSmallTexture(const std::string &key)
    {
        const auto found = m_smallTextures.find(key);
        if (found == m_smallTextures.end())
            return;
        m_atlas.release(found->second.slot, m_frameNumber);
        m_smallTextures.erase(found);
    }

    GLuint atlasPage(int page)
    {
        while (static_cast<int>(m_atlasPages.size()) <= page)
        {
            const std::vector<std::uint8_t> blank(static_cast<std::size_t>(detail::AtlasAllocator::kPageSize) *
                                                      detail::AtlasAllocator::kPageSize * 4u, 0u);
            GLuint texture = 0;
            glGenTextures(1, &texture);
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, detail::AtlasAllocator::kPageSize, detail::AtlasAllocator::kPageSize,
                         0, GL_RGBA, GL_UNSIGNED_BYTE, blank.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindTexture(GL_TEXTURE_2D, 0);
            m_atlasPages.push_back(texture);
        }
        return m_atlasPages[static_cast<std::size_t>(page)];
    }

    void writeAtlasSlot(const SmallTexture &small)
    {
        const std::uint64_t t0 = resourceDiagEnabled() ? diagNowUs() : 0u;
        detail::padAtlasPixels(small.rgba.data(), small.slot.w, small.slot.h, m_atlasScratch);
        glBindTexture(GL_TEXTURE_2D, atlasPage(small.slot.page));
        // vitaGL copies a whole texture (here a 1 MB page, read back from video memory) before it changes a part of one
        // that was drawn in the last frames. A menu line brings new letters with every button press. The slot is unused by
        // every picture under way (AtlasAllocator::kReuseDelay), so it is written in place. P3FES_ATLAS_IN_PLACE=0: copy.
        static const bool inPlace = [] { const char *v = std::getenv("P3FES_ATLAS_IN_PLACE"); return !(v && *v == '0'); }();
        if (inPlace)
            vglInPlaceTexSubImage(GL_TRUE);
        glTexSubImage2D(GL_TEXTURE_2D, 0, small.slot.x - 1, small.slot.y - 1, small.slot.w + 2, small.slot.h + 2,
                        GL_RGBA, GL_UNSIGNED_BYTE, m_atlasScratch.data());
        if (inPlace)
            vglInPlaceTexSubImage(GL_FALSE);
        glBindTexture(GL_TEXTURE_2D, 0);
        if (t0)
        {
            ++m_atlasWrites;
            m_atlasWriteUs += diagNowUs() - t0;
        }
    }

    // The atlas slot of a named texture, placed on first use; null when it has none (too big, atlas full, off).
    SmallTexture *atlasSlotFor(const std::string &key)
    {
        const auto found = m_smallTextures.find(key);
        if (found == m_smallTextures.end())
            return nullptr;
        SmallTexture &small = found->second;
        if (!small.slot.valid())
        {
            small.slot = m_atlas.allocate(static_cast<int>(small.width), static_cast<int>(small.height), m_frameNumber);
            if (!small.slot.valid())
                return nullptr;
            writeAtlasSlot(small);
        }
        return &small;
    }

    void submitScreenTriangles(const std::vector<ScreenVertex> &vertices, float sourceWidth, float sourceHeight,
                               std::string_view textureName, const ScreenDrawState &state)
    {
        const bool timing = resourceDiagEnabled();
        const std::uint64_t t0 = timing ? diagNowUs() : 0u;
        GLuint texture = 0u;
        SmallTexture *small = nullptr;
        const detail::AtlasSlot *hdSmall = nullptr;
        bool hd = false;
        if (!textureName.empty())
        {
            const std::string key = textureKey(textureName);
            // Whole-texture UVs only: a repeat or wrap the game asked for stays on the texture's own object.
            bool inside = true;
            for (const ScreenVertex &v : vertices)
                if (!(v.u >= -1e-4f && v.u <= 1.0001f && v.v >= -1e-4f && v.v <= 1.0001f))
                {
                    inside = false;
                    break;
                }
            if (inside && m_hdForScreen && !m_hdSmall.empty())
                if (const auto found = m_hdSmall.find(key); found != m_hdSmall.end())
                    hdSmall = &found->second;
            if (!hdSmall)
                texture = hdTextureFor(key);
            hd = hdSmall || texture;
            if (inside && !hd)
                small = atlasSlotFor(key);
            if (!small && !hd)
            {
                const auto found = m_textures.find(key);
                if (found != m_textures.end())
                    texture = found->second;
            }
        }
        // The texels of an HD picture are smaller than the screen's pixels: point sampling would drop some, and the filter does not
        // reach over the edge of a part of a sheet.
        const bool linear = hd || ((small != nullptr || texture != 0u) && wholeTextureLinear(vertices, state));
        const GLuint page = hdSmall ? m_hdPages[static_cast<std::size_t>(hdSmall->page)].texture : small ? atlasPage(small->slot.page) : texture;
        const std::uintptr_t id = static_cast<std::uintptr_t>(page);
        if (!m_batch.accepts(sourceWidth, sourceHeight, id, linear, m_screenPlacement, state, vertices.data(),
                             vertices.size()))
        {
            flushScreenBatch();
            m_batch.begin(sourceWidth, sourceHeight, id, linear, m_screenPlacement, state);
        }
        m_batch.added(vertices.data(), vertices.size());
        const std::size_t first = m_batch.vertices.size();
        m_batch.vertices.insert(m_batch.vertices.end(), vertices.begin(), vertices.end());
        ScreenVertex *added = m_batch.vertices.data() + first;
        if (small || hdSmall)
        {
            const detail::AtlasSlot &slot = hdSmall ? *hdSmall : small->slot;
            const float side = hdSmall ? static_cast<float>(kHdPageBlocks) : static_cast<float>(detail::AtlasAllocator::kPageSize);
            const float scaleU = static_cast<float>(slot.w) / side;
            const float scaleV = static_cast<float>(slot.h) / side;
            const float baseU = static_cast<float>(slot.x) / side;
            const float baseV = static_cast<float>(slot.y) / side;
            for (std::size_t i = 0; i < vertices.size(); ++i)
            {
                added[i].u = baseU + added[i].u * scaleU;
                added[i].v = baseV + added[i].v * scaleV;
            }
        }
        const float bias = screenZBias(added, vertices.size(), state);
        if (bias > 0.0f)
            for (std::size_t i = 0; i < vertices.size(); ++i)
                added[i].z += bias;
        if (timing)
        {
            m_screenTiming.submitUs += diagNowUs() - t0;
            ++m_screenTiming.submits;
        }
    }

    // ---- the haze at the edges of the screen, and glows (P3FES_VEILS=0 turns it off) --------------------------------------
    // The game draws such a sprite in two steps: its shape into the picture's alpha only, then a picture (mostly the screen
    // itself, a little moved) through that alpha. The train of May 9 has a hundred of them, each a quarter of the screen: two
    // hundred draws, and most of the GPU's time. Here one draw has both textures, with the shape as the alpha it blends
    // with, and the ones that follow each other go together. The colour is the same; the alpha left behind is the shape's,
    // which only a draw that has just written its own looks at.
    struct VeilVertex
    {
        float x, y, z, shapeU, shapeV, u, v;
        std::uint8_t color[4];
    };
    struct Veil
    {
        std::vector<ScreenVertex> shape; // a shape that waits for its picture
        std::string shapeName;
        ScreenDrawState shapeState;
        float shapeWidth = 0.0f, shapeHeight = 0.0f;
        ScreenPlacement shapePlacement = ScreenPlacement::Centre;
        std::vector<VeilVertex> vertices; // together so far, with:
        GLuint shapeTexture = 0, picture = 0;
        ScreenDrawState shapeUsed, state;
        float width = 0.0f, height = 0.0f;
        ScreenPlacement placement = ScreenPlacement::Centre;
        std::array<GLuint, 4> buffers{}; // in turn
        std::uint32_t next = 0;
    } m_veil;
    VeilProgram m_veilProgram;

    // True: taken. Everything else that draws or changes textures comes through flushScreenBatch() first.
    bool offerVeil(const std::vector<ScreenVertex> &vertices, float sourceWidth, float sourceHeight, std::string_view name, const ScreenDrawState &state)
    {
        if (!m_veilProgram.program)
            return false;
        const auto plain = [&](const ScreenDrawState &s) {
            return !name.empty() && !s.fog.enabled && !s.depthWrite && !s.destinationAlphaTest && s.linearFilter &&
                   (!s.depthTest || s.depthFunction == ScreenDepthFunction::Always) &&
                   (!s.alphaTest.enabled || s.alphaFailAction == ScreenAlphaFailAction::FramebufferOnly);
        };
        if (state.alphaOnlyWrite)
        {
            if (vertices.size() != 6u || !plain(state) || state.blend != ScreenBlend::Alpha || m_textures.find(textureKey(name)) == m_textures.end())
                return emptyVeil();
            // A shape whose picture was left out (beside the screen) is written over by the next one, or not looked at.
            if (!m_veil.shape.empty() && m_veil.vertices.empty())
                emptyVeil();
            if (m_veil.vertices.empty() && m_batch.active)
                flushBatchOnly(); // it comes before
            m_veil.shape = vertices;
            m_veil.shapeName = textureKey(name);
            m_veil.shapeState = state;
            m_veil.shapeWidth = sourceWidth;
            m_veil.shapeHeight = sourceHeight;
            m_veil.shapePlacement = m_screenPlacement;
            return true;
        }
        const std::vector<ScreenVertex> &shape = m_veil.shape;
        const bool pair = shape.size() == vertices.size() && plain(state) && sourceWidth == m_veil.shapeWidth && sourceHeight == m_veil.shapeHeight &&
            m_screenPlacement == m_veil.shapePlacement &&
            (state.blend == ScreenBlend::DestinationAlpha || state.blend == ScreenBlend::DestinationAlphaAdditive || state.blend == ScreenBlend::DestinationAlphaSubtractive) &&
            std::equal(shape.begin(), shape.end(), vertices.begin(), [](const ScreenVertex &a, const ScreenVertex &b) {
                return a.x == b.x && a.y == b.y && a.color[3] == b.color[3];
            });
        const auto picture = pair ? m_textures.find(textureKey(name)) : m_textures.end();
        const auto shapeTexture = pair ? m_textures.find(m_veil.shapeName) : m_textures.end();
        if (picture == m_textures.end() || shapeTexture == m_textures.end())
            return emptyVeil();
        if (!m_veil.vertices.empty() &&
            (m_veil.picture != picture->second || m_veil.shapeTexture != shapeTexture->second || m_veil.width != sourceWidth || m_veil.height != sourceHeight ||
             m_veil.placement != m_screenPlacement || !detail::sameScreenState(m_veil.state, state) || !detail::sameScreenState(m_veil.shapeUsed, m_veil.shapeState)))
            drawVeils();
        if (m_veil.vertices.empty())
        {
            m_veil.picture = picture->second;
            m_veil.shapeTexture = shapeTexture->second;
            m_veil.state = state;
            m_veil.shapeUsed = m_veil.shapeState;
            m_veil.width = sourceWidth;
            m_veil.height = sourceHeight;
            m_veil.placement = m_screenPlacement;
        }
        for (std::size_t i = 0; i < vertices.size(); ++i)
        {
            const ScreenVertex &a = shape[i], &b = vertices[i];
            m_veil.vertices.push_back({b.x, b.y, b.z, a.u, a.v, b.u, b.v, {b.color[0], b.color[1], b.color[2], a.color[3]}});
        }
        m_veil.shape.clear();
        return true;
    }

    // What has been taken goes to the GPU. Always false, for offerVeil.
    bool emptyVeil()
    {
        drawVeils();
        if (m_veil.shape.empty())
            return false;
        const std::vector<ScreenVertex> shape = std::move(m_veil.shape);
        m_veil.shape.clear();
        // Also the last one of a row: a plain colour can follow through it (the flash of a hit), which without the shape is a big square.
        const ScreenPlacement saved = m_screenPlacement;
        m_screenPlacement = m_veil.shapePlacement;
        drawScreenPrimitive(shape, m_veil.shapeWidth, m_veil.shapeHeight, m_veil.shapeName, m_veil.shapeState, GL_TRIANGLES);
        m_screenPlacement = saved;
        return false;
    }

    void drawVeils()
    {
        if (m_veil.vertices.empty())
            return;
        const std::uint64_t t0 = resourceDiagEnabled() ? diagNowUs() : 0u;
        const ScreenPlacement saved = m_screenPlacement;
        m_screenPlacement = m_veil.placement;
        const FitViewport viewport = screenViewport(m_veil.width, m_veil.height,
            FitViewport{0, 0, std::max(GetScreenWidth(), 1), std::max(GetScreenHeight(), 1)}, fitViewport);
        float left = 0.0f, right = m_veil.width;
        if (m_widescreen == 2 && m_screenPlacement == ScreenPlacement::Wide)
        {
            const float span = static_cast<float>(viewport.width) * m_veil.width /
                               static_cast<float>(std::max(fitViewport(m_veil.width, m_veil.height).width, 1));
            left = (m_veil.width - span) * 0.5f;
            right = left + span;
        }
        m_screenPlacement = saved;
        glDisable(GL_SCISSOR_TEST);
        glViewport(viewport.x, viewport.y, viewport.width, viewport.height);
        glDisable(GL_ALPHA_TEST);
        glDisable(GL_FOG);
        glDisable(GL_CULL_FACE);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendEquationSeparate(m_veil.state.blend == ScreenBlend::DestinationAlphaSubtractive ? GL_FUNC_REVERSE_SUBTRACT : GL_FUNC_ADD, GL_FUNC_ADD);
        glBlendFuncSeparate(GL_SRC_ALPHA, m_veil.state.blend == ScreenBlend::DestinationAlpha ? GL_ONE_MINUS_SRC_ALPHA : GL_ONE, GL_ONE, GL_ZERO);
        glDisableClientState(GL_VERTEX_ARRAY);
        glDisableClientState(GL_COLOR_ARRAY);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        const auto bind = [](GLenum unit, GLuint texture, const ScreenDrawState &state) {
            glActiveTexture(unit);
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, state.clampU ? GL_CLAMP_TO_EDGE : GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, state.clampV ? GL_CLAMP_TO_EDGE : GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        };
        bind(GL_TEXTURE1, m_veil.picture, m_veil.state);
        bind(GL_TEXTURE0, m_veil.shapeTexture, m_veil.shapeUsed);
        glUseProgram(m_veilProgram.program);
        const GLfloat place[4]{2.0f / (right - left), -1.0f - 2.0f * left / (right - left), -2.0f / m_veil.height, 1.0f};
        glUniform4fv(m_veilProgram.place, 1, place);
        glUniform1i(m_veilProgram.shape, 0);
        glUniform1i(m_veilProgram.picture, 1);
        GLuint &buffer = m_veil.buffers[m_veil.next++ % m_veil.buffers.size()];
        if (!buffer)
            glGenBuffers(1, &buffer);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizei>(m_veil.vertices.size() * sizeof(VeilVertex)), m_veil.vertices.data(), GL_STREAM_DRAW);
        for (GLuint attribute = 0; attribute < 4u; ++attribute)
            glEnableVertexAttribArray(attribute);
        const auto at = [](std::size_t offset) { return reinterpret_cast<const void *>(offset); };
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(VeilVertex), at(offsetof(VeilVertex, x)));
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(VeilVertex), at(offsetof(VeilVertex, shapeU)));
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(VeilVertex), at(offsetof(VeilVertex, u)));
        glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(VeilVertex), at(offsetof(VeilVertex, color)));
        glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(m_veil.vertices.size()));
        glUseProgram(0);
        for (GLuint attribute = 0; attribute < 4u; ++attribute)
            glDisableVertexAttribArray(attribute);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, 0);
        // the renderer's normal state, as drawScreenPrimitive leaves it
        glDisable(GL_TEXTURE_2D);
        glShadeModel(GL_SMOOTH);
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_LEQUAL);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ZERO);
        m_in3D = false;
        ++m_veilDraws;
        m_veilSprites += static_cast<std::uint32_t>(m_veil.vertices.size() / 6u);
        if (t0)
            m_veilUs += diagNowUs() - t0;
        m_veil.vertices.clear();
    }
    std::uint32_t m_veilDraws = 0, m_veilSprites = 0; // since the last report
    std::uint64_t m_veilUs = 0;

    void flushScreenBatch()
    {
        emptyVeil();
        flushBatchOnly();
    }
    void flushBatchOnly()
    {
        leaveMesh();
        if (!m_batch.active)
            return;
        m_batch.active = false;
        if (m_batch.vertices.empty())
            return;
        const ScreenPlacement saved = m_screenPlacement;
        m_screenPlacement = m_batch.placement;
        drawScreenPrimitive(m_batch.vertices, m_batch.sourceWidth, m_batch.sourceHeight, std::string_view{}, m_batch.state,
                            GL_TRIANGLES, static_cast<long>(m_batch.texture), m_batch.linear ? 1 : 0, true);
        m_screenPlacement = saved;
        m_batch.vertices.clear();
    }

    // forcedTexture >= 0: the GL texture to sample (0: none) instead of the one named; forcedLinear >= 0 its
    // filter; zBiased: the vertices already carry their GEQUAL Z bias (batched draws).
    void drawScreenPrimitive(const std::vector<ScreenVertex> &vertices,
                             float sourceWidth, float sourceHeight,
                             std::string_view textureName,
                             const ScreenDrawState &state, GLenum primitive,
                             long forcedTexture = -1, int forcedLinear = -1, bool zBiased = false)
    {
        if (vertices.empty() || sourceWidth <= 0.0f || sourceHeight <= 0.0f)
            return;
        const bool timing = resourceDiagEnabled() && !m_target;
        std::uint64_t timingMark = timing ? diagNowUs() : 0u;
        const auto lap = [&](int phase) {
            if (!timing) return;
            const std::uint64_t now = diagNowUs();
            m_screenTiming.us[phase] += now - timingMark;
            timingMark = now;
        };
        // Inside a render-target pass the source space is the target itself, drawn upside down like
        // the world draws of the pass.
        const FitViewport viewport = m_target ? worldViewport()
            : screenViewport(sourceWidth, sourceHeight,
                             FitViewport{0, 0, std::max(GetScreenWidth(), 1), std::max(GetScreenHeight(), 1)}, fitViewport);
        glDisable(GL_SCISSOR_TEST);
        glViewport(viewport.x, viewport.y, viewport.width, viewport.height);

        applyAlphaTest(state.alphaTest);
        applyFog(state.fog);
        applyShadeMode(state.gouraudShading);
        // FBMSK = 0x00FFFFFF: alpha-only write (see ScreenDrawState::alphaOnlyWrite). One state call per draw, as before.
        if (state.alphaOnlyWrite)
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
        else
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        if (state.depthTest)
            glEnable(GL_DEPTH_TEST);
        else
            glDisable(GL_DEPTH_TEST);
        glDepthMask(state.depthWrite ? GL_TRUE : GL_FALSE);
        switch (state.depthFunction)
        {
        case ScreenDepthFunction::Never: glDepthFunc(GL_NEVER); break;
        case ScreenDepthFunction::GreaterEqual: glDepthFunc(GL_LEQUAL); break;
        case ScreenDepthFunction::Greater: glDepthFunc(GL_LESS); break;
        case ScreenDepthFunction::Always:
        default: glDepthFunc(GL_ALWAYS); break;
        }
        glDisable(GL_CULL_FACE);
        lap(0);
        GLuint texture = 0u;
        if (forcedTexture >= 0)
            texture = static_cast<GLuint>(forcedTexture);
        else if (!textureName.empty() && (texture = hdTextureFor(textureKey(textureName))) != 0u)
            forcedLinear = 1;
        else if (!textureName.empty())
        {
            const auto found = m_textures.find(textureKey(textureName));
            if (found != m_textures.end())
                texture = found->second;
        }
        if (texture)
        {
            glEnable(GL_TEXTURE_2D);
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, state.clampU ? GL_CLAMP_TO_EDGE : GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, state.clampV ? GL_CLAMP_TO_EDGE : GL_REPEAT);
            // The game draws its 512x512 dialogue portraits texel-for-pixel with point sampling.
            // The host scales the 448-line picture to 544 lines (x1.214), where point sampling
            // repeats every fifth texel or so and the portrait looks stepped. A draw that shows a
            // whole texture (UV 0..1, so no neighbouring atlas cell can bleed in) is filtered.
            bool linear = forcedLinear >= 0 ? forcedLinear != 0 : wholeTextureLinear(vertices, state);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
        }
        else
            glDisable(GL_TEXTURE_2D);
        lap(1);
        switch (state.blend)
        {
        case ScreenBlend::Opaque:
            glDisable(GL_BLEND);
            break;
        case ScreenBlend::Additive:
            glEnable(GL_BLEND);
            glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ONE, GL_ZERO);
            break;
        case ScreenBlend::Subtractive:
            glEnable(GL_BLEND);
            glBlendEquationSeparate(GL_FUNC_REVERSE_SUBTRACT, GL_FUNC_ADD);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ONE, GL_ZERO);
            break;
        case ScreenBlend::DestinationOnly:
            glEnable(GL_BLEND);
            glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
            glBlendFuncSeparate(GL_ZERO, GL_ONE, GL_ONE, GL_ZERO);
            break;
        case ScreenBlend::DestinationAlphaAdditive:
            glEnable(GL_BLEND);
            glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
            glBlendFuncSeparate(GL_DST_ALPHA, GL_ONE, GL_ONE, GL_ZERO);
            break;
        case ScreenBlend::DestinationAlphaSubtractive:
            glEnable(GL_BLEND);
            glBlendEquationSeparate(GL_FUNC_REVERSE_SUBTRACT, GL_FUNC_ADD);
            glBlendFuncSeparate(GL_DST_ALPHA, GL_ONE, GL_ONE, GL_ZERO);
            break;
        case ScreenBlend::DestinationAlpha:
            glEnable(GL_BLEND);
            glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
            glBlendFuncSeparate(GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA, GL_ONE, GL_ZERO);
            break;
        default:
            glEnable(GL_BLEND);
            glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA,
                                state.destinationAlphaTest ? GL_DST_ALPHA : GL_ONE, GL_ZERO);
            break;
        }
        lap(2);
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        // Wide placement: the source area keeps its centred 4:3 position and scale, the rest of the framebuffer
        // shows the source plane beyond x = 0 / x = sourceWidth.
        float orthoLeft = 0.0f, orthoRight = sourceWidth;
        if (!m_target && m_widescreen == 2 && m_screenPlacement == ScreenPlacement::Wide)
        {
            const float span = static_cast<float>(viewport.width) * sourceWidth /
                               static_cast<float>(std::max(fitViewport(sourceWidth, sourceHeight).width, 1));
            orthoLeft = (sourceWidth - span) * 0.5f;
            orthoRight = orthoLeft + span;
        }
        if (m_target && targetFlipEnabled())
            glOrthof(0.0f, sourceWidth, 0.0f, sourceHeight, -1.0f, 0.0f);
        else
            glOrthof(orthoLeft, orthoRight, sourceHeight, 0.0f, -1.0f, 0.0f);
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        // The GS passes a GEQUAL depth test on exactly equal Z, and the game relies on it: HUD text
        // is drawn at the same Z as the panel under it. The Vita's GPU does not give two different
        // triangles bit-identical depth for the same Z (desktop GPUs and Vita3K do), which cut
        // glyphs out. So the n-th GEQUAL draw of a frame at a given Z is moved n steps nearer: a
        // step is a few float ulps of Z, and the game's Z layers are thousands of steps apart.
        // P3FES_SCREEN_Z_BIAS=0 disables it.
        if (!zBiased)
        {
            const float bias = screenZBias(vertices.data(), vertices.size(), state);
            if (bias > 0.0f)
                glTranslatef(0.0f, 0.0f, bias);
        }
        lap(3);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_COLOR_ARRAY);
        if (texture)
        {
            glEnableClientState(GL_TEXTURE_COORD_ARRAY);
            glTexCoordPointer(2, GL_FLOAT, sizeof(ScreenVertex), &vertices[0].u);
        }
        else
            glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glVertexPointer(3, GL_FLOAT, sizeof(ScreenVertex), &vertices[0].x);
        glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(ScreenVertex), vertices[0].color.data());
        lap(4);
        const auto drawVertices = [&] {
            glDrawArrays(primitive, 0, static_cast<GLsizei>(vertices.size()));
            if (timing) ++m_screenTiming.glDraws;
#if defined(PS2X_P3FES_FRAME_TRACE)
            p3fes_frame_trace::gpuPass(static_cast<uint32_t>(primitive),
                static_cast<uint32_t>(vertices.size()),
                static_cast<uint32_t>(vertices.size() * sizeof(ScreenVertex)));
#endif
        };
        const bool alphaFailPass = state.alphaTest.enabled &&
                                   state.alphaFailAction != ScreenAlphaFailAction::Keep;
        if (state.alphaFailAction == ScreenAlphaFailAction::FramebufferOnly &&
            (!state.depthWrite || !state.depthTest))
        {
            // With no observable depth side effect, both alpha outcomes write
            // the same framebuffer result; one draw without alpha test is exact.
            glDisable(GL_ALPHA_TEST);
            drawVertices();
        }
        else
        {
            drawVertices();
            if (alphaFailPass && complementGsAlphaFunction(state.alphaTest.function) != 0u &&
                (state.alphaFailAction != ScreenAlphaFailAction::DepthOnly || state.depthWrite))
            {
                AlphaTestState failedAlpha = state.alphaTest;
                failedAlpha.function = complementGsAlphaFunction(state.alphaTest.function);
                applyAlphaTest(failedAlpha);
                switch (state.alphaFailAction)
                {
                case ScreenAlphaFailAction::FramebufferOnly:
                    glDepthMask(GL_FALSE);
                    break;
                case ScreenAlphaFailAction::DepthOnly:
                    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
                    glDepthMask(GL_TRUE);
                    break;
                case ScreenAlphaFailAction::RgbOnly:
                    glColorMask(!state.alphaOnlyWrite, !state.alphaOnlyWrite, !state.alphaOnlyWrite, GL_FALSE);
                    glDepthMask(GL_FALSE);
                    break;
                case ScreenAlphaFailAction::Keep:
                default:
                    break;
                }
                drawVertices();
            }
        }
        lap(5);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glDisableClientState(GL_COLOR_ARRAY);
        glDisableClientState(GL_VERTEX_ARRAY);
        glBindTexture(GL_TEXTURE_2D, 0);
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_ALPHA_TEST);
        glDisable(GL_FOG);
        glShadeModel(GL_SMOOTH);
        // Leave the shared context in the renderer's normal 3D state. Each
        // subsequent screen primitive applies its own depth state above.
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_LEQUAL);
        glEnable(GL_BLEND);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ZERO);
        m_in3D = false;
        lap(6);
        if (timing)
        {
            ++m_screenTiming.draws;
            m_screenTiming.vertices += static_cast<std::uint32_t>(vertices.size());
        }
    }
    void removeTextureLocked(std::string_view name)
    {
        leaveMesh();
        flushScreenBatch();
        const std::string key = textureKey(name);
        dropSmallTexture(key);
        dropHd(key);
        auto found = m_textures.find(key);
        if (found == m_textures.end())
            return;
        const auto target = m_targets.find(key);
        if (target != m_targets.end())
        {
            if (m_target == &target->second)
            {
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                glFrontFace(GL_CCW);
                m_target = nullptr;
                ps2xVitaGlMutex().unlock();
            }
            // Portraits of speakers come and go. Making and deleting their targets costs a wait for the GPU each time, so a few
            // are kept for the next one of the same size.
            if (target->second.framebuffer && found->second && m_spareTargets.size() < kSpareTargets)
            {
                m_spareTargets.push_back({target->second, found->second});
                m_targets.erase(target);
                m_textures.erase(found);
                m_textureSizes.erase(key);
                return;
            }
            const GLuint framebuffer = target->second.framebuffer;
            m_targets.erase(target);
            deleteLater(framebuffer, found->second, key);
        }
        else
            deleteLater(0u, found->second, key);
        m_textures.erase(found);
        m_textureSizes.erase(key);
    }

    // A picture under way may still use a texture that goes away. Waiting for it here (glFinish) took 20 to 24 ms, and every old
    // letter of a talk is such a texture: two or three late pictures for each sentence. They go a few pictures later instead.
    void deleteLater(GLuint framebuffer, GLuint texture, const std::string &key)
    {
        if (framebuffer == 0u && texture == 0u)
            return;
        const auto size = m_textureSizes.find(key);
        const std::size_t bytes = size != m_textureSizes.end() ? std::size_t{size->second[0]} * size->second[1] * 4u : 0u;
        m_gone.push_back({framebuffer, texture, bytes, m_frameNumber});
        m_goneBytes += bytes;
        if (m_goneBytes > kGoneMost) // a room that is left: the next one needs the memory
        {
            glFinish();
            deleteGone(true);
        }
    }
    void deleteGone(bool all)
    {
        std::size_t kept = 0u;
        for (const Gone &gone : m_gone)
        {
            if (!all && gone.frame + detail::AtlasAllocator::kReuseDelay > m_frameNumber)
            {
                m_gone[kept++] = gone;
                continue;
            }
            if (gone.framebuffer)
                glDeleteFramebuffers(1, &gone.framebuffer);
            if (gone.texture)
            {
                glDeleteTextures(1, &gone.texture);
                m_solidTextures.erase(gone.texture);
                m_swizzledTextures.erase(gone.texture);
                if (const auto own = m_compactMemory.find(gone.texture); own != m_compactMemory.end())
                {
                    vglFree(own->second);
                    m_compactMemory.erase(own);
                }
            }
            m_goneBytes -= gone.bytes;
        }
        m_gone.resize(kept);
    }
    struct Gone
    {
        GLuint framebuffer, texture;
        std::size_t bytes;
        std::uint64_t frame;
    };
    static constexpr std::size_t kGoneMost = 8u << 20u;
    std::vector<Gone> m_gone; // deleted by the game, perhaps still in a picture under way
    std::size_t m_goneBytes = 0u;

    void removeMeshLocked(MeshId id)
    {
        leaveMesh();
        auto found = m_meshes.find(id);
        if (found == m_meshes.end())
            return;
        deleteParts(found->second);
        m_meshes.erase(found);
    }

    bool m_open = false;
    bool m_ownsWindow = false;
    bool m_in3D = false;
    bool m_gpuSkinEnabled = false;
    std::uint32_t m_instanceFrame = 0; // counts beginFrame calls, for DrawPart::Instance::usedFrame
    SkinProgram m_skinProgram{}, m_skinSolidProgram{};
    std::uint64_t m_gpuSkinReportFrames = 0;
    // Time inside drawScreenPrimitive by phase (P3FES_RESOURCE_DIAG), microseconds since the last report.
    struct ScreenTiming
    {
        std::uint64_t us[7] = {};
        std::uint32_t draws = 0, glDraws = 0, vertices = 0;
        std::uint64_t submitUs = 0;
        std::uint32_t submits = 0;
    };
    ScreenTiming m_screenTiming;
    struct MeshTiming
    {
        std::uint64_t us = 0, regenUs = 0, computeUs = 0;
        std::uint32_t calls = 0, regenVerts = 0, regenSkinnedParts = 0, regenStaticParts = 0;
        std::uint32_t regenSkinnedVerts = 0, regenStaticVerts = 0;
        std::uint32_t reusedParts[2] = {0, 0};
        std::uint64_t hotUs = 0;
        std::uint32_t hotVerts = 0;
        // P3FES_MESH_VERIFY: fast kernel against the scalar reference, per vertex.
        std::uint64_t verifyVerts = 0, verifyColorOff1 = 0, verifyColorBad = 0, verifyUvBad = 0, verifyPosBad = 0;
        float verifyPosMax = 0.0f;
        std::uint32_t reasons[2][512] = {};   // [skinned][mismatch bits]: how often each reason set came up
        // P3FES_MESH_PHASES=1: time by phase of drawMeshImpl (see PhaseClock), parts drawn by path, GL draw calls.
        std::uint64_t phaseUs[8] = {};
        std::uint32_t partsStatic = 0, partsGpuSkin = 0, glDraws = 0, mergedParts = 0, mergedVerts = 0, mergeBatches = 0;
    };
    MeshTiming m_meshTiming, m_meshTimingTarget; // display frame / render-target passes
    static std::uint64_t diagNowUs()
    {
#if defined(__vita__)
        return sceKernelGetProcessTimeWide();
#else
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
    }
    // ---- GL state shadow of the mesh path (P3FES_MESH_GLCACHE / P3FES_MESH_MERGE) ---------------------------------
    // A run starts at the first mesh draw after any other renderer work and ends in leaveMesh(), which every other
    // entry point reaches through flushScreenBatch() (or calls directly). Inside a run only the mesh path touches GL, so
    // the shadow below is exact; it starts at the baseline state that the old per-draw epilogue used to restore.
    static constexpr GLuint kUnknownBuffer = 0xFFFFFFFFu, kClientMemory = 0xFFFFFFFEu;
    struct GlShadow
    {
        bool on = false, inRun = false, skinTouched = false;
        std::int8_t depthTest = 1, depthMask = 1, cullOn = 0, blendOn = 1, alphaOn = 0, fogOn = 0, tex2d = 0, smooth = 1;
        std::int8_t vtxArr = 0, colArr = 0, texArr = 0;
        std::int8_t eqSub = 0;       // blend equation: 0 ADD, 1 REVERSE_SUBTRACT, -1 unknown
        bool funcSeparate = false;   // alpha factors are (ONE, ZERO), set by a subtract draw
        GLenum cullFace = GL_BACK;
        GLenum funcSrc = GL_SRC_ALPHA, funcDst = GL_ONE_MINUS_SRC_ALPHA; // 0 = unknown
        int alphaFunc = -1, alphaRef = -1;
        FogState fog;
        bool fogKnown = false;
        GLuint arrayBuf = 0, elemBuf = 0, boundTex = kUnknownBuffer, ptrBuf = kUnknownBuffer, texPtrBuf = kUnknownBuffer;
        // everything back to what leaveMesh() restores
        void baseline()
        {
            depthTest = depthMask = blendOn = smooth = 1;
            cullOn = alphaOn = fogOn = tex2d = vtxArr = colArr = texArr = 0;
            eqSub = 0; funcSeparate = false;
            funcSrc = GL_SRC_ALPHA; funcDst = GL_ONE_MINUS_SRC_ALPHA;
            arrayBuf = elemBuf = 0;
            cullFace = GL_BACK;
            skinTouched = false;
            // ids can be reused and vitaGL keeps a buffer pointer in each array pointer: re-issue them in every run
            boundTex = ptrBuf = texPtrBuf = kUnknownBuffer;
        }
        // something outside the tracked calls changed GL state: forget all of it
        void unknown()
        {
            depthTest = depthMask = cullOn = blendOn = alphaOn = fogOn = tex2d = smooth = vtxArr = colArr = texArr = -1;
            eqSub = -1; funcSeparate = true; funcSrc = funcDst = 0; cullFace = 0;
            alphaFunc = alphaRef = -1; fogKnown = false;
            arrayBuf = elemBuf = boundTex = ptrBuf = texPtrBuf = kUnknownBuffer;
        }
    };
    GlShadow m_gl;
    std::unordered_map<GLuint, std::array<GLenum, 3>> m_samplerCache; // texture -> wrapS, wrapT, linear; valid inside a run only

    void glsCap(std::int8_t &shadow, GLenum cap, bool on)
    {
        if (m_gl.on && shadow == static_cast<std::int8_t>(on))
            return;
        if (on) glEnable(cap); else glDisable(cap);
        shadow = static_cast<std::int8_t>(on);
    }
    void glsDepthMask(bool on)
    {
        if (m_gl.on && m_gl.depthMask == static_cast<std::int8_t>(on))
            return;
        glDepthMask(on ? GL_TRUE : GL_FALSE);
        m_gl.depthMask = static_cast<std::int8_t>(on);
    }
    void glsClient(std::int8_t &shadow, GLenum array, bool on)
    {
        if (m_gl.on && shadow == static_cast<std::int8_t>(on))
            return;
        if (on) glEnableClientState(array); else glDisableClientState(array);
        shadow = static_cast<std::int8_t>(on);
    }
    void glsAlpha(const AlphaTestState &alpha)
    {
        if (!alpha.enabled)
        {
            glsCap(m_gl.alphaOn, GL_ALPHA_TEST, false);
            return;
        }
        glsCap(m_gl.alphaOn, GL_ALPHA_TEST, true);
        const int function = alpha.function & 7u; // bit 3 is the FB_ONLY marker, not part of the test
        if (!m_gl.on || m_gl.alphaFunc != function || m_gl.alphaRef != alpha.reference)
        {
            glAlphaFunc(gsAlphaFunc(alpha.function), alpha.reference / 255.0f);
            m_gl.alphaFunc = function;
            m_gl.alphaRef = alpha.reference;
        }
    }
    void glsFog(const FogState &fog)
    {
        if (!fog.enabled)
        {
            glsCap(m_gl.fogOn, GL_FOG, false);
            return;
        }
        glsCap(m_gl.fogOn, GL_FOG, true);
        if (!m_gl.on || !m_gl.fogKnown || m_gl.fog.start != fog.start || m_gl.fog.end != fog.end ||
            m_gl.fog.color != fog.color)
        {
            const GLfloat color[4]{fog.color[0] / 255.0f, fog.color[1] / 255.0f, fog.color[2] / 255.0f, 1.0f};
            glFogi(GL_FOG_MODE, GL_LINEAR);
            glFogf(GL_FOG_START, fog.start);
            glFogf(GL_FOG_END, fog.end);
            glFogfv(GL_FOG_COLOR, color);
            m_gl.fog = fog;
            m_gl.fogKnown = true;
        }
    }
    void glsShade(bool gouraud)
    {
        if (m_gl.on && m_gl.smooth == static_cast<std::int8_t>(gouraud))
            return;
        glShadeModel(gouraud ? GL_SMOOTH : GL_FLAT);
        m_gl.smooth = static_cast<std::int8_t>(gouraud);
    }
    void glsCull(MeshDrawState::CullMode mode)
    {
        if (mode == MeshDrawState::CullMode::None)
        {
            glsCap(m_gl.cullOn, GL_CULL_FACE, false);
            return;
        }
        const GLenum face = mode == MeshDrawState::CullMode::Back ? GL_BACK : GL_FRONT;
        glsCap(m_gl.cullOn, GL_CULL_FACE, true);
        if (!m_gl.on || m_gl.cullFace != face)
        {
            glCullFace(face);
            m_gl.cullFace = face;
        }
    }
    // Blend state of one part: `enabled` false leaves blending off; `subtract` is the reverse-subtract mode.
    void glsBlend(bool enabled, bool subtract, GLenum src, GLenum dst)
    {
        if (!subtract)
        {
            if (!m_gl.on || m_gl.eqSub != 0)
            {
                glBlendEquation(GL_FUNC_ADD);
                m_gl.eqSub = 0;
            }
            if (!enabled)
            {
                glsCap(m_gl.blendOn, GL_BLEND, false);
                return;
            }
            glsCap(m_gl.blendOn, GL_BLEND, true);
            if (!m_gl.on || m_gl.funcSeparate || m_gl.funcSrc != src || m_gl.funcDst != dst)
            {
                glBlendFunc(src, dst);
                m_gl.funcSrc = src;
                m_gl.funcDst = dst;
                m_gl.funcSeparate = false;
            }
            return;
        }
        glsCap(m_gl.blendOn, GL_BLEND, true);
        if (!m_gl.on || m_gl.eqSub != 1 || !m_gl.funcSeparate || m_gl.funcSrc != src || m_gl.funcDst != dst)
        {
            glBlendEquationSeparate(GL_FUNC_REVERSE_SUBTRACT, GL_FUNC_ADD);
            glBlendFuncSeparate(src, dst, GL_ONE, GL_ZERO);
            m_gl.eqSub = 1;
            m_gl.funcSeparate = true;
            m_gl.funcSrc = src;
            m_gl.funcDst = dst;
        }
    }
    void glsBindArray(GLuint buffer)
    {
        if (m_gl.on && m_gl.arrayBuf == buffer)
            return;
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        m_gl.arrayBuf = buffer;
    }
    void glsBindElements(GLuint buffer)
    {
        if (m_gl.on && m_gl.elemBuf == buffer)
            return;
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer);
        m_gl.elemBuf = buffer;
    }
    // Texture of a part (0: none): enable + bind + sampler + the texture coordinate array. The pointer call for the
    // coordinates is left to the caller (it depends on the bound buffer).
    void glsTexture(GLuint texture, const ResolvedSampler &sampler)
    {
        if (!texture)
        {
            glsClient(m_gl.texArr, GL_TEXTURE_COORD_ARRAY, false);
            glsCap(m_gl.tex2d, GL_TEXTURE_2D, false);
            return;
        }
        glsCap(m_gl.tex2d, GL_TEXTURE_2D, true);
        if (!m_gl.on || m_gl.boundTex != texture)
        {
            glBindTexture(GL_TEXTURE_2D, texture);
            m_gl.boundTex = texture;
        }
        const std::array<GLenum, 3> wanted{sampler.wrapS, sampler.wrapT, sampler.linear ? 1u : 0u};
        bool same = false;
        if (m_gl.on)
        {
            const auto found = m_samplerCache.find(texture);
            same = found != m_samplerCache.end() && found->second == wanted;
        }
        if (!same)
        {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, sampler.wrapS);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, sampler.wrapT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, sampler.linear ? GL_LINEAR : GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, sampler.linear ? GL_LINEAR : GL_NEAREST);
            if (m_gl.on)
                m_samplerCache[texture] = wanted;
        }
        glsClient(m_gl.texArr, GL_TEXTURE_COORD_ARRAY, true);
    }
    // Vertex / colour (and, when textured, coordinate) pointers into the bound array buffer, laid out as GpuVertex.
    void glsPointers(GLuint buffer, bool textured)
    {
        if (!m_gl.on || m_gl.ptrBuf != buffer)
        {
            glVertexPointer(3, GL_FLOAT, sizeof(GpuVertex), reinterpret_cast<const void *>(offsetof(GpuVertex, position)));
            glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(GpuVertex), reinterpret_cast<const void *>(offsetof(GpuVertex, color)));
            m_gl.ptrBuf = buffer;
        }
        if (textured && (!m_gl.on || m_gl.texPtrBuf != buffer))
        {
            glTexCoordPointer(2, GL_FLOAT, sizeof(GpuVertex), reinterpret_cast<const void *>(offsetof(GpuVertex, uv)));
            m_gl.texPtrBuf = buffer;
        }
    }

    // Puts the baseline state back and draws any pending merged batch. A no-op outside a run.
    void leaveMesh()
    {
        flushRigid();
        if (!m_gl.inRun)
            return;
        flushMerge(nullptr);
        glsClient(m_gl.vtxArr, GL_VERTEX_ARRAY, false);
        glsClient(m_gl.colArr, GL_COLOR_ARRAY, false);
        glsClient(m_gl.texArr, GL_TEXTURE_COORD_ARRAY, false);
        glColor4ub(255u, 255u, 255u, 255u);
        glsBindElements(0);
        glsBindArray(0);
        glsCap(m_gl.tex2d, GL_TEXTURE_2D, false);
        if (m_gl.skinTouched)
        {
            glUseProgram(0);
            for (GLuint attribute = 0; attribute < 6u; ++attribute)
                glDisableVertexAttribArray(attribute);
        }
        glsCap(m_gl.alphaOn, GL_ALPHA_TEST, false);
        glsCap(m_gl.fogOn, GL_FOG, false);
        glsShade(true);
        glsCap(m_gl.depthTest, GL_DEPTH_TEST, true);
        glsDepthMask(true);
        glsBlend(true, false, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glsCap(m_gl.cullOn, GL_CULL_FACE, false);
        m_gl.inRun = false;
        m_samplerCache.clear();
    }

    // ---- merged draws of small unskinned parts (P3FES_MESH_MERGE) ---------------------------------------------------
    struct MergeSig
    {
        AlphaTestState alpha;
        FogState fog;
        bool gouraud = true, depthTest = true, depthWrite = true;
        MeshDrawState::CullMode cull = MeshDrawState::CullMode::None;
        bool blendEnabled = true, subtract = false;
        GLenum src = GL_SRC_ALPHA, dst = GL_ONE_MINUS_SRC_ALPHA;
        GLuint texture = 0;
        ResolvedSampler sampler;
        bool same(const MergeSig &o) const
        {
            if (alpha.enabled != o.alpha.enabled || (alpha.enabled && (alpha.function != o.alpha.function || alpha.reference != o.alpha.reference)))
                return false;
            if (fog.enabled != o.fog.enabled || (fog.enabled && (fog.start != o.fog.start || fog.end != o.fog.end || fog.color != o.fog.color)))
                return false;
            if (gouraud != o.gouraud || depthTest != o.depthTest || depthWrite != o.depthWrite || cull != o.cull ||
                blendEnabled != o.blendEnabled || texture != o.texture)
                return false;
            if (blendEnabled && (subtract != o.subtract || src != o.src || dst != o.dst))
                return false;
            return !texture || sampler == o.sampler;
        }
    };
    struct MergeBatch
    {
        bool enabled = false;
        MergeSig sig;
        std::vector<GpuVertex> verts;
        std::vector<std::uint16_t> indices;
        std::uint32_t parts = 0;
    };
    MergeBatch m_merge;

    // Adds the part to the pending batch (drawing the batch first when the state differs). False: the part is not
    // eligible and nothing was changed. `model` is the matrix currently pushed by drawMeshImpl.
    bool tryMergePart(DrawPart &part, const Matrix4 &model, const MeshDrawState &state)
    {
        const std::size_t count = part.sourceVertices.size();
        if (count > meshMergeMaxVerts() || !meshFastRegenEnabled())
            return false;
        MergeSig sig;
        detail::RegenContext context;
        if (!mergeInputs(part, model, state, sig, context))
            return false;
        if (m_merge.parts &&
            (!sig.same(m_merge.sig) || m_merge.verts.size() + count > 65535u))
            flushMerge(&model);
        if (!m_merge.parts)
            m_merge.sig = sig;
        const std::size_t base = m_merge.verts.size();
        m_merge.verts.resize(base + count);
        GpuVertex *out = m_merge.verts.data() + base;
        detail::regenerateVertices(context, false, nullptr, part.sourceVertices.data(), out, count);
        placeInWorld(part, model, out);
        const std::size_t firstIndex = m_merge.indices.size();
        m_merge.indices.resize(firstIndex + part.cpuIndices.size());
        for (std::size_t i = 0; i < part.cpuIndices.size(); ++i)
            m_merge.indices[firstIndex + i] = static_cast<std::uint16_t>(part.cpuIndices[i] + base);
        ++m_merge.parts;
        MeshTiming &t = m_target ? m_meshTimingTarget : m_meshTiming;
        ++t.mergedParts;
        t.mergedVerts += static_cast<std::uint32_t>(count);
        return true;
    }

    static void placeInWorld(const DrawPart &part, const Matrix4 &model, GpuVertex *out)
    {
        for (std::size_t i = 0; i < part.sourceVertices.size(); ++i)
        {
            const auto &p = part.sourceVertices[i].position;
            out[i].position[0] = model[0] * p[0] + model[4] * p[1] + model[8] * p[2] + model[12];
            out[i].position[1] = model[1] * p[0] + model[5] * p[1] + model[9] * p[2] + model[13];
            out[i].position[2] = model[2] * p[0] + model[6] * p[1] + model[10] * p[2] + model[14];
        }
    }

    // ---- copies of one small mesh in one draw (P3FES_MESH_COPIES) -----------------------------------------------------
    // An effect made of little models (the petals of the cherry trees: 200 of the 292 draws of scene 802) draws the same mesh
    // again and again with another matrix and colour. On the Vita each was a buffer write and a draw of its own, about
    // 66 us on the drawing thread for a dozen vertices. Their vertices are now shaded as before, placed in the world here,
    // and drawn together. Only draws that follow each other in the list are joined, so nothing changes its order. The
    // vertices go through a buffer object: with client arrays (P3FES_MESH_MERGE) a wrong triangle was seen on the console.
    struct CopyBatch
    {
        bool active = false;
        MeshId id = 0;
        std::size_t expected = 0;
        std::uint32_t copies = 0;
        MergeSig sig;
        std::vector<GpuVertex> verts;
        std::array<GLuint, 4> buffers{}; // in turn
        std::uint32_t next = 0;
    };
    CopyBatch m_copies;

    // False: this one has to be drawn on its own (nothing was changed).
    bool addCopy(const Matrix4 &model, const MeshDrawState &state)
    {
        const auto found = m_meshes.find(m_copies.id);
        if (found == m_meshes.end())
            return false;
        DrawPart &part = found->second.front();
        MergeSig sig;
        detail::RegenContext context;
        if (!mergeInputs(part, model, state, sig, context))
            return false;
        const std::size_t count = part.sourceVertices.size();
        if (m_copies.copies && (!sig.same(m_copies.sig) || m_copies.verts.size() + count > 65535u))
            flushCopies();
        if (!m_copies.copies)
        {
            m_copies.sig = sig;
            m_copies.verts.clear();
            m_copies.verts.reserve(std::min<std::size_t>(m_copies.expected * count, 65535u));
        }
        const std::size_t base = m_copies.verts.size();
        m_copies.verts.resize(base + count);
        GpuVertex *out = m_copies.verts.data() + base;
        detail::regenerateVertices(context, false, nullptr, part.sourceVertices.data(), out, count);
        placeInWorld(part, model, out);
        ++m_copies.copies;
        return true;
    }

    void flushCopies()
    {
        if (!m_copies.copies)
            return;
        flushRigid(); // drawn before them
        const std::uint32_t copies = m_copies.copies;
        m_copies.copies = 0;
        const auto found = m_meshes.find(m_copies.id);
        if (found == m_meshes.end())
            return;
        DrawPart &part = found->second.front();
        const std::size_t count = part.sourceVertices.size();
        if (!m_in3D)
            apply3D();
        if (part.copyCapacity < copies)
        {
            const std::uint32_t most = static_cast<std::uint32_t>(65535u / count);
            std::uint32_t capacity = 16u;
            while (capacity < copies)
                capacity *= 2u;
            capacity = std::min(capacity, most);
            std::vector<std::uint16_t> indices;
            indices.reserve(part.cpuIndices.size() * capacity);
            for (std::uint32_t copy = 0; copy < capacity; ++copy)
                for (const std::uint16_t index : part.cpuIndices)
                    indices.push_back(static_cast<std::uint16_t>(index + copy * count));
            if (!part.copyIndexBuffer)
                glGenBuffers(1, &part.copyIndexBuffer);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, part.copyIndexBuffer);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizei>(indices.size() * sizeof(std::uint16_t)), indices.data(), GL_STATIC_DRAW);
            part.copyCapacity = capacity;
        }
        else
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, part.copyIndexBuffer);
        GLuint &buffer = m_copies.buffers[m_copies.next++ % m_copies.buffers.size()];
        if (!buffer)
            glGenBuffers(1, &buffer);
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizei>(m_copies.verts.size() * sizeof(GpuVertex)), m_copies.verts.data(), GL_STREAM_DRAW);

        const MergeSig &sig = m_copies.sig;
        glMatrixMode(GL_MODELVIEW);
        glsAlpha(sig.alpha);
        glsFog(sig.fog);
        glsShade(sig.gouraud);
        glsCap(m_gl.depthTest, GL_DEPTH_TEST, sig.depthTest);
        glsDepthMask(sig.depthWrite);
        glsCull(sig.cull);
        glsBlend(sig.blendEnabled, sig.blendEnabled && sig.subtract, sig.src, sig.dst);
        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_COLOR_ARRAY);
        glsPointers(buffer, sig.texture != 0u);
        glsTexture(sig.texture, sig.sampler);
        glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(part.cpuIndices.size() * copies), GL_UNSIGNED_SHORT, nullptr);
        glBlendEquation(GL_FUNC_ADD);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        meshEpilogue();
        MeshTiming &t = m_target ? m_meshTimingTarget : m_meshTiming;
        t.mergedParts += copies;
        t.mergedVerts += static_cast<std::uint32_t>(m_copies.verts.size());
        ++t.mergeBatches;
        ++t.glDraws;
    }

    // What a joined draw needs of one unskinned part: the state it is drawn with and the inputs of its colours. False: it
    // has to be drawn on its own (more than one pass, lights the kernel does not know, a matrix with perspective).
    bool mergeInputs(const DrawPart &part, const Matrix4 &model, const MeshDrawState &state, MergeSig &sig, detail::RegenContext &context)
    {
        if (part.cpuIndices.empty() || part.skinned || part.gpuVertices.size() != part.sourceVertices.size())
            return false;
        if (model[3] != 0.0f || model[7] != 0.0f || model[11] != 0.0f || model[15] != 1.0f)
            return false;
        const std::uint32_t material = part.materialIndex;
        if (material < state.materialDualPasses.size() && state.materialDualPasses[material].enabled &&
            !state.materialDualPasses[material].textureName.empty())
            return false;
        if (material < state.materialEnvPasses.size() && state.materialEnvPasses[material].enabled && part.hasNormals &&
            !state.materialEnvPasses[material].textureName.empty())
            return false;
        sig.alpha = state.alphaTest;
        if (alphaTestFbOnly(state.alphaTest))
        {
            if (alphaTestFailPass(state.alphaTest).function != 0u)
                return false; // drawn twice
            sig.alpha = alphaTestSinglePass(state.alphaTest);
        }
        const auto &color = material < state.materialColors.size() ? state.materialColors[material] : part.color;
        const MeshDrawState::UvTransform defaultUv{};
        const MeshDrawState::UvTransform &uv =
            material < state.materialUvTransforms.size() ? state.materialUvTransforms[material] : defaultUv;
        if (!detail::prepareRegenContext(context, model, state.skinPalette, part.material, color, part.lighting,
                                         part.hasPrelight, state, uv))
            return false;
        sig.fog = state.fog;
        sig.gouraud = state.gouraudShading;
        sig.depthTest = state.depthTest;
        sig.depthWrite = state.depthWrite;
        sig.cull = state.cullMode;
        sig.blendEnabled = state.blendEnabled;
        if (state.blendEnabled)
        {
            const MeshDrawState::BlendState *blend = material < state.materialBlends.size() ? &state.materialBlends[material] : nullptr;
            if (blend && blend->enabled)
            {
                sig.subtract = blend->subtract;
                sig.src = rwBlendFactor(blend->src);
                sig.dst = rwBlendFactor(blend->dst);
            }
        }
        const auto &textureName = material < state.materialTextures.size() ? state.materialTextures[material] : part.textureName;
        if (!textureName.empty())
        {
            const auto found = m_textures.find(textureKey(textureName));
            if (found != m_textures.end())
            {
                sig.texture = found->second;
                sig.sampler = resolveMeshSampler(state, material < state.materialSamplers.size() ? &state.materialSamplers[material] : nullptr);
            }
        }
        if (solidPart(part, state, material < state.materialBlends.size() ? &state.materialBlends[material] : nullptr, color[3], sig.texture))
        {
            sig.alpha = {};
            sig.blendEnabled = false;
        }
        return true;
    }

    // Draws the pending batch. `activeModel` is the matrix drawMeshImpl has pushed (taken off for the draw, put back).
    void flushMerge(const Matrix4 *activeModel)
    {
        if (!m_merge.parts)
            return;
        if (activeModel)
            glPopMatrix();
        const MergeSig &sig = m_merge.sig;
        glsAlpha(sig.alpha);
        glsFog(sig.fog);
        glsShade(sig.gouraud);
        glsCap(m_gl.depthTest, GL_DEPTH_TEST, sig.depthTest);
        glsDepthMask(sig.depthWrite);
        glsCull(sig.cull);
        glsBlend(sig.blendEnabled, sig.blendEnabled && sig.subtract, sig.src, sig.dst);
        glsBindElements(0);
        glsBindArray(0);
        glsClient(m_gl.vtxArr, GL_VERTEX_ARRAY, true);
        glsClient(m_gl.colArr, GL_COLOR_ARRAY, true);
        const GpuVertex *vertices = m_merge.verts.data();
        glVertexPointer(3, GL_FLOAT, sizeof(GpuVertex), &vertices[0].position[0]);
        glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(GpuVertex), &vertices[0].color[0]);
        m_gl.ptrBuf = kClientMemory;
        glsTexture(sig.texture, sig.sampler);
        if (sig.texture)
        {
            glTexCoordPointer(2, GL_FLOAT, sizeof(GpuVertex), &vertices[0].uv[0]);
            m_gl.texPtrBuf = kClientMemory;
        }
        glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(m_merge.indices.size()), GL_UNSIGNED_SHORT, m_merge.indices.data());
        MeshTiming &t = m_target ? m_meshTimingTarget : m_meshTiming;
        ++t.mergeBatches;
        m_merge.verts.clear();
        m_merge.indices.clear();
        m_merge.parts = 0;
        if (activeModel)
        {
            glPushMatrix();
            glMultMatrixf(activeModel->data());
        }
    }

    // Phase timing of drawMeshImpl (P3FES_RESOURCE_DIAG=1 and P3FES_MESH_PHASES=1): lap(i) adds the time since the previous
    // lap to bucket i of the current MeshTiming. 0 prologue, 1 per-part binds + blend, 2 regen (counted by its own
    // timer, here only the remainder), 3 pointers + texture + sampler, 4 glDrawElements, 5 dual/env + blend reset,
    // 6 epilogue, 7 GPU-skinned part.
    struct PhaseClock
    {
        MeshTiming *timing = nullptr;
        std::uint64_t last = 0;
        void lap(int bucket)
        {
            if (!timing) return;
            const std::uint64_t now = diagNowUs();
            timing->phaseUs[bucket] += now - last;
            last = now;
        }
        void skip() { if (timing) last = diagNowUs(); }
    };
    std::uint64_t m_gpuSkinDraws = 0;
    std::uint64_t m_gpuSkinCpuFallbacks = 0;
    std::array<std::uint64_t, 5> m_gpuSkinFallbackReasons{};
    Camera m_camera{};
    struct Target
    {
        GLuint framebuffer = 0;
        int width = 0;
        int height = 0;
    };
    std::unordered_map<std::string, Target> m_targets; // colour textures live in m_textures
    struct SpareTarget { Target target; GLuint texture; };
    static constexpr std::size_t kSpareTargets = 4;
    std::vector<SpareTarget> m_spareTargets; // no longer used by the game, with their colour textures
    Target *m_target = nullptr;
    int m_widescreen = 0;
    WorldPlacement m_worldPlacement = WorldPlacement::Full;
    ScreenPlacement m_screenPlacement = ScreenPlacement::Centre;

template <typename Viewport, typename Fit>
    Viewport screenViewport(float sourceWidth, float sourceHeight, Viewport full, Fit fit) const
    {
        // Screen vertices still use guest coordinates. Use the same display
        // rectangle as the world so overlays line up with the camera.
        if (m_widescreen == 0)
            return ps2Viewport();
        if (m_widescreen == 1 || (m_widescreen == 2 && (m_screenPlacement == ScreenPlacement::Stretch || m_screenPlacement == ScreenPlacement::Wide)))
            return full;
        Viewport viewport = fit(sourceWidth, sourceHeight);
        if (m_widescreen == 2 && m_screenPlacement == ScreenPlacement::Left)
            viewport.x = full.x;
        else if (m_widescreen == 2 && m_screenPlacement == ScreenPlacement::Right)
            viewport.x = full.x + full.width - viewport.width;
        return viewport;
    }
    std::vector<std::pair<float, std::uint32_t>> m_screenZLayers; // Z -> GEQUAL draws so far this frame

    static bool screenZBiasEnabled()
    {
        static const bool enabled = [] {
            const char *value = std::getenv("P3FES_SCREEN_Z_BIAS");
            return !value || *value != '0';
        }();
        return enabled;
    }
    static bool targetFlipEnabled()
    {
        static const bool enabled = [] {
            const char *value = std::getenv("P3FES_TARGET_FLIP");
            return !value || *value != '0';
        }();
        return enabled;
    }

    FitViewport worldViewport() const
    {
        if (m_target)
            return {0, 0, m_target->width, m_target->height};
        if (m_widescreen == 2 && m_worldPlacement != WorldPlacement::Full)
        {
            const FitViewport centre = fitViewport(640.0f, 448.0f);
            if (m_worldPlacement == WorldPlacement::Centre)
                return centre;
            // Edge passes: magnify the picture so that its outermost kEdgeColumns pixel columns span the margin.
            constexpr float kEdgeColumns = 8.0f;
            const int hostWidth = std::max(GetScreenWidth(), 1);
            const int margin = std::max(m_worldPlacement == WorldPlacement::EdgeLeft ? centre.x : hostWidth - centre.x - centre.width, 1);
            const int width = std::clamp(static_cast<int>(static_cast<float>(margin) * static_cast<float>(centre.width) / kEdgeColumns), centre.width, 16000);
            return {m_worldPlacement == WorldPlacement::EdgeLeft ? 0 : hostWidth - width, centre.y, width, centre.height};
        }
        if (m_widescreen != 0)
            return {0, 0, std::max(GetScreenWidth(), 1), std::max(GetScreenHeight(), 1)};
        return ps2Viewport();
    }
    std::unordered_map<MeshId, std::vector<DrawPart>> m_meshes;
    std::unordered_map<std::string, GLuint> m_textures;
    std::unordered_map<std::string, std::array<std::uint32_t, 2>> m_textureSizes;

    // Edge placements draw into a magnified viewport and keep only the margin next to the 4:3 picture.
    void applyWorldScissor()
    {
        if (m_widescreen == 2 && !m_target &&
            (m_worldPlacement == WorldPlacement::EdgeLeft || m_worldPlacement == WorldPlacement::EdgeRight))
        {
            const FitViewport centre = fitViewport(640.0f, 448.0f);
            const int hostWidth = std::max(GetScreenWidth(), 1), hostHeight = std::max(GetScreenHeight(), 1);
            glEnable(GL_SCISSOR_TEST);
            if (m_worldPlacement == WorldPlacement::EdgeLeft)
                glScissor(0, 0, centre.x, hostHeight);
            else
                glScissor(centre.x + centre.width, 0, hostWidth - centre.x - centre.width, hostHeight);
        }
        else
            glDisable(GL_SCISSOR_TEST);
    }

    void apply3D()
    {
        const FitViewport viewport = worldViewport();
        glViewport(viewport.x, viewport.y, viewport.width, viewport.height);
        applyWorldScissor();
        glMatrixMode(GL_PROJECTION);
        if (m_camera.useMatrices)
        {
            glLoadMatrixf(m_camera.projection.data());
            glMatrixMode(GL_MODELVIEW);
            glLoadMatrixf(m_camera.view.data());
        }
        else
        {
            const float aspect = 640.0f / 448.0f;
            constexpr float nearPlane = 0.1f;
            constexpr float farPlane = 10000.0f;
            const float radians = m_camera.fovy * 0.008726646259971648f;
            const float top = nearPlane * std::tan(std::max(radians, 0.01f));
            const float right = top * aspect;
            glLoadIdentity();
            glFrustumf(-right, right, -top, top, nearPlane, farPlane);
            const std::array<float, 16> view = lookAt(m_camera);
            glMatrixMode(GL_MODELVIEW);
            glLoadMatrixf(view.data());
        }
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_TRUE);
        m_in3D = true;
    }
};
} // namespace

std::unique_ptr<Renderer> createPlatformRenderer()
{
    return std::make_unique<VitaGlRenderer>();
}
} // namespace p3fes::native_renderer
