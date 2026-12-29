#include "ps2_disc_code.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <vector>

namespace
{
    struct Sum
    {
        uint32_t begin, size, sum;
    };
    constexpr Sum kSums[] = {
#include "p3fes_program_sums.inc"
    };
    // The films are played by the port itself (with the subtitles of the disc), so what a translation changed in them is not needed:
    // H_SfdPlay_UpdateTask, H_SfdPlayCmd_MOVIE_SYNC, op_root (leaves the subtitles), _doCSC2, _sceMpegCscStoreRefImage.
    constexpr uint32_t kOwnFilms[] = {0x10A860u, 0x10BF40u, 0x265030u, 0x501C38u, 0x501DF8u};

    struct Range
    {
        uint32_t begin, end;
    };
    std::vector<Range> g_changed; // by address
    Range g_added{0u, 0u};        // where functions of the translation's own can be

    uint32_t word(const uint8_t *rdram, uint32_t address)
    {
        uint32_t value;
        std::memcpy(&value, rdram + (address & PS2_RAM_MASK), 4u);
        return value;
    }

    uint32_t sumOf(const uint8_t *rdram, uint32_t address, uint32_t size)
    {
        uint32_t sum = 0x811C9DC5u;
        for (uint32_t i = 0u; i < size; i += 4u)
        {
            sum = (sum ^ word(rdram, address + i)) * 0x01000193u;
            sum ^= sum >> 15;
        }
        return sum;
    }

    bool rangeOf(uint32_t pc, Range &range)
    {
        if (pc >= g_added.begin && pc < g_added.end)
        {
            range = g_added;
            return true;
        }
        const auto after = std::upper_bound(g_changed.begin(), g_changed.end(), pc, [](uint32_t at, const Range &r) { return at < r.begin; });
        if (after == g_changed.begin() || pc >= (after - 1)->end)
            return false;
        range = *(after - 1);
        return true;
    }

    void divide(uint32_t a, uint32_t b, bool isSigned, uint64_t &lo, uint64_t &hi)
    {
        const auto wide = [](uint32_t v) { return static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(v))); };
        const int32_t x = static_cast<int32_t>(a), y = static_cast<int32_t>(b);
        if (b == 0u)
            lo = isSigned && x < 0 ? 1ull : ~0ull, hi = wide(a);
        else if (!isSigned)
            lo = wide(a / b), hi = wide(a % b);
        else if (y == -1 && x == INT32_MIN)
            lo = wide(a), hi = 0u;
        else
            lo = wide(static_cast<uint32_t>(x / y)), hi = wide(static_cast<uint32_t>(x % y));
    }

