#pragma once

#include "../../../../p3fes/native_renderer/mesh.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// A geometry in guest RAM -> the renderer's mesh, on the game thread, at the first draw. The first picture of a new room
// does this for every part of the room and of the people in it (0x490860: about 50 of the 100 ms of that frame in
// fast44prof-1.log). Each vertex is written once, whole, and the index lists are counted before they are filled; the loop
// this replaces cleared all vertices, went over them up to three times with a range check per number, and grew one list
// per material. Same mesh: tests/p3fes_mesh_decode_test.cpp.
namespace p3fes_mesh_decode
{
    struct Input
    {
        const uint8_t *ram = nullptr;
        uint32_t vertices = 0u, triangles = 0u;
        // Guest addresses, every array checked by the caller to lie in RAM; 0 = the geometry has none.
        uint32_t positions = 0u, normals = 0u, uv0 = 0u, uv1 = 0u, prelit = 0u;
        uint32_t bones = 0u, weights = 0u; // skin: 4 bytes and 4 floats per vertex, both or none
        uint32_t triangleData = 0u;        // 8 bytes each: three corners, material
        bool hasPositions = false, hasNormals = false, hasUv0 = false, hasUv1 = false, hasPrelit = false, skinned = false;
        uint32_t materials = 1u;
    };

    // skinPrepareWeights (0x48A4B0) keeps (bone+1)<<2 in the lowest ten bits of a weight for the VU1 programs. Without
    // them the weight is what it was; anything that is not a positive number counts as zero.
    inline uint32_t cleanWeight(uint32_t bits)
    {
        bits &= ~0x3FFu;
        return bits - 1u < 0x7F7FFFFFu ? bits : 0u;
    }

    inline void decodeVertices(const Input &in, std::vector<p3fes::native_renderer::Vertex> &out)
    {
        using p3fes::native_renderer::Vertex;
        static_assert(sizeof(Vertex) == 56u && offsetof(Vertex, normal) == 12u && offsetof(Vertex, texCoord) == 24u &&
                      offsetof(Vertex, color) == 32u && offsetof(Vertex, bones) == 36u && offsetof(Vertex, weights) == 40u);
        const uint8_t *position = in.ram + in.positions, *normal = in.ram + in.normals, *uv0 = in.ram + in.uv0, *uv1 = in.ram + in.uv1,
                      *prelit = in.ram + in.prelit, *bone = in.ram + in.bones, *weight = in.ram + in.weights;
        out.clear();
        out.reserve(in.vertices);
        const uint32_t one = 0x3F800000u;
        for (uint32_t i = 0u; i < in.vertices; ++i)
        {
            uint32_t w[14] = {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0xFFFFFFFFu, 0u, 0u, 0u, 0u, 0u};
            std::memcpy(w, position, 12u);
            position += 12u;
            if (in.hasNormals)
            {
                std::memcpy(w + 3, normal, 12u);
                normal += 12u;
            }
            if (in.hasUv0)
            {
                std::memcpy(w + 6, uv0, 8u);
                uv0 += 8u;
            }
            if (in.hasPrelit)
            {
                std::memcpy(w + 8, prelit, 4u);
                prelit += 4u;
            }
            if (in.skinned)
            {
                std::memcpy(w + 9, bone, 4u);
                std::memcpy(w + 10, weight, 16u);
                w[10] = cleanWeight(w[10]);
                w[11] = cleanWeight(w[11]);
                w[12] = cleanWeight(w[12]);
                w[13] = cleanWeight(w[13]);
                bone += 4u;
                weight += 16u;
            }
            else if (in.hasUv1) // the second texture coordinates travel in the weights, see decodeNativeMesh
            {
                std::memcpy(w + 10, uv1, 8u);
                w[12] = one;
                uv1 += 8u;
            }
            Vertex &v = out.emplace_back();
            std::memcpy(static_cast<void *>(&v), w, sizeof(w));
        }
    }

