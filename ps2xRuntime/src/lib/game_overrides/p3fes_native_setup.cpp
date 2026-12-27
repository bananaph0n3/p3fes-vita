#include "p3fes_native_setup.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_memory.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

namespace p3fes_native_setup
{
    namespace
    {
        using GuestFunction = PS2Runtime::RecompiledFunction;
        constexpr uint32_t kAttach = 0x00465930u, kMipmapSector = 0x004BCA00u, kIsTexture = 0x004BCB20u;
        constexpr uint32_t kDirtyList = 0x0096012Cu;
        constexpr uint32_t kFrameSize = 0xA4u; // RwFrame without plugins: +3 flags, +8 list link, +98 child, +9C next, +A0 root
        constexpr size_t kMaxFrames = 2048u;
        GuestFunction g_attach = nullptr, g_mipmap = nullptr, g_mipmapWorld = nullptr;
        constexpr uint32_t kMipmapWorld = 0x004BCBF0u;
        unsigned long long g_attached = 0, g_attachGuest = 0, g_worldsSkipped = 0, g_sectorsSkipped = 0, g_sectorsGuest = 0;

        uint32_t r32(const uint8_t *ram, uint32_t address)
        {
            uint32_t value;
            std::memcpy(&value, ram + address, sizeof(value));
            return value;
        }

        void w32(uint8_t *ram, uint32_t address, uint32_t value)
        {
            std::memcpy(ram + address, &value, sizeof(value));
        }

        bool inRam(uint32_t address, uint64_t size)
        {
            return address >= 0x1000u && !(address & 3u) && address < PS2_RAM_SIZE && size <= PS2_RAM_SIZE - address;
        }

        constexpr uint32_t kCompare = 0x4965A0, kReorder = 0x4967A0, kAlloc = 0x960178, kFree = 0x96017C;
        GuestFunction g_compare = nullptr, g_reorder = nullptr;
        struct Counts { unsigned long long calls = 0, hits = 0, guest = 0; };
        Counts g_sortCounts, g_meshCounts;

        uint16_t r16(const uint8_t *ram, uint32_t address)
        {
            uint16_t value;
            std::memcpy(&value, ram + address, sizeof(value));
            return value;
        }

        bool alphaKey(const uint8_t *ram, uint32_t material, int &key)
        {
            key = 0;
            if (!material) return true;
            if (!inRam(material, 8)) return false;
            if (ram[material + 7] != 255) key = 16;
            const uint32_t texture = r32(ram, material);
            if (!texture) return true;
            if (!inRam(texture, 4)) return false;
            const uint32_t raster = r32(ram, texture);
            if (!inRam(raster, 0x24)) return false;
            const unsigned format = ram[raster + 0x23] & 15;
            if (format == 1 || format == 3 || format == 5) key = 16;
            return true;
        }

        bool compare(const uint8_t *ram, R5900Context *ctx)
        {
            const uint32_t a = getRegU32(ctx, 4), b = getRegU32(ctx, 5);
            if (!inRam(a, 4) || !inRam(b, 4)) return false;
            const uint32_t x = r32(ram, a), y = r32(ram, b);
            if (!inRam(x, 20) || !inRam(y, 20)) return false;
            const uint32_t mx = r32(ram, x + 8), my = r32(ram, y + 8);
            int result = 0;
            if (mx != my)
            {
                int left, right;
                if (!alphaKey(ram, mx, left) || !alphaKey(ram, my, right)) return false;
                result = left - right;
                // Preserve the exact signed difference, including the lower-priority fields.
                int weight = 8;
                for (unsigned offset : {16u, 18u, 14u, 12u})
                {
                    const unsigned l = r16(ram, x + offset), r = r16(ram, y + offset);
                    result += weight * ((l > r) - (l < r));
                    weight >>= 1;
                }
            }
            SET_GPR_S32(ctx, 2, result);
            return true;
        }

        void compareHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            ++g_sortCounts.calls;
            if (ctx->pc == kCompare && compare(ram, ctx))
            {
                ++g_sortCounts.hits;
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            ++g_sortCounts.guest;
            g_compare(ram, ctx, runtime);
        }