#define DO(...)              \
    {                        \
        if constexpr (run)   \
        {                    \
            __VA_ARGS__;     \
        }                    \
        return true;         \
    }
    template <bool run>
    bool fpu(R5900Context *ctx, uint32_t code)
    {
        const uint32_t kind = code >> 21 & 31u, ft = code >> 16 & 31u, fs = code >> 11 & 31u, fd = code >> 6 & 31u, fn = code & 63u;
        float *const f = ctx->f;
        const auto compare = [&](bool is) { ctx->fcr31 = is ? (ctx->fcr31 | 0x800000u) : (ctx->fcr31 & ~0x800000u); };
        const auto put = [&](int32_t v) { std::memcpy(&f[fd], &v, 4u); };
        switch (kind)
        {
        case 0x00: DO(uint32_t bits; std::memcpy(&bits, &f[fs], 4u); SET_GPR_U32(ctx, ft, bits))
        case 0x02: DO(SET_GPR_U32(ctx, ft, fs == 31u ? ctx->fcr31 : 0u))
        case 0x04: DO(const uint32_t bits = GPR_U32(ctx, ft); std::memcpy(&f[fs], &bits, 4u))
        case 0x06: DO(if (fs == 31u) ctx->fcr31 = GPR_U32(ctx, ft) & 0x0183FFFFu)
        case 0x14:
            if (fn == 0x20u) DO(int32_t v; std::memcpy(&v, &f[fs], 4u); f[fd] = FPU_CVT_S_W(v))
            return false;
        case 0x10:
            switch (fn)
            {
            case 0x00: DO(f[fd] = FPU_ADD_S(f[fs], f[ft]))
            case 0x01: DO(f[fd] = FPU_SUB_S(f[fs], f[ft]))
            case 0x02: DO(f[fd] = FPU_MUL_S(f[fs], f[ft]))
            case 0x03: DO(f[fd] = ps2FpuDivide(ctx->fcr31, f[fs], f[ft]))
            case 0x04: DO(f[fd] = ps2FpuSqrt(ctx->fcr31, f[ft]))
            case 0x05: DO(f[fd] = FPU_ABS_S(f[fs]))
            case 0x06: DO(f[fd] = FPU_MOV_S(f[fs]))
            case 0x07: DO(f[fd] = FPU_NEG_S(f[fs]))
            case 0x16: DO(f[fd] = ps2FpuRsqrt(ctx->fcr31, f[fs], f[ft]))
            case 0x18: DO(FPU_SET_ACC(ctx, FPU_ADD_S(f[fs], f[ft])))
            case 0x19: DO(FPU_SET_ACC(ctx, FPU_SUB_S(f[fs], f[ft])))
            case 0x1A: DO(FPU_SET_ACC(ctx, FPU_MUL_S(f[fs], f[ft])))
            case 0x1C: DO(f[fd] = FPU_ADD_S(ctx->f_acc, FPU_MUL_S(f[fs], f[ft])))
            case 0x1D: DO(f[fd] = FPU_SUB_S(ctx->f_acc, FPU_MUL_S(f[fs], f[ft])))
            case 0x1E: DO(FPU_SET_ACC(ctx, FPU_ADD_S(ctx->f_acc, FPU_MUL_S(f[fs], f[ft]))))
            case 0x1F: DO(FPU_SET_ACC(ctx, FPU_SUB_S(ctx->f_acc, FPU_MUL_S(f[fs], f[ft]))))
            case 0x24: DO(put(FPU_CVT_W_S(f[fs])))
            case 0x28: DO(f[fd] = std::max(f[fs], f[ft]))
            case 0x29: DO(f[fd] = std::min(f[fs], f[ft]))
            case 0x30: DO(compare(false))
            case 0x32: DO(compare(FPU_C_EQ_S(f[fs], f[ft])))
            case 0x34:
            case 0x3C: DO(compare(FPU_C_LT_S(f[fs], f[ft])))
            case 0x36:
            case 0x3E: DO(compare(FPU_C_LE_S(f[fs], f[ft])))
            default: return false;
            }
        default: return false;
        }
    }

    template <bool run>
    bool media(R5900Context *ctx, uint32_t code)
    {
        const uint32_t rs = code >> 21 & 31u, rt = code >> 16 & 31u, rd = code >> 11 & 31u, sa = code >> 6 & 31u, fn = code & 63u;
#define PAIR(f) DO(SET_GPR_VEC(ctx, rd, f(GPR_VEC(ctx, rs), GPR_VEC(ctx, rt))))
#define SHIFT(f) DO(SET_GPR_VEC(ctx, rd, f(GPR_VEC(ctx, rt), _mm_cvtsi32_si128(static_cast<int>(sa)))))
        switch (fn)
        {
        case 0x10: DO(SET_GPR_U64(ctx, rd, ctx->hi1))
        case 0x11: DO(ctx->hi1 = GPR_U64(ctx, rs))
        case 0x12: DO(SET_GPR_U64(ctx, rd, ctx->lo1))
        case 0x13: DO(ctx->lo1 = GPR_U64(ctx, rs))
        case 0x18: DO(const int64_t r = (int64_t)GPR_S32(ctx, rs) * (int64_t)GPR_S32(ctx, rt); ctx->lo1 = (uint64_t)(int64_t)(int32_t)r;
                      ctx->hi1 = (uint64_t)(int64_t)(int32_t)(r >> 32); SET_GPR_S32(ctx, rd, (int32_t)r))
        case 0x19: DO(const uint64_t r = (uint64_t)GPR_U32(ctx, rs) * (uint64_t)GPR_U32(ctx, rt); ctx->lo1 = (uint64_t)(int64_t)(int32_t)r;
                      ctx->hi1 = (uint64_t)(int64_t)(int32_t)(r >> 32); SET_GPR_S32(ctx, rd, (int32_t)r))
        case 0x1A:
        case 0x1B: DO(divide(GPR_U32(ctx, rs), GPR_U32(ctx, rt), fn == 0x1Au, ctx->lo1, ctx->hi1))
        case 0x34: SHIFT(_mm_sll_epi16)
        case 0x36: SHIFT(_mm_srl_epi16)
        case 0x37: SHIFT(_mm_sra_epi16)
        case 0x3C: SHIFT(_mm_sll_epi32)
        case 0x3E: SHIFT(_mm_srl_epi32)
        case 0x3F: SHIFT(_mm_sra_epi32)
        case 0x08:
            switch (sa)
            {
            case 0x00: PAIR(PS2_PADDW)
            case 0x01: PAIR(PS2_PSUBW)
            case 0x02: PAIR(PS2_PCGTW)
            case 0x03: PAIR(PS2_PMAXW)
            case 0x04: PAIR(PS2_PADDH)
            case 0x05: PAIR(PS2_PSUBH)
            case 0x06: PAIR(PS2_PCGTH)
            case 0x07: PAIR(PS2_PMAXH)
            case 0x08: PAIR(PS2_PADDB)
            case 0x09: PAIR(PS2_PSUBB)
            case 0x0A: PAIR(PS2_PCGTB)
            case 0x12: PAIR(PS2_PEXTLW)
            case 0x13: PAIR(PS2_PPACW)
            case 0x16: PAIR(PS2_PEXTLH)
            case 0x17: PAIR(PS2_PPACH)
            case 0x1A: PAIR(PS2_PEXTLB)
            case 0x1B: PAIR(PS2_PPACB)
            default: return false;
            }
        case 0x28:
            switch (sa)
            {
            case 0x02: PAIR(PS2_PCEQW)
            case 0x03: PAIR(PS2_PMINW)
            case 0x07: PAIR(PS2_PMINH)
            case 0x10: PAIR(ps2_paddu32)
            case 0x11: PAIR(ps2_psubu32)
            case 0x12: PAIR(PS2_PEXTUW)
            case 0x16: PAIR(PS2_PEXTUH)
            case 0x18: PAIR(_mm_adds_epu8)
            case 0x19: PAIR(_mm_subs_epu8)
            case 0x1A: PAIR(PS2_PEXTUB)
            default: return false;
            }
        case 0x09:
            switch (sa)
            {
            case 0x0E: DO(SET_GPR_VEC(ctx, rd, _mm_unpacklo_epi64(GPR_VEC(ctx, rt), GPR_VEC(ctx, rs)))) // PCPYLD
            case 0x12: PAIR(PS2_PAND)
            case 0x13: PAIR(PS2_PXOR)
            default: return false;
            }
        case 0x29:
            switch (sa)
            {
            case 0x0E: DO(SET_GPR_VEC(ctx, rd, _mm_unpackhi_epi64(GPR_VEC(ctx, rs), GPR_VEC(ctx, rt)))) // PCPYUD
            case 0x12: PAIR(PS2_POR)
            case 0x13: PAIR(PS2_PNOR)
            case 0x1B: DO(const __m128i v = GPR_VEC(ctx, rt); SET_GPR_VEC(ctx, rd, _mm_shufflehi_epi16(_mm_shufflelo_epi16(v, 0), 0))) // PCPYH
            default: return false;
            }
        default: return false;
        }
#undef PAIR
#undef SHIFT
    }

    // One instruction that is no jump. False: not known here (`run` false: only asks). The meaning of each is the same as in the
    // translated code, see ps2xRecomp/src/lib/*_translator.cpp.
    template <bool run>
    bool step(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t code)
    {
        const uint32_t op = code >> 26, rs = code >> 21 & 31u, rt = code >> 16 & 31u, rd = code >> 11 & 31u, sa = code >> 6 & 31u, fn = code & 63u;
        const int32_t imm = static_cast<int16_t>(code);
        const uint32_t uimm = code & 0xFFFFu;
#define ADDRESS ADD32(GPR_U32(ctx, rs), imm)
        switch (op)
        {
        case 0x00:
            switch (fn)
            {
            case 0x00: DO(SET_GPR_S32(ctx, rd, (int32_t)SLL32(GPR_U32(ctx, rt), sa)))
            case 0x02: DO(SET_GPR_S32(ctx, rd, (int32_t)SRL32(GPR_U32(ctx, rt), sa)))
            case 0x03: DO(SET_GPR_S32(ctx, rd, SRA32(GPR_S32(ctx, rt), sa)))
            case 0x04: DO(SET_GPR_S32(ctx, rd, (int32_t)SLL32(GPR_U32(ctx, rt), GPR_U32(ctx, rs) & 0x1F)))
            case 0x06: DO(SET_GPR_S32(ctx, rd, (int32_t)SRL32(GPR_U32(ctx, rt), GPR_U32(ctx, rs) & 0x1F)))
            case 0x07: DO(SET_GPR_S32(ctx, rd, SRA32(GPR_S32(ctx, rt), GPR_U32(ctx, rs) & 0x1F)))
            case 0x0A: DO(if (GPR_U64(ctx, rt) == 0) SET_GPR_VEC(ctx, rd, GPR_VEC(ctx, rs)))
            case 0x0B: DO(if (GPR_U64(ctx, rt) != 0) SET_GPR_VEC(ctx, rd, GPR_VEC(ctx, rs)))
            case 0x0F: DO((void)0) // SYNC
            case 0x10: DO(SET_GPR_U64(ctx, rd, ctx->hi))
            case 0x11: DO(ctx->hi = GPR_U64(ctx, rs))
            case 0x12: DO(SET_GPR_U64(ctx, rd, ctx->lo))
            case 0x13: DO(ctx->lo = GPR_U64(ctx, rs))
            case 0x14: DO(SET_GPR_U64(ctx, rd, GPR_U64(ctx, rt) << (GPR_U32(ctx, rs) & 0x3F)))
            case 0x16: DO(SET_GPR_U64(ctx, rd, GPR_U64(ctx, rt) >> (GPR_U32(ctx, rs) & 0x3F)))
            case 0x17: DO(SET_GPR_S64(ctx, rd, GPR_S64(ctx, rt) >> (GPR_U32(ctx, rs) & 0x3F)))
            case 0x18: DO(const int64_t r = (int64_t)GPR_S32(ctx, rs) * (int64_t)GPR_S32(ctx, rt); ctx->lo = (uint64_t)(int64_t)(int32_t)r;
                          ctx->hi = (uint64_t)(int64_t)(int32_t)(r >> 32); SET_GPR_S32(ctx, rd, (int32_t)r))
            case 0x19: DO(const uint64_t r = (uint64_t)GPR_U32(ctx, rs) * (uint64_t)GPR_U32(ctx, rt); ctx->lo = (uint64_t)(int64_t)(int32_t)r;
                          ctx->hi = (uint64_t)(int64_t)(int32_t)(r >> 32); SET_GPR_S32(ctx, rd, (int32_t)r))
            case 0x1A:
            case 0x1B: DO(divide(GPR_U32(ctx, rs), GPR_U32(ctx, rt), fn == 0x1Au, ctx->lo, ctx->hi))
            case 0x20: // ADD and SUB: the game never lets them overflow
            case 0x21: DO(SET_GPR_S32(ctx, rd, (int32_t)ADD32(GPR_U32(ctx, rs), GPR_U32(ctx, rt))))
            case 0x22:
            case 0x23: DO(SET_GPR_S32(ctx, rd, (int32_t)SUB32(GPR_U32(ctx, rs), GPR_U32(ctx, rt))))
            case 0x24: DO(SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs) & GPR_U64(ctx, rt)))
            case 0x25: DO(SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs) | GPR_U64(ctx, rt)))
            case 0x26: DO(SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs) ^ GPR_U64(ctx, rt)))
            case 0x27: DO(SET_GPR_U64(ctx, rd, ~(GPR_U64(ctx, rs) | GPR_U64(ctx, rt))))
            case 0x28: DO(SET_GPR_U32(ctx, rd, ctx->sa))
            case 0x29: DO(ctx->sa = GPR_U32(ctx, rs) & 0x7F)
            case 0x2A: DO(SET_GPR_U64(ctx, rd, GPR_S64(ctx, rs) < GPR_S64(ctx, rt) ? 1 : 0))
            case 0x2B: DO(SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs) < GPR_U64(ctx, rt) ? 1 : 0))
            case 0x2C:
            case 0x2D: DO(SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs) + GPR_U64(ctx, rt)))
            case 0x2E:
            case 0x2F: DO(SET_GPR_U64(ctx, rd, GPR_U64(ctx, rs) - GPR_U64(ctx, rt)))
            case 0x38: DO(SET_GPR_U64(ctx, rd, GPR_U64(ctx, rt) << sa))
            case 0x3A: DO(SET_GPR_U64(ctx, rd, GPR_U64(ctx, rt) >> sa))
            case 0x3B: DO(SET_GPR_S64(ctx, rd, GPR_S64(ctx, rt) >> sa))
            case 0x3C: DO(SET_GPR_U64(ctx, rd, GPR_U64(ctx, rt) << (32 + sa)))
            case 0x3E: DO(SET_GPR_U64(ctx, rd, GPR_U64(ctx, rt) >> (32 + sa)))
            case 0x3F: DO(SET_GPR_S64(ctx, rd, GPR_S64(ctx, rt) >> (32 + sa)))
            default: return false;
            }
        case 0x01:
            if (rt == 0x18u) DO(ctx->sa = ((GPR_U32(ctx, rs) ^ (uint32_t)imm) & 0xF) << 3)
            if (rt == 0x19u) DO(ctx->sa = ((GPR_U32(ctx, rs) ^ (uint32_t)imm) & 0x7) << 4)
            return false;
        case 0x08:
        case 0x09: DO(SET_GPR_S32(ctx, rt, (int32_t)ADD32(GPR_U32(ctx, rs), imm)))
        case 0x0A: DO(SET_GPR_U64(ctx, rt, GPR_S64(ctx, rs) < (int64_t)imm ? 1 : 0))
        case 0x0B: DO(SET_GPR_U64(ctx, rt, GPR_U64(ctx, rs) < (uint64_t)(int64_t)imm ? 1 : 0))
        case 0x0C: DO(SET_GPR_U64(ctx, rt, GPR_U64(ctx, rs) & (uint64_t)uimm))
        case 0x0D: DO(SET_GPR_U64(ctx, rt, GPR_U64(ctx, rs) | (uint64_t)uimm))
        case 0x0E: DO(SET_GPR_U64(ctx, rt, GPR_U64(ctx, rs) ^ (uint64_t)uimm))
        case 0x0F: DO(SET_GPR_S32(ctx, rt, (int32_t)(uimm << 16)))
        case 0x18:
        case 0x19: DO(SET_GPR_S64(ctx, rt, GPR_S64(ctx, rs) + (int64_t)imm))
        case 0x10:
            if (code == 0x42000038u) DO(ctx->cop0_status |= 0x10000u) // EI
            if (code == 0x42000039u) DO(ctx->cop0_status &= ~0x10000u) // DI
            return false;
        case 0x11:
            return fpu<run>(ctx, code);
        case 0x12:
            if (rs == 1u) DO(SET_GPR_VEC(ctx, rt, _mm_castps_si128(ctx->vu0_vf[rd]))) // QMFC2
            if (rs == 5u) DO(PS2_VU0_VF_WRITE(ctx, rd, _mm_castsi128_ps(GPR_VEC(ctx, rt)))) // QMTC2
            return false;
        case 0x1C:
            return media<run>(ctx, code);
        case 0x1A: DO(const uint32_t a = ADDRESS, shift = (7u - (a & 7u)) << 3; const uint64_t keep = shift ? (1ull << shift) - 1ull : 0ull;
                      const uint64_t m = READ64(a & ~7u); SET_GPR_U64(ctx, rt, (GPR_U64(ctx, rt) & keep) | (m << shift)))
        case 0x1B: DO(const uint32_t a = ADDRESS, off = a & 7u; const uint64_t keep = off ? ~0ull << ((8u - off) << 3) : 0ull;
                      const uint64_t m = READ64(a & ~7u); SET_GPR_U64(ctx, rt, (GPR_U64(ctx, rt) & keep) | (m >> (off << 3))))
        case 0x2C: DO(const uint32_t a = ADDRESS, shift = (7u - (a & 7u)) << 3; const uint64_t mask = ~0ull >> shift;
                      const uint64_t m = READ64(a & ~7u); WRITE64(a & ~7u, (m & ~mask) | (GPR_U64(ctx, rt) >> shift & mask)))
        case 0x2D: DO(const uint32_t a = ADDRESS, shift = (a & 7u) << 3; const uint64_t mask = ~0ull << shift;
                      const uint64_t m = READ64(a & ~7u); WRITE64(a & ~7u, (m & ~mask) | (GPR_U64(ctx, rt) << shift & mask)))
        case 0x22: DO(const uint32_t a = ADDRESS, shift = (3u - (a & 3u)) << 3; const uint32_t keep = shift ? (1u << shift) - 1u : 0u;
                      const uint32_t m = READ32(a & ~3u); SET_GPR_S32(ctx, rt, (int32_t)((GPR_U32(ctx, rt) & keep) | (m << shift))))
        case 0x26: DO(const uint32_t a = ADDRESS, off = a & 3u; const uint32_t keep = off ? ~0u << ((4u - off) << 3) : 0u; const uint32_t m = READ32(a & ~3u);
                      const uint32_t low = (GPR_U32(ctx, rt) & keep) | (m >> (off << 3));
                      SET_GPR_U64(ctx, rt, off ? ((GPR_U64(ctx, rt) & 0xFFFFFFFF00000000ull) | low) : (uint64_t)(int64_t)(int32_t)low))
        case 0x2A: DO(const uint32_t a = ADDRESS, shift = (3u - (a & 3u)) << 3, mask = ~0u >> shift; const uint32_t m = READ32(a & ~3u);
                      WRITE32(a & ~3u, (m & ~mask) | (GPR_U32(ctx, rt) >> shift & mask)))
        case 0x2E: DO(const uint32_t a = ADDRESS, shift = (a & 3u) << 3, mask = ~0u << shift; const uint32_t m = READ32(a & ~3u);
                      WRITE32(a & ~3u, (m & ~mask) | (GPR_U32(ctx, rt) << shift & mask)))
        case 0x1E: DO(SET_GPR_VEC(ctx, rt, READ128(ADDRESS)))
        case 0x1F: DO(WRITE128(ADDRESS, GPR_VEC(ctx, rt)))
        case 0x20: DO(SET_GPR_S32(ctx, rt, (int8_t)READ8(ADDRESS)))
        case 0x21: DO(SET_GPR_S32(ctx, rt, (int16_t)READ16(ADDRESS)))
        case 0x23: DO(SET_GPR_S32(ctx, rt, (int32_t)READ32(ADDRESS)))
        case 0x24: DO(SET_GPR_ZE32(ctx, rt, (uint8_t)READ8(ADDRESS)))
        case 0x25: DO(SET_GPR_ZE32(ctx, rt, (uint16_t)READ16(ADDRESS)))
        case 0x27: DO(SET_GPR_ZE32(ctx, rt, READ32(ADDRESS)))
        case 0x28: DO(WRITE8(ADDRESS, (uint8_t)GPR_U32(ctx, rt)))
        case 0x29: DO(WRITE16(ADDRESS, (uint16_t)GPR_U32(ctx, rt)))
        case 0x2B: DO(WRITE32(ADDRESS, GPR_U32(ctx, rt)))
        case 0x2F: // CACHE
        case 0x33: DO((void)0) // PREF
        case 0x31: DO(const uint32_t bits = READ32(ADDRESS); std::memcpy(&ctx->f[rt], &bits, 4u))
        case 0x39: DO(uint32_t bits; std::memcpy(&bits, &ctx->f[rt], 4u); WRITE32(ADDRESS, bits))
        case 0x36: DO(const __m128i v = READ128(ADDRESS); if (rt) ctx->vu0_vf[rt] = _mm_castsi128_ps(v))
        case 0x3E: DO(WRITE128(ADDRESS, _mm_castps_si128(ctx->vu0_vf[rt])))
        case 0x37: DO(SET_GPR_U64(ctx, rt, READ64(ADDRESS)))
        case 0x3F: DO(WRITE64(ADDRESS, GPR_U64(ctx, rt)))
        default: return false;
        }
    }