    // What the two loops below and above read, as one number: a mesh decoded before its first draw is only used while the
    // guest's bytes are still the same. The low bits of the weights are left out, the game writes its VU1 marks there
    // between loading and drawing (see cleanWeight) and the mesh does not contain them.
    inline uint64_t sourceHash(const Input &in)
    {
        uint32_t a = 2166136261u, b = 0x9E3779B9u;
        const auto word = [&a, &b](uint32_t w) {
            a = ((a << 5u) | (a >> 27u)) ^ w;
            b = b * 3u + w;
        };
        const auto mix = [&word, &in](uint32_t address, uint32_t bytes, uint32_t mask = ~0u) {
            const uint8_t *data = in.ram + address;
            for (uint32_t i = 0u; i < bytes; i += 4u)
            {
                uint32_t w;
                std::memcpy(&w, data + i, 4u);
                word(w & mask);
            }
        };
        const uint32_t kinds = (in.hasNormals ? 1u : 0u) | (in.hasUv0 ? 2u : 0u) | (in.hasUv1 ? 4u : 0u) | (in.hasPrelit ? 8u : 0u) | (in.skinned ? 16u : 0u);
        for (const uint32_t w : {in.vertices, in.triangles, in.materials, kinds})
            word(w);
        mix(in.positions, in.vertices * 12u);
        if (in.hasNormals)
            mix(in.normals, in.vertices * 12u);
        if (in.hasUv0)
            mix(in.uv0, in.vertices * 8u);
        if (in.hasPrelit)
            mix(in.prelit, in.vertices * 4u);
        if (in.skinned)
        {
            mix(in.bones, in.vertices * 4u);
            mix(in.weights, in.vertices * 16u, ~0x3FFu);
        }
        else if (in.hasUv1)
            mix(in.uv1, in.vertices * 8u);
        mix(in.triangleData, in.triangles * 8u);
        return (static_cast<uint64_t>(a) << 32u) | b;
    }

    // Which bones move any vertex: bit b of the answer for bone b. The weights are clean (decodeVertices): zero or positive.
    inline void usedBones(const std::vector<p3fes::native_renderer::Vertex> &vertices, uint32_t boneCount, uint32_t (&bits)[8])
    {
        uint8_t used[256] = {};
        for (const p3fes::native_renderer::Vertex &vertex : vertices)
        {
            uint32_t w[4];
            std::memcpy(w, vertex.weights.data(), 16u);
            used[vertex.bones[0]] |= w[0] != 0u;
            used[vertex.bones[1]] |= w[1] != 0u;
            used[vertex.bones[2]] |= w[2] != 0u;
            used[vertex.bones[3]] |= w[3] != 0u;
        }
        for (uint32_t b = 0u; b < boneCount && b < 256u; ++b)
            if (used[b])
                bits[b >> 5u] |= 1u << (b & 31u);
    }

    // One index list, material after material, triangles in their order. False: a corner that does not exist.
    inline bool decodeTriangles(const Input &in, std::vector<uint32_t> &indices, std::vector<p3fes::native_renderer::Submesh> &submeshes)
    {
        const uint8_t *triangles = in.ram + in.triangleData;
        static thread_local std::vector<uint32_t> next;
        next.assign(in.materials + 1u, 0u);
        for (uint32_t i = 0u; i < in.triangles; ++i)
        {
            uint16_t t[4];
            std::memcpy(t, triangles + i * 8u, 8u);
            if (t[0] >= in.vertices || t[1] >= in.vertices || t[2] >= in.vertices)
                return false;
            ++next[(t[3] < in.materials ? t[3] : 0u) + 1u];
        }
        uint32_t first = 0u;
        submeshes.clear();
        for (uint32_t m = 0u; m < in.materials; ++m)
        {
            const uint32_t count = next[m + 1u] * 3u;
            if (count != 0u)
                submeshes.push_back({first, count, m});
            next[m] = first; // count of m was read above, the one of m + 1 is still in its place
            first += count;
        }
        indices.resize(first);
        for (uint32_t i = 0u; i < in.triangles; ++i)
        {
            uint16_t t[4];
            std::memcpy(t, triangles + i * 8u, 8u);
            uint32_t &at = next[t[3] < in.materials ? t[3] : 0u];
            uint32_t *out = indices.data() + at;
            out[0] = t[0];
            out[1] = t[1];
            out[2] = t[2];
            at += 3u;
        }
        return true;
    }
}