        // Each pass greedily takes disjoint triples in input order. Test all three
        // before setting any bits, since a degenerate triangle can repeat an index.
        void orderTriangles(uint8_t *ram, uint32_t out, uint32_t copy, uint32_t bytes,
                            uint32_t bits, uint32_t bitBytes)
        {
            const uint32_t end = out + bytes;
            while (out < end)
            {
                std::memset(ram + bits, 0, bitBytes);
                for (uint32_t p = copy; p < copy + bytes; p += 6)
                {
                    const unsigned a = r16(ram, p), b = r16(ram, p + 2), c = r16(ram, p + 4);
                    if ((a & b & c) == 0xFFFF) continue;
                    const auto used = [&](unsigned v) { return ram[bits + v / 8] & (1u << (v & 7)); };
                    if (used(a) || used(b) || used(c)) continue;
                    for (unsigned v : {a, b, c})
                        ram[bits + v / 8] |= uint8_t(1u << (v & 7));
                    std::memcpy(ram + out, ram + p, 6);
                    std::memset(ram + p, 255, 6);
                    out += 6;
                }
            }
        }

        bool overlaps(uint32_t a, uint32_t n, uint32_t b, uint32_t m)
        {
            return a < b + m && b < a + n;
        }

        bool reorder(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t mesh = getRegU32(ctx, 4), frame = getRegU32(ctx, 29) - 0x80;
            if (!inRam(mesh, 8) || !inRam(frame, 128) || (frame & 15) ||
                !inRam(r32(ram, kAlloc), 4) || !inRam(r32(ram, kFree), 4)) return false;
            const uint32_t indices = r32(ram, mesh), n = r32(ram, mesh + 4);
            if (!n || n > 65535 || n % 3 || !inRam(indices, 2 * n)) return false;
            const uint32_t bytes = 2 * n;
            const auto conflicts = [&](uint32_t p, uint32_t size) {
                return overlaps(p, size, mesh, 8) || overlaps(p, size, kAlloc, 8);
            };
            if (conflicts(indices, bytes) || conflicts(frame, 128) || overlaps(frame, 128, indices, bytes))
                return false;
            unsigned mask = 0;
            for (uint32_t p = indices; p < indices + bytes; p += 6)
            {
                const unsigned a = r16(ram, p), b = r16(ram, p + 2), c = r16(ram, p + 4);
                if ((a & b & c) == 0xFFFF) return false; // already consumed, guest cannot make progress
                mask |= a | b | c;
            }
            const uint32_t bitBytes = (mask + 31) >> 3;
            // Mirror the guest frame and saved registers so a dispatch that yields
            // can resume at the original JALR continuation without replaying a call.
            std::memcpy(ram + frame, ctx->r + 16, 112);
            std::memcpy(ram + frame + 112, ctx->r + 31, 8);
            SET_GPR_U32(ctx, 29, frame);
            SET_GPR_U32(ctx, 16, n / 3);
            SET_GPR_U32(ctx, 17, bitBytes);
            SET_GPR_U32(ctx, 18, kAlloc);
            SET_GPR_U32(ctx, 19, indices);
            SET_GPR_U32(ctx, 21, mesh);
            const auto call = [&](uint32_t slot, uint32_t arg, uint32_t pc) {
                const uint32_t target = r32(ram, slot);
                SET_GPR_U32(ctx, 2, target);
                SET_GPR_U32(ctx, 4, arg);
                if (slot == kAlloc) SET_GPR_U32(ctx, 5, 0x10502);
                SET_GPR_U32(ctx, 31, pc + 8);
                return runtime->dispatchGuestBranch(ram, ctx, target, pc, pc + 8,
                                                    PS2Runtime::GuestBranchKind::IndirectCall, "JALR");
            };
            const auto valid = [&](uint32_t p, uint32_t size) {
                return inRam(p, size) && !conflicts(p, size) && !overlaps(p, size, frame, 128) &&
                       !overlaps(p, size, indices, bytes);
            };
            if (!call(kAlloc, bitBytes, 0x4968A4)) return true;
            const uint32_t bits = getRegU32(ctx, 2);
            if (!valid(bits, bitBytes) || r32(ram, mesh + 4) != n)
            {
                g_reorder(ram, ctx, runtime); // 4968AC handles first failure
                return true;
            }
            SET_GPR_U32(ctx, 20, bits);
            SET_GPR_U32(ctx, 22, bytes);
            if (!call(kAlloc, bytes, 0x4968CC)) return true;
            const uint32_t copy = getRegU32(ctx, 2);
            if (!valid(copy, bytes) || overlaps(bits, bitBytes, copy, bytes))
            {
                g_reorder(ram, ctx, runtime); // 4968D4 frees only bits on failure
                return true;
            }
            SET_GPR_U32(ctx, 18, copy);
            std::memcpy(ram + copy, ram + indices, bytes);
            orderTriangles(ram, indices, copy, bytes, bits, bitBytes);
            SET_GPR_U32(ctx, 19, indices + bytes);
            if (call(kFree, copy, 0x496A78))
                g_reorder(ram, ctx, runtime); // 496A80 reloads free, releases bits and restores the frame
            return true;
        }