#undef ADDRESS
#undef DO

    enum class Jump
    {
        None, Branch, Likely, Far, Call, Register, RegisterCall, Link
    };
    // What a jump does, and whether it is taken.
    Jump jumpOf(const R5900Context *ctx, uint32_t code, uint32_t pc, bool &taken, uint32_t &target)
    {
        const uint32_t op = code >> 26, rs = code >> 21 & 31u, rt = code >> 16 & 31u;
        target = pc + 4u + (static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(code))) << 2);
        taken = true;
        switch (op)
        {
        case 0x00:
            if ((code & 63u) == 8u || (code & 63u) == 9u)
            {
                target = GPR_U32(ctx, rs);
                return (code & 63u) == 8u ? Jump::Register : Jump::RegisterCall;
            }
            return Jump::None;
        case 0x01:
            if (rt > 3u && !(rt >= 16u && rt <= 19u))
                return Jump::None;
            taken = (GPR_S64(ctx, rs) < 0) == ((rt & 1u) == 0u);
            return rt >= 16u ? Jump::Link : rt >= 2u ? Jump::Likely : Jump::Branch;
        case 0x02:
        case 0x03:
            target = ((pc + 4u) & 0xF0000000u) | (code & 0x3FFFFFFu) << 2;
            return op == 2u ? Jump::Far : Jump::Call;
        case 0x04:
        case 0x14: taken = GPR_U64(ctx, rs) == GPR_U64(ctx, rt); break;
        case 0x05:
        case 0x15: taken = GPR_U64(ctx, rs) != GPR_U64(ctx, rt); break;
        case 0x06:
        case 0x16: taken = GPR_S64(ctx, rs) <= 0; break;
        case 0x07:
        case 0x17: taken = GPR_S64(ctx, rs) > 0; break;
        case 0x11:
            if (rs != 8u)
                return Jump::None;
            taken = ((ctx->fcr31 & 0x800000u) != 0u) == ((rt & 1u) != 0u);
            return (rt & 2u) != 0u ? Jump::Likely : Jump::Branch;
        default: return Jump::None;
        }
        return op >= 0x14u ? Jump::Likely : Jump::Branch;
    }

    void interpret(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        uint32_t pc = ctx->pc;
        Range here{};
        if (!rangeOf(pc, here))
            return; // cannot be: only addresses inside of a range lead here
        const auto unknown = [&](uint32_t at)
        {
            static int told = 0;
            if (told++ < 20)
                std::fprintf(stderr, "[disc-code] unknown instruction %08X at %08X\n", word(rdram, at), at);
        };
        for (;;)
        {
            if (pc >= here.end) // it runs into the next function, also behind a call or a branch at its very end
            {
                ctx->pc = pc;
                runtime->dispatchGuestBranch(rdram, ctx, pc, pc - 4u, 0u, PS2Runtime::GuestBranchKind::DirectJump, "J");
                return;
            }
            const uint32_t code = word(rdram, pc);
            bool taken = false;
            uint32_t target = 0u;
            const Jump jump = jumpOf(ctx, code, pc, taken, target);
            if (jump == Jump::None)
            {
                ctx->pc = pc;
                if ((code & 0xFC00003Fu) == 0x0Cu) // SYSCALL
                {
                    ctx->pc = pc + 4u;
                    runtime->handleSyscall(rdram, ctx, code >> 6 & 0xFFFFFu);
                    if (ctx->pc != pc + 4u)
                        return;
                }
                else if (!step<true>(rdram, ctx, runtime, code))
                    unknown(pc);
                pc += 4u;
                continue;
            }

            const uint32_t back = pc + 8u;
            const bool call = jump == Jump::Call || jump == Jump::RegisterCall || jump == Jump::Link;
            if (jump == Jump::RegisterCall)
                SET_GPR_ZE32(ctx, (code >> 11 & 31u), back);
            else if (call)
                SET_GPR_ZE32(ctx, 31u, back);
            if (taken || jump != Jump::Likely) // the instruction behind the jump
            {
                ctx->pc = pc + 4u;
                ctx->in_delay_slot = true;
                ctx->branch_pc = pc;
                if (!step<true>(rdram, ctx, runtime, word(rdram, pc + 4u)))
                    unknown(pc + 4u);
                ctx->in_delay_slot = false;
            }
            if (!taken)
            {
                pc = back;
                continue;
            }
            if (call)
            {
                const bool known = jump != Jump::RegisterCall;
                if (!runtime->dispatchGuestBranch(rdram, ctx, target, pc, back, known ? PS2Runtime::GuestBranchKind::DirectCall : PS2Runtime::GuestBranchKind::IndirectCall,
                                                  known ? "JAL" : "JALR"))
                    return;
                pc = back;
                continue;
            }
            if (jump == Jump::Register && (code >> 21 & 31u) == 31u)
            {
                ctx->pc = target;
                return;
            }
            if (target >= here.begin && target < here.end)
            {
                ctx->pc = target;
                if (target <= pc && runtime->eeCheckpointDue())
                    return;
                pc = target;
                continue;
            }
            const bool known = jump != Jump::Register;
            runtime->dispatchGuestBranch(rdram, ctx, target, pc, 0u, known ? PS2Runtime::GuestBranchKind::DirectJump : PS2Runtime::GuestBranchKind::IndirectJump, known ? "J" : "JR");
            return;
        }
    }

    // Whether all of the code that can be reached from the beginning is known here. What an added function calls is looked at too.
    bool understood(const uint8_t *rdram, uint32_t begin, uint32_t end, uint32_t &strange)
    {
        std::vector<bool> seen((end - begin) / 4u);
        std::vector<uint32_t> open{begin};
        R5900Context *const none = new R5900Context();
        bool good = true;
        while (good && !open.empty())
        {
            uint32_t pc = open.back();
            open.pop_back();
            while (pc >= begin && pc < end && !seen[(pc - begin) / 4u])
            {
                seen[(pc - begin) / 4u] = true;
                const uint32_t code = word(rdram, pc);
                bool taken;
                uint32_t target;
                const Jump jump = jumpOf(none, code, pc, taken, target);
                const auto known = [&](uint32_t at)
                {
                    const uint32_t c = word(rdram, at);
                    if (step<false>(nullptr, none, nullptr, c) || (c & 0xFC00003Fu) == 0x0Cu)
                        return true;
                    strange = at;
                    return false;
                };
                if (jump == Jump::None)
                {
                    if (!(good = known(pc)))
                        break;
                    pc += 4u;
                    continue;
                }
                if (pc + 4u < end && !(good = known(pc + 4u)))
                    break;
                if (jump == Jump::Branch || jump == Jump::Likely || jump == Jump::Far || jump == Jump::Link)
                    open.push_back(target);
                if (jump == Jump::Far || jump == Jump::Register)
                    break;
                pc += 8u;
            }
        }
        delete none;
        return good;
    }
}

