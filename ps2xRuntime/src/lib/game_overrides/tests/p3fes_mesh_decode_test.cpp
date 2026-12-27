// Host test of p3fes_mesh_decode.h against the loops it replaces (decodeNativeMesh and decodeNativeSkinWeights of
// p3fes_renderware.cpp up to fast45), bit for bit, and how long both take.
#include "../p3fes_mesh_decode.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>

using namespace p3fes_mesh_decode;
using p3fes::native_renderer::MeshData;
using p3fes::native_renderer::Submesh;
using p3fes::native_renderer::Vertex;
static constexpr uint32_t kRam = 0x2000000u;

template <typename T>
__attribute__((noinline)) static bool readGuestSlow(const uint8_t *ram, uint32_t address, T &value)
{
    if (!ram || address > kRam - sizeof(T)) return false;
    std::memcpy(&value, ram + address, sizeof(T));
    return true;
}
template <typename T>
static bool readGuest(const uint8_t *ram, uint32_t address, T &value)
{
    if (!ram || address > kRam - sizeof(T)) return false;
    std::memcpy(&value, ram + address, sizeof(T));
    return true;
}
static bool readVec3(const uint8_t *ram, uint32_t a, std::array<float, 3> &out)
{
    return readGuest(ram, a, out[0]) && readGuest(ram, a + 4u, out[1]) && readGuest(ram, a + 8u, out[2]);
}

static bool reference(const Input &in, MeshData &mesh)
{
    const uint8_t *ram = in.ram;
    mesh.vertices.resize(in.vertices);
    for (uint32_t i = 0; i < in.vertices; ++i)
    {
        Vertex &v = mesh.vertices[i];
        if (!readVec3(ram, in.positions + i * 12u, v.position)) return false;
        if (in.hasNormals) readVec3(ram, in.normals + i * 12u, v.normal);
        if (in.hasUv0)
        {
            readGuest(ram, in.uv0 + i * 8u, v.texCoord[0]);
            readGuest(ram, in.uv0 + i * 8u + 4u, v.texCoord[1]);
        }
        if (in.hasPrelit) std::memcpy(v.color.data(), ram + in.prelit + i * 4u, 4u);
    }
    if (in.skinned)
        for (uint32_t i = 0u; i < mesh.vertices.size(); ++i)
        {
            Vertex &vertex = mesh.vertices[i];
            std::memcpy(vertex.bones.data(), ram + in.bones + i * 4u, 4u);
            for (uint32_t slot = 0u; slot < 4u; ++slot)
            {
                uint32_t bits = 0u;
                std::memcpy(&bits, ram + in.weights + i * 16u + slot * 4u, sizeof(bits));
                bits &= ~0x3FFu;
                float weight = 0.0f;
                std::memcpy(&weight, &bits, sizeof(weight));
                vertex.weights[slot] = std::isfinite(weight) && weight > 0.0f ? weight : 0.0f;
            }
        }
    if (!in.skinned && in.hasUv1)
        for (uint32_t i = 0; i < in.vertices; ++i)
        {
            Vertex &v = mesh.vertices[i];
            readGuest(ram, in.uv1 + i * 8u + 0u, v.weights[0]);
            readGuest(ram, in.uv1 + i * 8u + 4u, v.weights[1]);
            v.weights[2] = 1.0f;
            v.weights[3] = 0.0f;
        }
    std::vector<std::vector<uint32_t>> lists(in.materials);
    for (uint32_t i = 0; i < in.triangles; ++i)
    {
        const uint32_t tri = in.triangleData + i * 8u;
        uint16_t a = 0u, b = 0u, c = 0u, material = 0u;
        if (!readGuest(ram, tri + 0u, a) || !readGuest(ram, tri + 2u, b) || !readGuest(ram, tri + 4u, c) ||
            a >= in.vertices || b >= in.vertices || c >= in.vertices)
            return false;
        readGuest(ram, tri + 6u, material);
        auto &list = lists[material < in.materials ? material : 0u];
        list.push_back(a);
        list.push_back(b);
        list.push_back(c);
    }
    for (uint32_t m = 0u; m < in.materials; ++m)
        if (!lists[m].empty())
        {
            const uint32_t first = static_cast<uint32_t>(mesh.indices.size());
            mesh.indices.insert(mesh.indices.end(), lists[m].begin(), lists[m].end());
            mesh.submeshes.push_back(Submesh{first, static_cast<uint32_t>(lists[m].size()), m});
        }
    return true;
}

static bool same(const MeshData &a, const MeshData &b)
{
    return a.vertices.size() == b.vertices.size() && a.indices == b.indices && a.submeshes.size() == b.submeshes.size() &&
           std::memcmp(a.vertices.data(), b.vertices.data(), a.vertices.size() * sizeof(Vertex)) == 0 &&
           std::memcmp(a.submeshes.data(), b.submeshes.data(), a.submeshes.size() * sizeof(Submesh)) == 0;
}