        void reorderHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            ++g_meshCounts.calls;
            if (ctx->pc == kReorder && reorder(ram, ctx, runtime))
            {
                ++g_meshCounts.hits;
                return;
            }
            ++g_meshCounts.guest;
            g_reorder(ram, ctx, runtime);
        }

        // RwFrameDirty, 0x4CB270.
        void markDirty(uint8_t *ram, uint32_t frame)
        {
            const uint32_t root = r32(ram, frame + 0xA0u);
            const uint8_t flags = ram[root + 3u];
            if ((flags & 3u) == 0u)
            {
                const uint32_t first = r32(ram, kDirtyList), link = root + 8u;
                w32(ram, link, first);
                w32(ram, link + 4u, kDirtyList);
                w32(ram, first + 4u, link);
                w32(ram, kDirtyList, link);
            }
            ram[root + 3u] = flags | 3u;
            ram[frame + 3u] |= 0xCu;
        }

        bool attach(uint8_t *ram, R5900Context *ctx)
        {
            const uint32_t top = getRegU32(ctx, 4), hierarchy = getRegU32(ctx, 5), gp = getRegU32(ctx, 28);
            if (!inRam(hierarchy, 0x14u) || gp <= 0x45C0u || !inRam(gp - 0x45C0u, 4u))
                return false;
            const uint32_t plugin = r32(ram, gp - 0x45C0u), nodes = r32(ram, hierarchy + 0x10u);
            const int32_t count = static_cast<int32_t>(r32(ram, hierarchy + 4u));
            if (plugin < kFrameSize || plugin > 0x1000u || (plugin & 3u) || count > 1024 || (count > 0 && !inRam(nodes, 16u * count)))
                return false;

            // Collect the frames in the order of the guest's recursion and check them all before the first write.
            static std::vector<uint32_t> frames, pending;
            frames.clear();
            pending.assign(1u, top);
            while (!pending.empty())
            {
                const uint32_t frame = pending.back();
                pending.pop_back();
                if (!inRam(frame, plugin + 4u) || frames.size() == kMaxFrames)
                    return false;
                const uint32_t root = r32(ram, frame + 0xA0u);
                if (!inRam(root, kFrameSize))
                    return false;
                if (count > 0 && nodes < frame + plugin + 4u && frame < nodes + 16u * count)
                    return false;
                frames.push_back(frame);
                if (const uint32_t next = frame == top ? 0u : r32(ram, frame + 0x9Cu))
                    pending.push_back(next);
                if (const uint32_t child = r32(ram, frame + 0x98u))
                    pending.push_back(child);
            }
            if (!inRam(r32(ram, kDirtyList), 8u))
                return false;

            if (frames.size() <= 8u) // a scene of loose parts comes here for each of them (185 ms in September): sorting the nodes takes longer
            {
                for (const uint32_t frame : frames)
                {
                    const uint32_t id = r32(ram, frame + plugin);
                    for (uint32_t node = nodes, end = nodes + 16u * std::max(count, 0); node != end; node += 16u)
                        if (r32(ram, node) == id)
                            w32(ram, node + 0xCu, frame);
                    markDirty(ram, frame);
                }
                SET_GPR_U32(ctx, 2, top);
                return true;
            }
            static std::vector<std::pair<uint32_t, uint32_t>> ids; // node id, address of the node
            ids.clear();
            for (int32_t i = 0; i < count; ++i)
                ids.emplace_back(r32(ram, nodes + 16u * i), nodes + 16u * i);
            std::sort(ids.begin(), ids.end());
            for (const uint32_t frame : frames)
            {
                const uint32_t id = r32(ram, frame + plugin);
                for (auto it = std::lower_bound(ids.begin(), ids.end(), std::make_pair(id, 0u)); it != ids.end() && it->first == id; ++it)
                    w32(ram, it->second + 0xCu, frame);
                markDirty(ram, frame);
            }
            SET_GPR_U32(ctx, 2, top);
            return true;
        }