namespace ps2_disc_code
{
    int differences(const uint8_t *elf, size_t size)
    {
        const auto at = [&](size_t offset) { uint32_t v = 0u; if (offset + 4u <= size) std::memcpy(&v, elf + offset, 4u); return v; };
        if (size < 256u || std::memcmp(elf, "\x7F" "ELF", 4u) != 0)
            return -1;
        const uint32_t header = at(28u), offset = at(header + 4u), base = at(header + 8u), length = at(header + 16u);
        if (offset > size || length > size - offset || base != 0x100000u)
            return -1;
        int changed = 0;
        for (const Sum &f : kSums)
        {
            if (f.begin + f.size > base + length)
                return -1;
            uint32_t sum = 0x811C9DC5u;
            for (uint32_t i = 0u; i < f.size; i += 4u)
            {
                sum = (sum ^ at(offset + f.begin - base + i)) * 0x01000193u;
                sum ^= sum >> 15;
            }
            changed += sum != f.sum;
        }
        return changed > static_cast<int>(std::size(kSums) / 10u) ? -1 : changed;
    }

    bool install(PS2Runtime &runtime, uint8_t *rdram, uint32_t programEnd)
    {
        const char *all = std::getenv("PS2X_DISC_CODE"); // tests: "all" runs these functions from the program even if nothing is changed, "0" none
        if (all && *all == '0')
            return true;
        std::vector<uint32_t> asked;
        for (const char *p = all; p && *p;)
        {
            char *end = nullptr;
            const uint32_t v = static_cast<uint32_t>(std::strtoul(p, &end, 16));
            if (end == p)
                break;
            asked.push_back(v);
            p = *end ? end + 1 : end;
        }
        std::vector<Range> found;
        int own = 0;
        for (const Sum &f : kSums)
        {
            if (sumOf(rdram, f.begin, f.size) == f.sum && std::find(asked.begin(), asked.end(), f.begin) == asked.end())
                continue;
            if (std::find(std::begin(kOwnFilms), std::end(kOwnFilms), f.begin) != std::end(kOwnFilms))
                ++own;
            else
                found.push_back({f.begin, f.begin + f.size});
        }
        if (found.empty() && own == 0)
        {
            std::fprintf(stderr, "[disc-code] the original program\n");
            return true;
        }
        if (found.size() > std::size(kSums) / 10u)
        {
            std::fprintf(stderr, "[disc-code] another program: %u of %u functions differ\n", static_cast<unsigned>(found.size()), static_cast<unsigned>(std::size(kSums)));
            return false;
        }
        const uint32_t codeEnd = kSums[std::size(kSums) - 1u].begin + kSums[std::size(kSums) - 1u].size;
        g_added = {codeEnd, std::max(programEnd & ~3u, codeEnd)};
        int left = 0;
        for (const Range &r : found)
        {
            uint32_t strange = 0u;
            if (!understood(rdram, r.begin, r.end, strange))
            {
                std::fprintf(stderr, "[disc-code] %08X stays as it was: unknown instruction %08X at %08X\n", r.begin, word(rdram, strange), strange);
                ++left;
                continue;
            }
            g_changed.push_back(r);
        }
        for (const Range &r : g_changed)
            for (uint32_t at = r.begin; at < r.end; at += 4u) // each: a function can stop anywhere and go on there
                runtime.replaceFunction(at, &interpret);
        std::fprintf(stderr, "[disc-code] a changed program: %u functions run from the disc, %d belong to the films, %d not understood\n",
                     static_cast<unsigned>(g_changed.size()), own, left);
        return true;
    }

    Function at(uint32_t address) noexcept
    {
        return address >= g_added.begin && address < g_added.end && (address & 3u) == 0u ? &interpret : nullptr;
    }

    bool changed(uint32_t address) noexcept
    {
        const auto after = std::upper_bound(g_changed.begin(), g_changed.end(), address, [](uint32_t v, const Range &r) { return v < r.begin; });
        return after != g_changed.begin() && (after - 1)->begin == address;
    }

    int count() noexcept { return static_cast<int>(g_changed.size()); }
}
