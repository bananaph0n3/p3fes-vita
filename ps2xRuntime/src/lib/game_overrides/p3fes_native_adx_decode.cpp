#include "p3fes_native_adx_decode.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_memory.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace p3fes_native_adx_decode
{
    namespace
    {
        // int ADX_DecodeSte4AsSte(a0 = source, a1 = mono block count, a2 = left out, a3 = left history s16[2],
        //                         t0 = right out, t1 = right history s16[2], t2, t3 = prediction coefficients (s16),
        //                         [sp] = u16 *key, [sp+8] = s16 key multiplier, [sp+16] = s16 key increment)
        // A block is 18 bytes, a big-endian scale and 32 nibbles, high one first; left and right alternate. The scale is
        // XORed with the running key. A scale with bit 15 set ends the stream: the function then returns the blocks done
        // and leaves the histories in memory as they were, but the key has already moved on.
        constexpr uint32_t kDecode = 0x0053A9B8u;
        // ADX_DecodeSte4 takes the same arguments and is what the library really calls. It tail-jumps to kDecode, or to
        // the downmixing decoder when the flag is set. Generated code turns that jump into a direct call, which never
        // reaches a hook on kDecode, so both addresses are hooked.
        constexpr uint32_t kDispatch = 0x0053AD00u;
        constexpr uint32_t kDownmixFlag = 0x00784948u;
        constexpr uint32_t kNibbleTable = 0x007C1A40u; // s32[16]: 0..7, -8..-1
        constexpr uint32_t kBlockBytes = 18u, kBlockSamples = 32u, kMaxBlocks = 0x4000u;

        using GuestFunction = PS2Runtime::RecompiledFunction;
        GuestFunction g_original = nullptr, g_originalDispatch = nullptr;
        bool g_verify = false;
        uint64_t g_native = 0u, g_fallbacks = 0u, g_blocks = 0u, g_verifyOk = 0u, g_verifyBad = 0u, g_unwound = 0u;

        struct Call
        {
            uint32_t source, blocks, left, leftHistory, right, rightHistory, key;
            int32_t c1, c2, keyMultiplier, keyIncrement;
        };
        struct Result
        {
            std::vector<int16_t> left, right;
            int16_t leftHistory[2], rightHistory[2];
            uint16_t key;
            uint32_t returned;
            bool ended;
        };

        bool inRam(uint32_t address, uint32_t size)
        {
            return address != 0u && address < PS2_RAM_SIZE && size <= PS2_RAM_SIZE - address;
        }

        template <typename T> T load(const uint8_t *rdram, uint32_t address)
        {
            T value;
            std::memcpy(&value, rdram + address, sizeof(value));
            return value;
        }

        inline int32_t clamp16(int32_t value) { return std::clamp(value, -32768, 32767); }

        bool readCall(const uint8_t *rdram, const R5900Context *ctx, Call &call)
        {
            const uint32_t sp = getRegU32(ctx, 29);
            if (!inRam(sp, 0x14u))
                return false;
            call.source = getRegU32(ctx, 4);
            call.blocks = getRegU32(ctx, 5);
            call.left = getRegU32(ctx, 6);
            call.leftHistory = getRegU32(ctx, 7);
            call.right = getRegU32(ctx, 8);
            call.rightHistory = getRegU32(ctx, 9);
            call.c1 = static_cast<int16_t>(getRegU32(ctx, 10));
            call.c2 = static_cast<int16_t>(getRegU32(ctx, 11));
            call.key = load<uint32_t>(rdram, sp);
            call.keyMultiplier = load<int16_t>(rdram, sp + 8u);
            call.keyIncrement = load<int16_t>(rdram, sp + 16u);
            const uint32_t pairs = call.blocks / 2u;
            if (call.blocks > kMaxBlocks || !inRam(call.source, std::max(pairs * 2u * kBlockBytes, 1u)) ||
                !inRam(call.left, std::max(pairs * kBlockSamples * 2u, 1u)) || !inRam(call.right, std::max(pairs * kBlockSamples * 2u, 1u)) ||
                !inRam(call.leftHistory, 4u) || !inRam(call.rightHistory, 4u) || !inRam(call.key, 2u))
                return false;
            static constexpr int32_t kNibbles[16] = {0, 1, 2, 3, 4, 5, 6, 7, -8, -7, -6, -5, -4, -3, -2, -1};
            return std::memcmp(rdram + kNibbleTable, kNibbles, sizeof(kNibbles)) == 0;
        }

        inline void decodeBlock(const uint8_t *data, int32_t scale, int32_t c1, int32_t c2, int32_t &h1, int32_t &h2, int16_t *out)
        {
            // All products fit in 32 bits: |c| and |h| <= 2^15 give at most 2^31 for the sum only when both are extreme;
            // the guest wraps there, so the sums are made unsigned.
            const auto predict = [c1, c2](int32_t a, int32_t b) {
                return static_cast<int32_t>(static_cast<uint32_t>(c1 * a) + static_cast<uint32_t>(c2 * b)) >> 12;
            };
            for (uint32_t i = 0u; i < 16u; ++i)
            {
                const int32_t byte = static_cast<int8_t>(data[i]);
                const int32_t first = clamp16(predict(h1, h2) + (byte >> 4) * scale);
                const int32_t second = clamp16(predict(first, h1) + (static_cast<int32_t>(static_cast<uint32_t>(byte) << 28) >> 28) * scale);
                out[0] = static_cast<int16_t>(first);
                out[1] = static_cast<int16_t>(second);
                out += 2;
                h2 = first;
                h1 = second;
            }
        }

        // Reads guest memory only. `left` and `right` receive the samples.
        void decode(const uint8_t *rdram, const Call &call, int16_t *left, int16_t *right, Result &result)
        {
            int32_t l1 = load<int16_t>(rdram, call.leftHistory), l2 = load<int16_t>(rdram, call.leftHistory + 2u);
            int32_t r1 = load<int16_t>(rdram, call.rightHistory), r2 = load<int16_t>(rdram, call.rightHistory + 2u);
            uint32_t key = load<uint16_t>(rdram, call.key);
            const uint8_t *source = rdram + call.source;
            const uint32_t pairs = call.blocks / 2u;
            result.ended = false;
            uint32_t pair = 0u;
            for (; pair < pairs; ++pair, source += 2u * kBlockBytes)
            {
                const auto header = [source](uint32_t at) { return static_cast<uint32_t>(source[at] << 8 | source[at + 1u]); };
                const auto advance = [&call](uint32_t value) {
                    return (value * static_cast<uint32_t>(call.keyMultiplier) + static_cast<uint32_t>(call.keyIncrement)) & 0x7FFFu;
                };
                const uint32_t leftHeader = header(0u), rightHeader = header(kBlockBytes);
                if (leftHeader & 0x8000u)
                {
                    result.ended = true;
                    break;
                }
                const int32_t leftScale = static_cast<int32_t>((leftHeader ^ key) & 0x1FFFu) + 1;
                key = advance(key);
                if (rightHeader & 0x8000u)
                {
                    result.ended = true;
                    break;
                }
                const int32_t rightScale = static_cast<int32_t>((rightHeader ^ key) & 0x1FFFu) + 1;
                key = advance(key);
                decodeBlock(source + 2u, leftScale, call.c1, call.c2, l1, l2, left + pair * kBlockSamples);
                decodeBlock(source + kBlockBytes + 2u, rightScale, call.c1, call.c2, r1, r2, right + pair * kBlockSamples);
            }
            result.leftHistory[0] = static_cast<int16_t>(l1);
            result.leftHistory[1] = static_cast<int16_t>(l2);
            result.rightHistory[0] = static_cast<int16_t>(r1);
            result.rightHistory[1] = static_cast<int16_t>(r2);
            result.key = static_cast<uint16_t>(key);
            result.returned = result.ended ? pair * 2u : call.blocks;
        }

        bool overlaps(uint32_t a, uint32_t aSize, uint32_t b, uint32_t bSize) { return a < b + bSize && b < a + aSize; }

        // The native decoder reads the source and the parameters first and writes its results last.
        bool independent(const Call &call)
        {
            const uint32_t samples = call.blocks / 2u * kBlockSamples * 2u, bytes = call.blocks / 2u * 2u * kBlockBytes;
            for (const uint32_t out : {call.left, call.right})
                if (overlaps(out, samples, call.source, bytes) || overlaps(out, samples, call.leftHistory, 4u) ||
                    overlaps(out, samples, call.rightHistory, 4u) || overlaps(out, samples, call.key, 2u))
                    return false;
            return !overlaps(call.left, samples, call.right, samples);
        }

        void store(uint8_t *rdram, const Call &call, const Result &result)
        {
            if (!result.ended)
            {
                std::memcpy(rdram + call.leftHistory, result.leftHistory, 4u);
                std::memcpy(rdram + call.rightHistory, result.rightHistory, 4u);
            }
            if (call.blocks >= 2u)
                std::memcpy(rdram + call.key, &result.key, 2u);
        }

        void run(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t entry, GuestFunction original)
        {
            Call call;
            if (!ctx || ctx->pc != entry || load<uint32_t>(rdram, kDownmixFlag) != 0u || !readCall(rdram, ctx, call) || !independent(call))
            {
                g_fallbacks += ctx && ctx->pc == entry;
                original(rdram, ctx, runtime);
                return;
            }
            static Result result;
            g_blocks += call.blocks;
            if (!g_verify)
            {
                decode(rdram, call, reinterpret_cast<int16_t *>(rdram + call.left), reinterpret_cast<int16_t *>(rdram + call.right), result);
                store(rdram, call, result);
                ++g_native;
                SET_GPR_U32(ctx, 2, result.returned);
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            const uint32_t samples = call.blocks / 2u * kBlockSamples, returnAddress = getRegU32(ctx, 31);
            result.left.resize(samples);
            result.right.resize(samples);
            std::memcpy(result.left.data(), rdram + call.left, samples * 2u);
            std::memcpy(result.right.data(), rdram + call.right, samples * 2u);
            const int16_t histories[4] = {load<int16_t>(rdram, call.leftHistory), load<int16_t>(rdram, call.leftHistory + 2u),
                                          load<int16_t>(rdram, call.rightHistory), load<int16_t>(rdram, call.rightHistory + 2u)};
            decode(rdram, call, result.left.data(), result.right.data(), result);
            if (result.ended)
            {
                std::memcpy(result.leftHistory, histories, 4u);
                std::memcpy(result.rightHistory, histories + 2, 4u);
            }
            original(rdram, ctx, runtime);
            if (ctx->pc != returnAddress)
            {
                ++g_unwound; // the guest yielded: it finishes later, so there is nothing to compare yet
                return;
            }
            const bool same = std::memcmp(result.left.data(), rdram + call.left, samples * 2u) == 0 &&
                              std::memcmp(result.right.data(), rdram + call.right, samples * 2u) == 0 &&
                              std::memcmp(result.leftHistory, rdram + call.leftHistory, 4u) == 0 &&
                              std::memcmp(result.rightHistory, rdram + call.rightHistory, 4u) == 0 &&
                              result.key == load<uint16_t>(rdram, call.key) && result.returned == getRegU32(ctx, 2);
            ++(same ? g_verifyOk : g_verifyBad);
        }

        void decodeHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            run(rdram, ctx, runtime, kDecode, g_original);
        }

        void dispatchHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            run(rdram, ctx, runtime, kDispatch, g_originalDispatch);
        }
    }

    bool install(PS2Runtime &runtime)
    {
        const char *option = std::getenv("P3FES_NATIVE_ADX_DECODE");
        if (option && *option == '0')
            return false;
        g_verify = option && std::strcmp(option, "verify") == 0;
        const auto hook = [&runtime](uint32_t address, GuestFunction replacement, GuestFunction &original) {
            const GuestFunction current = runtime.lookupFunction(address);
            if (!current || current == replacement)
                return current != nullptr;
            original = current;
            return runtime.replaceFunction(address, replacement);
        };
        return hook(kDispatch, &dispatchHook, g_originalDispatch) && hook(kDecode, &decodeHook, g_original);
    }

    void logCounters()
    {
        if (g_original)
            std::fprintf(stderr, "[p3fes-native-adx] native=%llu blocks=%llu fallbacks=%llu verify ok=%llu bad=%llu unwound=%llu\n",
                         static_cast<unsigned long long>(g_native), static_cast<unsigned long long>(g_blocks),
                         static_cast<unsigned long long>(g_fallbacks), static_cast<unsigned long long>(g_verifyOk),
                         static_cast<unsigned long long>(g_verifyBad), static_cast<unsigned long long>(g_unwound));
    }
}