        void attachHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kAttach && attach(ram, ctx))
            {
                ++g_attached;
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            ++g_attachGuest;
            g_attach(ram, ctx, runtime);
        }

        // True when no triangle of the sector uses the texture.
        bool sectorWithoutTexture(const uint8_t *ram, R5900Context *ctx)
        {
            const uint32_t sector = getRegU32(ctx, 4), data = getRegU32(ctx, 5);
            if (!inRam(sector, 0x88u) || !inRam(data, 0x1Cu) || r32(ram, data + 0x18u) != kIsTexture)
                return false;
            uint16_t count;
            std::memcpy(&count, ram + sector + 0x84u, sizeof(count));
            if (count == 0u)
                return true;
            const uint32_t triangles = r32(ram, sector + 4u), world = r32(ram, data + 4u), texture = r32(ram, data + 8u);
            if (!inRam(triangles, 8u * count) || !inRam(world, 0x14u))
                return false;
            const uint32_t materials = r32(ram, world + 0x10u);
            uint32_t lastIndex = ~0u;
            for (uint32_t i = 0u; i < count; ++i)
            {
                uint16_t index;
                std::memcpy(&index, ram + triangles + 8u * i + 6u, sizeof(index));
                if (index == lastIndex) // neighbours usually share the material
                    continue;
                lastIndex = index;
                if (!inRam(materials + 4u * index, 4u))
                    return false;
                const uint32_t material = r32(ram, materials + 4u * index);
                if (!inRam(material, 4u) || r32(ram, material) == texture)
                    return false;
            }
            return true;
        }

        void mipmapHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kMipmapSector && sectorWithoutTexture(ram, ctx))
            {
                ++g_sectorsSkipped;
                SET_GPR_U32(ctx, 2, getRegU32(ctx, 4));
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            ++g_sectorsGuest;
            g_mipmap(ram, ctx, runtime);
        }

        // All textures of a world at once (0x4BCBF0 world, camera): the K the GS would choose their mipmaps by, from the size of every
        // triangle on the screen and in the texture. 87 ms in one frame at the start of every fight. Nothing here draws with it, and
        // no guest code reads it but the one that hands it to the GS.
        void mipmapWorldHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc != kMipmapWorld)
                return g_mipmapWorld(ram, ctx, runtime);
            ++g_worldsSkipped;
            SET_GPR_U32(ctx, 2, 0u);
            ctx->pc = getRegU32(ctx, 31);
        }
    }

    bool materialAlphaKey(const uint8_t *ram, uint32_t material, int &key)
    {
        return alphaKey(ram, material, key);
    }

    bool install(PS2Runtime &runtime)
    {
        const char *option = std::getenv("P3FES_NATIVE_SETUP");
        if (option && *option == '0')
            return false;
        const auto hook = [&runtime](uint32_t entry, GuestFunction replacement, GuestFunction &original) {
            const auto current = runtime.lookupFunction(entry);
            if (!current || current == replacement)
                return current != nullptr;
            original = current;
            return runtime.replaceFunction(entry, replacement);
        };
        const bool attachOk = hook(kAttach, &attachHook, g_attach), mipmapOk = hook(kMipmapSector, &mipmapHook, g_mipmap);
        if (const char *mipmaps = std::getenv("P3FES_MIPMAP_K"); !(mipmaps && *mipmaps == '1'))
            hook(kMipmapWorld, &mipmapWorldHook, g_mipmapWorld);
        const bool compareOk = hook(kCompare, &compareHook, g_compare), reorderOk = hook(kReorder, &reorderHook, g_reorder);
        return attachOk && mipmapOk && compareOk && reorderOk;
    }

    void logCounters()
    {
        if (g_attach)
            std::fprintf(stderr, "[p3fes-setup] attach native=%llu guest=%llu | mipmap worlds skipped=%llu sectors skipped=%llu guest=%llu\n",
                         g_attached, g_attachGuest, g_worldsSkipped, g_sectorsSkipped, g_sectorsGuest);
        if (g_compare || g_reorder)
            std::fprintf(stderr, "[p3fes-setup] compare calls=%llu hits=%llu guest=%llu | reorder calls=%llu hits=%llu guest=%llu\n",
                         g_sortCounts.calls, g_sortCounts.hits, g_sortCounts.guest,
                         g_meshCounts.calls, g_meshCounts.hits, g_meshCounts.guest);
    }
}
