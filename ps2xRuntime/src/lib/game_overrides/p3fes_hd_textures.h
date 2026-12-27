#pragma once

#include "../../../../p3fes/native_renderer/renderer.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// HD textures for the 2-D art (task 53). A picture is known by a hash over its size and its texels, so that the same picture is
// found again wherever the game has put it. The game's own picture is shown until the other one is there; nothing waits for the
// card but a thread of its own.
namespace p3fes_hd_textures
{
    using p3fes::native_renderer::TextureData;

    // Two sums of products over pairs of texels; tools/hd/hd_pack.py works out the same number.
    std::uint64_t hash(std::uint32_t width, std::uint32_t height, const std::uint8_t *rgba);

    // hd.idx: "P3HD", version, number of entries, 0, then the entries sorted by hash. hd.pak: the pictures, each an LZ4 block (or
    // as it is, when `packed` equals `size`).
    struct Entry
    {
        std::uint64_t hash;
        std::uint32_t offset;        // in units of 16 bytes
        std::uint32_t packed;        // bytes on the card
        std::uint32_t size;          // bytes unpacked
        std::uint16_t width, height; // of the game's picture
        std::uint8_t kind;           // Kind
        std::uint8_t spare[7];
    };
    static_assert(sizeof(Entry) == 32u);
    // Large: 2x as DXT5 blocks in the order of the GPU, a texture of its own. Small (up to 64x64): 2x as rows of DXT5 blocks with
    // one more block on every side, for the pages the renderer collects small pictures in. Letter: the shape of a letter in 256
    // steps with four more texels on every side. The game colours the shapes with palettes, so the hash is over which texels
    // share a colour.
    enum Kind : std::uint8_t { Large, Small, Letter };
    constexpr std::uint32_t kSmallSide = 64u, kEdge = 4u;

    bool unpackLz4(const std::uint8_t *from, std::size_t size, std::uint8_t *to, std::size_t wanted);

    // Letters. False: more than 16 colours. `labels` numbers the colours in the order they appear.
    bool letterHash(const TextureData &texture, std::uint64_t &key);
    // `shape`: (2 width + 8) x (2 height + 8) steps. The colours come from the game's picture. Rows of DXT5 blocks.
    std::vector<std::uint8_t> colourLetter(const TextureData &texture, const std::uint8_t *shape);

    struct Ready
    {
        std::string name;
        Kind kind = Large;
        std::uint32_t width = 0u, height = 0u; // of the game's picture
        std::vector<std::uint8_t> blocks;      // small ones
        std::uint64_t askedUs = 0u; // 0: made ahead, nobody waits for it
        unsigned askedFrame = 0u;
    };
    // Render thread. The pack is ux0:data/p3fes/hd.idx and hd.pak; without it, or with P3FES_HD_TEXTURES=0, nothing here runs.
    bool available();
    bool on();               // and switched on
    void setOn(bool on);     // live request `hd 0/1`
    // P3FES_HD_DIAG=1: a line for every picture, with the time each step took.
    void ask(p3fes::native_renderer::Renderer &renderer, std::shared_ptr<const TextureData> texture);
    // The first draw of a picture that was made ahead; not `there`: still on its way, and now before the others.
    void shown(const std::string &name, bool there);
    // Once a frame: gives the renderer the small ones, gets memory for those made ahead.
    void update(p3fes::native_renderer::Renderer &renderer);
    std::string report(p3fes::native_renderer::Renderer &renderer);

    // Game thread: this raster is about to be filled. If there is a Large picture for it, that is made ready under the name that the
    // texture will have, before the game shows it. `decode` turns a raster into texels, on the loader's thread.
    void setDecoder(bool (*decode)(const std::uint8_t *ram, std::uint32_t raster, TextureData &texture));
    void rasterMade(const std::uint8_t *ram, std::uint32_t raster, std::uint64_t generation, std::uint64_t revision);
    void rasterGone(std::uint32_t raster);

    // P3FES_TEXTURE_DUMP=2d writes every picture that a screen draw shows once to ux0:data/p3fes/hd-dump, as
    // <hash>_<width>x<height>.rgba, and into uses.txt there what draws it: "2d", "world" (glow and haze in the scene) or "3d"
    // (a mesh). Render thread.
    enum class Use { Screen, World, Mesh };
    bool dumping();
    void noteUse(const TextureData &texture, Use use, const std::string &owner);
}
