#pragma once

#include <cstdint>
#include <vector>

class PS2Runtime;

namespace p3fes_native_rasters
{
    // Guest-raster identity plus a monotonically increasing content version.
    // The Vita renderer can use (raster, generation, revision) as its cache key
    // without hashing guest RAM during draw calls.
    struct Version
    {
        uint64_t generation = 0u;
        uint64_t revision = 0u;
    };

    using RetireCallback = void (*)(uint32_t raster, uint64_t generation);

    // Clears tracked guest resources. The generation counter and installed
    // wrappers remain valid across a runtime reset so stale host handles cannot
    // become current again if the guest allocator reuses an address.
    void reset();

    // Installs narrow wrappers around P3FES RenderWare raster lifecycle calls.
    // Callbacks are notifications only; they must enqueue host/GPU work rather
    // than issue GL calls from the guest execution thread.
    // onMade: a raster is about to get texels, which will be this version. Comes several times, the calls that fill one nest.
    using MadeCallback = void (*)(const uint8_t *rdram, uint32_t raster, uint64_t generation, uint64_t revision);
    bool install(PS2Runtime &runtime, RetireCallback onRetire, MadeCallback onMade = nullptr);

    // Bumped whenever an existing raster's version changes or a raster is retired (invalidate, retire,
    // reset). A (raster -> version) answer cached at some epoch is still valid while epoch() is unchanged.
    uint64_t epoch();

    // Returns the current version, lazily registering rasters that existed
    // before lifecycle hooks were installed. A zero raster returns {0, 0}.
    Version version(uint32_t raster);

    // Call before an image write, palette write, or unlock routine. This is
    // intentionally safe to call more than once when guest wrappers nest.
    void invalidate(uint32_t raster);

    // Rasters created or written since the last call, for getting them ready before they are drawn (the same one
    // may be listed more than once, or be gone by now: ask exists()). At most a few thousand are kept.
    void takeWritten(std::vector<uint32_t> &out);
    bool exists(uint32_t raster);

    // Retires the current generation and notifies the host resource owner once.
    // Call before the guest destroy routine, since it may free the raster RAM.
    void retire(uint32_t raster);

    // Emits aggregate lifecycle-hook counters to stderr for boot diagnostics.
    void logCounters();
}
