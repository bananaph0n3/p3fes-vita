// GPU-neutral Persona 3 mesh data. The layout follows the native-renderer
// boundary used by Celosia and Coney: game/asset decoding stays independent
// from the host graphics API.
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace p3fes::native_renderer
{
struct Vertex
{
    std::array<float, 3> position{};
    std::array<float, 3> normal{};
    std::array<float, 2> texCoord{};
    std::array<std::uint8_t, 4> color{255, 255, 255, 255};
    std::array<std::uint8_t, 4> bones{};
    std::array<float, 4> weights{};
};

struct Material
{
    std::array<std::uint8_t, 4> color{255, 255, 255, 255};
    std::string textureName;
    // RenderWare surface properties. The native runtime currently uses the
    // ambient/diffuse terms; specular is retained for the next lighting step.
    float ambient = 1.0f;
    float specular = 1.0f;
    float diffuse = 1.0f;
};

struct Submesh
{
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    std::uint32_t materialIndex = 0;
};

struct MeshData
{
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<Submesh> submeshes;
    std::vector<Material> materials;
    bool triangleStrip = false;
    bool hasNormals = false;
    bool hasPrelight = false;
    bool lighting = false;
    bool skinned = false;
    std::uint32_t boneCount = 0;
};

struct TextureData
{
    std::string name;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;
    // Instead of `rgba` for larger pictures: one number for each pixel and up to 256 colours, as the game keeps them and as the
    // Vita's GPU can read them. A quarter of the memory to write, to copy and to read.
    std::vector<std::uint8_t> numbers;
    std::vector<std::uint32_t> palette;
    std::uint8_t lowestAlpha = 0; // of the pixels, with `numbers`

    bool compact() const { return !numbers.empty(); }
    std::size_t bytes() const { return compact() ? numbers.size() + palette.size() * 4u : rgba.size(); }
    bool complete() const
    {
        const std::size_t pixels = static_cast<std::size_t>(width) * height;
        return pixels != 0u && (compact() ? numbers.size() == pixels && palette.size() == 256u : rgba.size() == pixels * 4u);
    }
    const std::uint8_t *pixel(std::size_t i) const
    {
        return compact() ? reinterpret_cast<const std::uint8_t *>(&palette[numbers[i]]) : &rgba[i * 4u];
    }
    TextureData expanded() const // the same with `rgba`
    {
        TextureData out;
        out.name = name;
        out.width = width;
        out.height = height;
        if (!compact())
            out.rgba = rgba;
        else
        {
            out.rgba.resize(numbers.size() * 4u);
            for (std::size_t i = 0; i < numbers.size(); ++i)
                std::memcpy(&out.rgba[i * 4u], pixel(i), 4u);
        }
        return out;
    }
};
} // namespace p3fes::native_renderer
