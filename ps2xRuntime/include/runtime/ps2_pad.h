#ifndef PS2_PAD_H
#define PS2_PAD_H

#include <atomic>
#include <cstddef>
#include <cstdint>

// Sees the pressed buttons (PAD_* bits) of every pad read first. True: the game gets an untouched pad.
using Ps2PadFilter = bool (*)(uint16_t pressed);
extern std::atomic<Ps2PadFilter> g_ps2PadFilter;

class PSPadBackend
{
public:
    PSPadBackend() = default;
    ~PSPadBackend() = default;

    bool readState(int port, int slot, uint8_t *data, size_t size);
};

#endif
