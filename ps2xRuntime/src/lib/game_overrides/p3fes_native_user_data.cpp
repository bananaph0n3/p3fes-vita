#include "p3fes_native_user_data.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_memory.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace p3fes_native_user_data
{
    namespace
    {
        using GuestFunction = PS2Runtime::RecompiledFunction;
        constexpr uint32_t kGetInt = 0x1A6400u, kHasData = 0x1A64F0u;
        GuestFunction g_getInt = nullptr, g_hasData = nullptr;
        bool g_verify = false, g_off = false;
        unsigned long long g_native = 0, g_fallback = 0, g_ok = 0, g_bad = 0, g_unwound = 0;

        bool word(uint32_t address)
        {
            return address && !(address & 3u) && address <= PS2_RAM_SIZE - 4u;
        }

        uint32_t r32(const uint8_t *ram, uint32_t address)
        {
            uint32_t value;
            std::memcpy(&value, ram + address, sizeof(value));
            return value;
        }

        const uint8_t *endOfName(const uint8_t *ram, uint32_t address)
        {
            if (!address || address >= PS2_RAM_SIZE)
                return nullptr;
            return static_cast<const uint8_t *>(std::memchr(ram + address, 0, PS2_RAM_SIZE - address));
        }

        bool lookup(const uint8_t *ram, uint32_t gp, uint32_t material, uint32_t key, bool integer, int32_t &result)
        {
            if (!word(gp) || gp <= 0x4510u || !word(material))
                return false;
            const uint32_t offset = r32(ram, gp - 0x4510u);
            if (offset > PS2_RAM_SIZE - material || !word(material + offset))
                return false;
            const uint32_t plugin = material + offset;
            const auto end = endOfName(ram, key);
            if (!end || plugin > PS2_RAM_SIZE - 8u)
                return false;
            result = 0;
            const int32_t total = static_cast<int32_t>(r32(ram, plugin));
            if (total <= 0)
                return true;
            const uint32_t base = r32(ram, plugin + 4u);
            if (!word(base) || static_cast<uint32_t>(total) > (PS2_RAM_SIZE - base) / 16u)
                return false;

            // 0x48EE80 counts populated slots. 0x48EED0 indexes by physical slot and returns
            // null at total, unreachable here since count <= total and neither lookup writes.
            uint32_t count = 0u;
            for (int32_t i = 0; i < total; ++i)
            {
                const uint32_t data = r32(ram, base + 16u * i + 12u);
                if (data && !word(data))
                    return false;
                count += data != 0u;
            }
            for (uint32_t i = 0; i < count; ++i)
            {
                const uint32_t slot = base + 16u * i, name = r32(ram, slot);
                const uint32_t size = static_cast<uint32_t>(end - (ram + key)) + 1u; // with its end
                if (!name || name > PS2_RAM_SIZE - size)
                    return false;
                uint32_t same = 0u;
                while (same < size && ram[name + same] == ram[key + same])
                    ++same;
                if (same != size)
                    continue;
                if (!integer)
                {
                    result = 1;
                    break;
                }
                if (r32(ram, slot + 4u) != 1u)
                    continue;
                const uint32_t data = r32(ram, slot + 12u);
                if (!data)
                    return false;
                result = static_cast<int32_t>(r32(ram, data));
                break;
            }
            return true;
        }

        template<uint32_t Entry>
        void run(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const auto original = Entry == kGetInt ? g_getInt : g_hasData;
            int32_t value;
            if (!ctx || !ram || ctx->pc != Entry || g_off || !lookup(ram, getRegU32(ctx, 28), getRegU32(ctx, 4), getRegU32(ctx, 5), Entry == kGetInt, value))
            {
                ++g_fallback;
                original(ram, ctx, runtime);
                return;
            }
            const uint32_t ra = getRegU32(ctx, 31);
            if (!g_verify)
            {
                ++g_native;
                SET_GPR_S32(ctx, 2, value);
                ctx->pc = ra;
                return;
            }
            original(ram, ctx, runtime);
            if (ctx->pc != ra)
                ++g_unwound;
            else
                ++(GPR_S64(ctx, 2) == value ? g_ok : g_bad);
        }
    }

    namespace
    {
        // Atomic: +0x18 geometry. Geometry: +8 flags, +0x20 materials, +0x24 how many. Material: +4 red, green, blue, alpha.
        struct Materials
        {
            uint32_t geometry = 0u, list = 0u, count = 0u;
            bool read(const uint8_t *ram, uint32_t atomic)
            {
                return word(atomic) && word(atomic + 0x18u) && readGeometry(ram, r32(ram, atomic + 0x18u));
            }
            bool readGeometry(const uint8_t *ram, uint32_t address)
            {
                if (!word(geometry = address) || geometry > PS2_RAM_SIZE - 0x28u)
                    return false;
                list = r32(ram, geometry + 0x20u);
                count = r32(ram, geometry + 0x24u);
                if (count > 4096u || (count != 0u && (!word(list) || list > PS2_RAM_SIZE - 4u * count)))
                    return false;
                for (uint32_t i = 0; i < count; ++i)
                    if (!word(material(ram, i)) || material(ram, i) > PS2_RAM_SIZE - 8u)
                        return false;
                return true;
            }
            uint32_t material(const uint8_t *ram, uint32_t i) const { return r32(ram, list + 4u * i); }
        };

        float real(const uint8_t *ram, uint32_t address)
        {
            float value;
            std::memcpy(&value, ram + address, 4u);
            return value;
        }

        constexpr uint32_t kOwnColour = 0x69ABA0u, kFieldColour = 0x678C60u, kFieldColourKept = 0x678F90u; // names of user data

        // 0x315F50 (atomic, {colour, flags}): the material's own colour, kept as user data, times a colour. Flag 1: the alpha
        // is the colour's alone.
        bool tint(uint8_t *ram, R5900Context *ctx)
        {
            const uint32_t atomic = getRegU32(ctx, 4), order = getRegU32(ctx, 5), gp = getRegU32(ctx, 28);
            Materials materials;
            if (!word(order) || order > PS2_RAM_SIZE - 8u || !word(gp) || gp < 0x8000u || !materials.read(ram, atomic))
                return false;
            const uint32_t colour = r32(ram, order);
            if (colour == 0u || colour > PS2_RAM_SIZE - 4u)
                return false;
            const float unit = real(ram, gp - 0x7DE8u);
            const bool ownAlpha = (ram[order + 4u] & 1u) == 0u;
            float by[4];
            for (int c = 0; c < 4; ++c)
                by[c] = unit * static_cast<float>(ram[colour + c]);
            constexpr uint32_t kMax = 64u;
            uint8_t out[kMax][4];
            if (materials.count > kMax || !(unit > 0.0f && unit < 1.0f))
                return false;
            for (uint32_t i = 0; i < materials.count; ++i)
            {
                int32_t own = 0;
                if (!lookup(ram, gp, materials.material(ram, i), kOwnColour, true, own))
                    return false;
                const uint32_t bits = static_cast<uint32_t>(own);
                const uint8_t of[4]{static_cast<uint8_t>(bits >> 16u), static_cast<uint8_t>(bits >> 8u), static_cast<uint8_t>(bits), static_cast<uint8_t>(bits >> 24u)};
                for (int c = 0; c < 4; ++c)
                {
                    const float share = c < 3 || ownAlpha ? unit * static_cast<float>(of[c]) * by[c] : by[c];
                    out[i][c] = static_cast<uint8_t>(static_cast<int32_t>(0.5f + 255.0f * share));
                }
            }
            const uint32_t flags = r32(ram, materials.geometry + 8u) | 0x40u;
            std::memcpy(ram + materials.geometry + 8u, &flags, 4u);
            for (uint32_t i = 0; i < materials.count; ++i)
                std::memcpy(ram + materials.material(ram, i) + 4u, out[i], 4u);
            SET_GPR_U32(ctx, 2, atomic);
            return true;
        }

        // 0x1A7910 (atomic, four factors): the colour a field material had at first, kept as user data, times the factors.
        bool fade(uint8_t *ram, R5900Context *ctx)
        {
            const uint32_t gp = getRegU32(ctx, 28), factors = getRegU32(ctx, 5);
            Materials materials;
            if (!word(factors) || factors > PS2_RAM_SIZE - 16u || !materials.read(ram, getRegU32(ctx, 4)))
                return false;
            float by[4];
            std::memcpy(by, ram + factors, 16u);
            for (float f : by)
                if (!(f >= 0.0f && f < 1000.0f))
                    return false;
            for (uint32_t i = 0; i < materials.count; ++i)
            {
                const uint32_t material = materials.material(ram, i);
                int32_t kept = 0, first = 0;
                if (!lookup(ram, gp, material, kFieldColourKept, false, kept) || !kept || !lookup(ram, gp, material, kFieldColour, true, first))
                    return false; // the guest keeps the colour first, and does all of them again with the same result
                const uint32_t bits = static_cast<uint32_t>(first);
                const uint8_t of[4]{static_cast<uint8_t>(bits >> 16u), static_cast<uint8_t>(bits >> 8u), static_cast<uint8_t>(bits), static_cast<uint8_t>(bits >> 24u)};
                for (int c = 0; c < 4; ++c)
                {
                    const int32_t value = static_cast<int32_t>(static_cast<float>(of[c]) * by[c]);
                    ram[material + 4u + c] = static_cast<uint8_t>(value < 256 ? value : 255);
                }
            }
            return true;
        }

        // 0x4932C0 RpGeometryForAllMaterials (geometry, callback, data) with the callback 0x1A74B0: is any material opaque?
        constexpr uint32_t kForAllMaterials = 0x4932C0u, kIsOpaque = 0x1A74B0u;
        GuestFunction g_forAll = nullptr;
        void forAllMaterials(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t geometry = getRegU32(ctx, 4), flag = getRegU32(ctx, 6);
            Materials materials;
            if (ctx->pc != kForAllMaterials || getRegU32(ctx, 5) != kIsOpaque || g_off || g_verify || !word(flag) ||
                !materials.readGeometry(ram, geometry))
                return g_forAll(ram, ctx, runtime);
            for (uint32_t i = 0; i < materials.count; ++i)
                if (ram[materials.material(ram, i) + 7u] == 0xFFu)
                {
                    constexpr uint32_t yes = 1u;
                    std::memcpy(ram + flag, &yes, 4u);
                    break;
                }
            SET_GPR_U32(ctx, 2, geometry);
            ctx->pc = getRegU32(ctx, 31);
        }

        GuestFunction g_tint = nullptr, g_fade = nullptr;
        unsigned long long g_tinted = 0, g_faded = 0, g_coloursGuest = 0;
        template <uint32_t Entry, bool (*Native)(uint8_t *, R5900Context *)>
        void colours(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            constexpr bool tinting = Entry == 0x315F50u;
            if (ctx->pc != Entry || g_off || g_verify || !Native(ram, ctx))
            {
                ++g_coloursGuest;
                return (tinting ? g_tint : g_fade)(ram, ctx, runtime);
            }
            ++(tinting ? g_tinted : g_faded);
            ctx->pc = getRegU32(ctx, 31);
        }
    }

    bool fadeColours(uint8_t *ram, R5900Context *ctx)
    {
        if (g_off || g_verify || !fade(ram, ctx))
            return false;
        ++g_faded;
        return true;
    }

    int anyOpaque(const uint8_t *ram, uint32_t geometry)
    {
        Materials materials;
        if (g_off || g_verify || !materials.readGeometry(ram, geometry))
            return -1;
        for (uint32_t i = 0; i < materials.count; ++i)
            if (ram[materials.material(ram, i) + 7u] == 0xFFu)
                return 1;
        return 0;
    }

    bool install(PS2Runtime &runtime)
    {
        const char *option = std::getenv("P3FES_NATIVE_USER_DATA");
        if (option && *option == '0')
            return false;
        g_verify = option && std::strcmp(option, "verify") == 0;
        const auto hook = [&runtime](uint32_t entry, GuestFunction replacement, GuestFunction &original) {
            const auto current = runtime.lookupFunction(entry);
            if (!current || current == replacement)
                return current != nullptr;
            original = current;
            return runtime.replaceFunction(entry, replacement);
        };
        const bool both = hook(kGetInt, &run<kGetInt>, g_getInt) && hook(kHasData, &run<kHasData>, g_hasData);
        return hook(0x315F50u, &colours<0x315F50u, &tint>, g_tint) && hook(0x1A7910u, &colours<0x1A7910u, &fade>, g_fade) &&
               hook(kForAllMaterials, &forAllMaterials, g_forAll) && both;
    }

    void setMode(int mode)
    {
        g_off = mode == 0;
        g_verify = mode == 2;
    }

    void logCounters()
    {
        if (g_getInt)
            std::fprintf(stderr, "[p3fes-user-data] native=%llu fallback=%llu verify ok=%llu bad=%llu unwound=%llu | tinted=%llu faded=%llu guest=%llu\n",
                         g_native, g_fallback, g_ok, g_bad, g_unwound, g_tinted, g_faded, g_coloursGuest);
    }
}
