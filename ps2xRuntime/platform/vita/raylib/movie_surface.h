#pragma once

#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace vita_movie
{
// The display accepts specific resolutions. Match the native player viewport
// and keep each slot alive while the display scans out earlier submissions.
class Surface
{
public:
    static constexpr unsigned width = 960, height = 544, pitch = 960;
    static constexpr unsigned alignment = 256;
    static_assert(pitch % 64 == 0 && pitch >= width);

    uint32_t *prepare(const uint8_t *rgba, unsigned w, unsigned h)
    {
        if (!rgba || !w || !h || w > 4096 || h > 4096)
            return nullptr;

        constexpr size_t bytes = pitch * height * sizeof(uint32_t);
        storage.resize(pitch * height + alignment / sizeof(uint32_t) - 1);
        void *base = storage.data();
        size_t available = storage.size() * sizeof(uint32_t);
        auto *pixels = static_cast<uint32_t *>(std::align(alignment, bytes, base, available));
        if (!pixels)
            return nullptr;

        // Only clear the bars when the source shape changes. Cache the column
        // mapping to keep divisions out of the per-pixel loop.
        if (w != sourceWidth || h != sourceHeight)
        {
            sourceWidth = w;
            sourceHeight = h;
            drawWidth = width;
            drawHeight = height;
            if (w * height <= h * width)
                drawWidth = (w * height + h / 2) / h;
            else
                drawHeight = (h * width + w / 2) / w;
            if (!drawWidth) drawWidth = 1;
            if (!drawHeight) drawHeight = 1;
            std::memset(pixels, 0, bytes);
            for (unsigned x = 0; x < drawWidth; ++x)
                columns[x] = ((2 * x + 1) * w / (2 * drawWidth)) * 4;
        }
        auto *first = pixels + (height - drawHeight) / 2 * pitch + (width - drawWidth) / 2;
        for (unsigned y = 0; y < drawHeight; ++y)
        {
            auto *out = first + y * pitch;
            const unsigned row = (2 * y + 1) * h / (2 * drawHeight);
            const auto *src = rgba + row * w * 4;
            if (w == drawWidth)
                std::memcpy(out, src, w * 4);
            else
                for (unsigned x = 0; x < drawWidth; ++x)
                    std::memcpy(out + x, src + columns[x], 4);
        }
        return pixels;
    }

private:
    std::vector<uint32_t> storage;
    unsigned sourceWidth = 0, sourceHeight = 0, drawWidth = 0, drawHeight = 0;
    unsigned columns[width]{};
};
}