int main()
{
    std::mt19937 random(5);
    std::vector<uint8_t> ram(kRam);
    for (size_t i = 0; i < ram.size(); i += 4) { const uint32_t r = random(); std::memcpy(&ram[i], &r, 4); }
    unsigned done = 0, refused = 0, bad = 0, changed = 0, early = 0, unseen = 0;
    double slow = 0, fast = 0;
    using clock = std::chrono::steady_clock;
    for (unsigned round = 0; round < 3000; ++round)
    {
        Input in;
        in.ram = ram.data();
        in.vertices = 1u + random() % (round % 10u == 0u ? 4000u : 500u);
        in.triangles = 1u + random() % (in.vertices * 2u);
        const auto place = [&](uint32_t bytes) { return (0x100000u + random() % (kRam - 0x200000u - bytes)) & ~3u; };
        in.positions = place(in.vertices * 12u);
        in.normals = place(in.vertices * 12u);
        in.uv0 = place(in.vertices * 8u);
        in.uv1 = place(in.vertices * 8u);
        in.prelit = place(in.vertices * 4u);
        in.bones = place(in.vertices * 4u);
        in.weights = place(in.vertices * 16u);
        in.triangleData = place(in.triangles * 8u);
        in.hasNormals = random() & 1u;
        in.hasUv0 = random() & 1u;
        in.hasUv1 = random() & 1u;
        in.hasPrelit = random() & 1u;
        in.skinned = random() % 3u == 0u;
        in.materials = 1u + random() % 9u;
        for (uint32_t i = 0; i < in.triangles; ++i) // corners that exist (one bad mesh in 20), materials partly out of range
        {
            uint16_t t[4];
            for (int c = 0; c < 3; ++c) t[c] = uint16_t(random() % in.vertices);
            t[3] = uint16_t(random() % (in.materials + 1u));
            std::memcpy(&ram[in.triangleData + i * 8u], t, 8u);
        }
        if (round % 20u == 7u)
        {
            const uint16_t corner = uint16_t(in.vertices);
            std::memcpy(&ram[in.triangleData + (random() % in.triangles) * 8u + 2u * (random() % 3u)], &corner, 2u);
        }
        for (uint32_t i = 0; i < in.vertices * 4u; ++i) // weights: real ones, and every kind of float
            if (random() % 8u)
            {
                const float w = float(random() % 1025u) / 1024.0f;
                std::memcpy(&ram[in.weights + i * 4u], &w, 4u);
            }
        MeshData a, b;
        const auto t0 = clock::now();
        const bool wanted = reference(in, a);
        const auto t1 = clock::now();
        decodeVertices(in, b.vertices);
        const bool got = decodeTriangles(in, b.indices, b.submeshes);
        const auto t2 = clock::now();
        slow += std::chrono::duration<double, std::micro>(t1 - t0).count();
        fast += std::chrono::duration<double, std::micro>(t2 - t1).count();
        if (wanted != got || (wanted && !same(a, b))) ++bad;
        if (in.skinned) // describeMesh of p3fes_renderware.cpp up to fast45
        {
            const uint32_t boneCount = 1u + random() % 256u;
            uint32_t old[8] = {}, now[8] = {};
            for (const Vertex &vertex : a.vertices)
                for (unsigned j = 0u; j < 4u; ++j)
                    if (vertex.weights[j] > 0.0f && std::isfinite(vertex.weights[j]) && vertex.bones[j] < boneCount)
                        old[vertex.bones[j] >> 5u] |= 1u << (vertex.bones[j] & 31u);
            usedBones(b.vertices, boneCount, now);
            if (std::memcmp(old, now, sizeof(old)) != 0) ++bad;
        }
        // the hash: the same bytes the same, one changed bit seen exactly when the mesh changes (or its triangles do)
        const uint64_t hash = sourceHash(in);
        if (hash != sourceHash(in)) ++bad;
        if (wanted && round % 4u == 0u)
            for (int change = 0; change < 6; ++change)
            {
                const struct { uint32_t at, size; } parts[8] = {{in.positions, in.vertices * 12u}, {in.normals, in.vertices * 12u}, {in.uv0, in.vertices * 8u}, {in.uv1, in.vertices * 8u},
                    {in.prelit, in.vertices * 4u}, {in.bones, in.vertices * 4u}, {in.weights, in.vertices * 16u}, {in.triangleData, in.triangles * 8u}};
                const auto &part = parts[random() % 8u];
                uint8_t &byte = ram[part.at + random() % part.size];
                const uint8_t before = byte;
                byte ^= uint8_t(1u << random() % 8u);
                MeshData c;
                decodeVertices(in, c.vertices);
                const bool still = decodeTriangles(in, c.indices, c.submeshes) && same(b, c);
                const bool seen = sourceHash(in) != hash;
                if (!still && !seen) ++bad;
                ++(still ? (seen ? early : unseen) : changed);
                byte = before;
            }
        ++(wanted ? done : refused);
    }
    std::printf("%s: %u meshes equal or not (%u bad), %u refused by both; old %.1f ms, new %.1f ms\n", bad ? "FAILED" : "ok", done, bad, refused, slow / 1000, fast / 1000);
    std::printf("hash: %u changes of the mesh all seen, %u changes without effect not reported, %u reported needlessly\n", changed, unseen, early);
    return bad != 0;
}
