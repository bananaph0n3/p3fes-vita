#pragma once

#include "native_renderer/mesh.h"
#include <cmath>

namespace p3fes_renderware_detail
{
// Im3D floor triangles can extend behind the camera, well beyond the projected
// shadow. Clip in texture space before VitaGL rasterizes the depth-tested floor.
// This path only receives unlit, prelit triangle lists with a single material.
inline void clipShadowReceiver(p3fes::native_renderer::MeshData &mesh)
{
    using p3fes::native_renderer::Vertex;
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    vertices.reserve(mesh.vertices.size());
    indices.reserve(mesh.indices.size());
    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
    {
        // Each half-plane can add at most one vertex to a convex polygon.
        std::array<Vertex, 7> polygon, next;
        size_t count = 3;
        for (size_t j = 0; j < count; ++j)
            polygon[j] = mesh.vertices[mesh.indices[i + j]];
        for (unsigned edge = 0; edge < 4 && count >= 3; ++edge)
        {
            const auto distance = [edge](const Vertex &v) {
                const float uv = v.texCoord[edge / 2];
                return edge % 2 ? 1.f - uv : uv;
            };
            size_t n = 0;
            for (size_t j = 0; j < count; ++j)
            {
                const Vertex &a = polygon[j ? j - 1 : count - 1];
                const Vertex &b = polygon[j];
                const float da = distance(a), db = distance(b);
                if ((da < 0 && db > 0) || (da > 0 && db < 0))
                {
                    const float t = da / (da - db);
                    Vertex &p = next[n++];
                    p = a;
                    for (unsigned k = 0; k < 3; ++k)
                        p.position[k] += t * (b.position[k] - a.position[k]);
                    const unsigned other = 1 - edge / 2;
                    p.texCoord[edge / 2] = float(edge % 2);
                    p.texCoord[other] += t * (b.texCoord[other] - a.texCoord[other]);
                    for (unsigned k = 0; k < 4; ++k)
                        p.color[k] = uint8_t(std::lround(a.color[k] + t * (b.color[k] - a.color[k])));
                }
                if (db >= 0)
                    next[n++] = b;
            }
            polygon.swap(next);
            count = n;
        }
        if (count < 3)
            continue;
        const auto base = static_cast<uint32_t>(vertices.size());
        vertices.insert(vertices.end(), polygon.begin(), polygon.begin() + count);
        for (uint32_t j = 2; j < count; ++j)
            indices.insert(indices.end(), {base, base + j - 1, base + j});
    }
    mesh.vertices.swap(vertices);
    mesh.indices.swap(indices);
    mesh.submeshes.front().indexCount = static_cast<uint32_t>(mesh.indices.size());
}
}
