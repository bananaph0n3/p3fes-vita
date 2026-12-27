#include "p3fes_native_loading.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_memory.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace p3fes_native_loading
{
    namespace
    {
        using GuestFunction = PS2Runtime::RecompiledFunction;
        constexpr uint32_t kMalloc = 0x00191AF0u, kTmxRaster = 0x0021EC40u;
        constexpr uint32_t kCreate = 0x004CE0F0u, kLockPalette = 0x004CDF30u, kUnlockPalette = 0x004CDE40u, kLock = 0x004CE200u,
                           kUnlock = 0x004CDE00u;
        constexpr uint32_t kMaxBlocks = 4096u;
        constexpr unsigned kPasses = 3u; // over the unsorted table, before sorting it
        GuestFunction g_malloc = nullptr, g_tmx = nullptr;
        unsigned long long g_mallocs = 0, g_sorted = 0, g_mallocGuest = 0, g_textures = 0, g_textureBytes = 0, g_textureGuest = 0;

        uint32_t r32(const uint8_t *ram, uint32_t address)
        {
            uint32_t value;
            std::memcpy(&value, ram + address, sizeof(value));
            return value;
        }

        void w32(uint8_t *ram, uint32_t address, uint32_t value) { std::memcpy(ram + address, &value, sizeof(value)); }

        bool inRam(uint32_t address, uint64_t size)
        {
            return address >= 0x1000u && !(address & 3u) && address < PS2_RAM_SIZE && size <= PS2_RAM_SIZE - address;
        }

        bool overlaps(uint32_t a, uint32_t n, uint32_t b, uint32_t m) { return a < b + m && b < a + n; }

        constexpr uint32_t kKeyRead = 0x4F8560;
        GuestFunction g_keyRead = nullptr;
        unsigned long long g_reads{}, g_keys{}, g_short{}, g_other{}, g_readGuest{};

        bool readKeys(uint8_t *ram, R5900Context *ctx)
        {
            const uint32_t stream = getRegU32(ctx, 4), anim = getRegU32(ctx, 5), sp = getRegU32(ctx, 29);
            if (!inRam(stream, 24) || !inRam(anim, 24) || !inRam(sp - 0x200, 0x200) || (sp & 15))
                return false;
            if (r32(ram, stream) != 3)
            {
                ++g_other;
                return false;
            }
            const uint32_t pos = r32(ram, stream + 12), size = r32(ram, stream + 16), base = r32(ram, stream + 20);
            const uint32_t count = r32(ram, anim + 4), keys = r32(ram, anim + 16), tail = r32(ram, anim + 20);
            // All three typed helpers call RwStreamRead. On a short read it can set
            // the RW error and copy a partial field. Leave the entire call to it.
            if (count > PS2_RAM_SIZE / 24 || pos > size || base < 0x1000 || base >= PS2_RAM_SIZE ||
                size > PS2_RAM_SIZE - base || (count && !inRam(keys, 24 * count)) || !inRam(tail, 24))
                return false;
            const uint32_t bytes = 22 * count + 24, src = base + pos;
            if (bytes > size - pos)
            {
                ++g_short;
                return false;
            }
            struct Range { uint32_t address, length; };
            const Range ranges[] = {{stream, 24}, {anim, 24}, {src, bytes}, {keys, 24 * count}, {tail, 24}, {sp - 0x200, 0x200}};
            for (const auto &r : ranges)
                for (const auto *p = ranges; p != &r; ++p)
                    if (r.length && p->length && overlaps(r.address, r.length, p->address, p->length))
                        return false;

            // The serialized previous-key offset is unsigned and may be unaligned.
            // Keep the two padding bytes at the end of each destination untouched.
            uint32_t in = src;
            for (uint32_t i = 0, out = keys; i < count; ++i, in += 22, out += 24)
            {
                std::memcpy(ram + out + 4, ram + in, 18);
                w32(ram, out, keys + (r32(ram, in + 18) / 24u) * 24u);
            }
            std::memcpy(ram + tail, ram + in, 24);
            w32(ram, stream + 12, pos + bytes);
            SET_GPR_U64(ctx, 2, GPR_U64(ctx, 5));
            ctx->pc = getRegU32(ctx, 31);
            ++g_reads;
            g_keys += count;
            return true;
        }

        void keyHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kKeyRead && readKeys(ram, ctx))
                return;
            ++g_readGuest;
            g_keyRead(ram, ctx, runtime);
        }

        bool allocate(uint8_t *ram, R5900Context *ctx)
        {
            const uint32_t gp = getRegU32(ctx, 28);
            if (gp < 0x5000u || gp >= PS2_RAM_SIZE || (gp & 3u))
                return false;
            const uint32_t table = r32(ram, gp - 0x4CA4u), count = r32(ram, gp - 0x4CACu), end = r32(ram, gp - 0x4CA8u);
            const uint32_t asked = getRegU32(ctx, 4), size = (asked + 15u) & ~15u;
            if (count == 0u || count > kMaxBlocks || !inRam(table, uint64_t(count) * 8u) || end > PS2_RAM_SIZE || asked == 0u || size == 0u ||
                size >= PS2_RAM_SIZE)
                return false;
            const uint32_t first = table + count * 8u;
            uint32_t place = first, slot = count;
            // In the table's own order, which finds a free place at once while the heap is tidy.
            bool found = false;
            for (unsigned pass = 0u; pass < kPasses && !found; ++pass)
            {
                found = true;
                for (uint32_t i = 0u; i < count; ++i)
                {
                    const uint32_t bytes = r32(ram, table + i * 8u + 4u);
                    if (bytes == 0u)
                    {
                        slot = std::min(slot, i);
                        continue;
                    }
                    const uint32_t start = r32(ram, table + i * 8u);
                    if (start >= PS2_RAM_SIZE || bytes > PS2_RAM_SIZE)
                        return false;
                    if (start < place + size && place < start + bytes)
                    {
                        place = start + bytes;
                        found = false;
                    }
                }
            }
            if (slot == count)
                return false; // the guest reports a full table
            if (!found)
            {
                static uint64_t blocks[kMaxBlocks]; // start in the upper half: only the game thread allocates
                uint32_t used = 0u;
                for (uint32_t i = 0u; i < count; ++i)
                {
                    const uint32_t start = r32(ram, table + i * 8u), bytes = r32(ram, table + i * 8u + 4u);
                    if (bytes != 0u && start + bytes > place)
                        blocks[used++] = uint64_t(start) << 32u | (start + bytes);
                }
                std::sort(blocks, blocks + used);
                for (uint32_t i = 0u; i < used && uint32_t(blocks[i] >> 32u) < place + size; ++i)
                    place = std::max(place, uint32_t(blocks[i]));
                ++g_sorted;
            }
            if (place + size >= end)
                return false; // the guest prints its tasks and stops
            w32(ram, table + slot * 8u, place);
            w32(ram, table + slot * 8u + 4u, size);
            SET_GPR_U32(ctx, 2, place);
            ctx->pc = getRegU32(ctx, 31);
            return true;
        }

        void mallocHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kMalloc && allocate(ram, ctx))
            {
                ++g_mallocs;
                return;
            }
            ++g_mallocGuest;
            g_malloc(ram, ctx, runtime);
        }

        // Runs the function up to its last call. False: nothing was changed.
        bool createRaster(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t header = getRegU32(ctx, 4), frame = getRegU32(ctx, 29) - 0x70u;
            if (!inRam(header, 0x40u) || !inRam(frame, 0x70u) || (frame & 15u))
                return false;
            uint32_t depth = 0u, flags = 0u;
            switch (ram[header + 0x16u])
            {
            case 0x2C: case 0x24: case 0x14: depth = 4u; flags = 0x4504u; break;
            case 0x1B: case 0x13: depth = 8u; flags = 0x2504u; break;
            case 0x01: depth = 24u; flags = 0x604u; break;
            case 0x00: depth = 32u; flags = 0x504u; break;
            default: return false; // 16 bit: the guest reports an error
            }
            const uint32_t width = ram[header + 0x12u] | ram[header + 0x13u] << 8u, height = ram[header + 0x14u] | ram[header + 0x15u] << 8u;
            const uint32_t palette = depth == 8u ? 1024u : depth == 4u ? 64u : 0u;
            const uint32_t pixels = header + 0x40u + ram[header + 0x10u] * palette;
            const uint64_t row = depth == 4u ? uint64_t(width >> 3u) * 4u : uint64_t(width) * (depth / 8u), bytes = row * height;
            if (!inRam(header + 0x40u, palette) || !inRam(pixels, bytes) || overlaps(frame, 0x70u, header, 0x40u))
                return false;

            // The guest's frame and registers, so that it can take over behind any of the calls.
            for (unsigned i = 0u; i < 6u; ++i)
                std::memcpy(ram + frame + 16u * i, ctx->r + 16u + i, 16u);
            std::memcpy(ram + frame + 0x60u, ctx->r + 31, 8u);
            SET_GPR_U32(ctx, 29, frame);
            SET_GPR_U32(ctx, 16, pixels);
            SET_GPR_U32(ctx, 17, palette != 0u ? 1u : 0u);
            if (palette != 0u)
                SET_GPR_U32(ctx, 18, header + 0x40u);
            SET_GPR_U32(ctx, 19, depth);
            SET_GPR_U32(ctx, 21, header);
            const auto call = [&](uint32_t target, uint32_t from) {
                SET_GPR_U32(ctx, 31, from + 8u);
                return runtime->dispatchGuestBranch(ram, ctx, target, from, from + 8u, PS2Runtime::GuestBranchKind::DirectCall, "JAL");
            };
            // Where a locked raster can be written in one go. Otherwise the guest continues behind the lock.
            const auto writable = [&](uint32_t to, uint32_t from, uint64_t size) {
                return inRam(to, size) && !overlaps(to, uint32_t(size), from, uint32_t(size)) && !overlaps(to, uint32_t(size), frame, 0x70u) &&
                       !overlaps(to, uint32_t(size), header, 0x40u);
            };
            SET_GPR_U32(ctx, 4, width);
            SET_GPR_U32(ctx, 5, height);
            SET_GPR_U32(ctx, 6, depth);
            SET_GPR_U32(ctx, 7, flags);
            if (!call(kCreate, 0x21EE1Cu))
                return true;
            const uint32_t raster = getRegU32(ctx, 2);
            SET_GPR_U32(ctx, 20, raster);
            if (palette != 0u)
            {
                SET_GPR_U32(ctx, 4, raster);
                SET_GPR_U32(ctx, 5, 1u);
                if (!call(kLockPalette, 0x21EE3Cu))
                    return true;
                if (!writable(getRegU32(ctx, 2), header + 0x40u, palette))
                {
                    g_tmx(ram, ctx, runtime);
                    return true;
                }
                std::memcpy(ram + getRegU32(ctx, 2), ram + header + 0x40u, palette);
                SET_GPR_U32(ctx, 4, raster);
                if (!call(kUnlockPalette, 0x21EEC8u))
                    return true;
            }
            SET_GPR_U32(ctx, 4, raster);
            SET_GPR_U32(ctx, 5, 0u);
            SET_GPR_U32(ctx, 6, 1u);
            if (!call(kLock, 0x21EEDCu))
                return true;
            if (!writable(getRegU32(ctx, 2), pixels, bytes))
            {
                g_tmx(ram, ctx, runtime);
                return true;
            }
            std::memcpy(ram + getRegU32(ctx, 2), ram + pixels, bytes);
            g_textureBytes += bytes;
            SET_GPR_U32(ctx, 4, raster);
            if (call(kUnlock, 0x21F084u))
                g_tmx(ram, ctx, runtime); // 0x21F08C: the result and the frame
            return true;
        }

        void tmxHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kTmxRaster && createRaster(ram, ctx, runtime))
            {
                ++g_textures;
                return;
            }
            ++g_textureGuest;
            g_tmx(ram, ctx, runtime);
        }
    }

    bool install(PS2Runtime &runtime)
    {
        const char *option = std::getenv("P3FES_NATIVE_LOADING");
        if (option && *option == '0')
            return false;
        const auto hook = [&runtime](uint32_t entry, GuestFunction replacement, GuestFunction &original) {
            const auto current = runtime.lookupFunction(entry);
            if (!current || current == replacement)
                return current != nullptr;
            original = current;
            return runtime.replaceFunction(entry, replacement);
        };
        const bool mallocOk = hook(kMalloc, &mallocHook, g_malloc), tmxOk = hook(kTmxRaster, &tmxHook, g_tmx);
        const char *keys = std::getenv("P3FES_NATIVE_KEYFRAMES");
        const bool keyOk = (keys && *keys == '0') || hook(kKeyRead, keyHook, g_keyRead);
        return mallocOk && tmxOk && keyOk;
    }

    void logCounters()
    {
        if (g_keyRead)
            std::fprintf(stderr, "[p3fes-loading] key reads=%llu keys=%llu guest=%llu short=%llu otherStream=%llu\n",
                         g_reads, g_keys, g_readGuest, g_short, g_other);
        if (g_malloc || g_tmx)
            std::fprintf(stderr, "[p3fes-loading] malloc native=%llu sorted=%llu guest=%llu | textures native=%llu bytes=%llu guest=%llu\n", g_mallocs,
                         g_sorted, g_mallocGuest, g_textures, g_textureBytes, g_textureGuest);
    }
}
