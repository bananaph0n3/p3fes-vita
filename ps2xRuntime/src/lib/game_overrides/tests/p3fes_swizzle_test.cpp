// p3fes/native_renderer/swizzle.h against the definition: the bits of y and x take turns in the address, y first.
#include "../../../../../p3fes/native_renderer/swizzle.h"
#include <chrono>
#include <cstdio>
using namespace p3fes::native_renderer::detail;
int main()
{
    std::vector<std::uint32_t> in, out;
    for (std::uint32_t w = 8u; w <= 512u; w *= 2u)
        for (std::uint32_t h = 8u; h <= 512u; h *= 2u)
        {
            in.resize(w * h);
            for (std::uint32_t i = 0; i < w * h; ++i)
                in[i] = i * 2654435761u;
            swizzle32(in.data(), w, h, out);
            std::vector<std::uint8_t> bytes(w * h), mixed(w * h);
            for (std::uint32_t i = 0; i < w * h; ++i)
                bytes[i] = static_cast<std::uint8_t>(in[i] >> 24u);
            swizzle8(bytes.data(), w, h, mixed.data());
            for (std::uint32_t y = 0; y < h; ++y)
                for (std::uint32_t x = 0; x < w; ++x)
                {
                    std::uint32_t at = 0u, bit = 0u;
                    for (std::uint32_t k = 0u; k < 16u; ++k)
                    {
                        if ((1u << k) < h) at |= ((y >> k) & 1u) << bit++;
                        if ((1u << k) < w) at |= ((x >> k) & 1u) << bit++;
                    }
                    if (out[at] != in[y * w + x] || mixed[at] != bytes[y * w + x]) { std::printf("FAILED %ux%u at %u,%u\n", w, h, x, y); return 1; }
                }
        }
    in.resize(256u * 256u);
    const auto t = std::chrono::steady_clock::now();
    for (int i = 0; i < 50; ++i) swizzle32(in.data(), 256u, 256u, out);
    std::printf("PASS, 256 x 256 in %.3f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count() / 50);
}
