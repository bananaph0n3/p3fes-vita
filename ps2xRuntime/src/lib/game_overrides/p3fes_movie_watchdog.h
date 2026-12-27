#pragma once

#include <cstdint>

namespace p3fes_native_movie
{
class MovieWatchdog
{
    uint64_t lastProgress = 0;

public:
    void start(uint64_t now) { lastProgress = now; }
    void onFrame(uint64_t now) { lastProgress = now; }
    bool expired(uint64_t now) const
    {
        // The credits run over five minutes. Bound only the wait for video.
        return now - lastProgress > 10'000'000ULL;
    }
};
}
