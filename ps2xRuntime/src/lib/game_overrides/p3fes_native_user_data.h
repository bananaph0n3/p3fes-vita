#pragma once

#include <cstdint>

class PS2Runtime;
struct R5900Context;

namespace p3fes_native_user_data
{
    // 0x1A6400 and 0x1A64F0 look for user data of a material by name. 0x315F50 (models) and 0x1A7910 (field) set the colour
    // of every material of a part from its user data, for every part and frame.
    // P3FES_NATIVE_USER_DATA=0 leaves all alone. "verify" keeps the guest result.
    bool install(PS2Runtime &runtime);
    // Live switch, called on the guest thread: 0 guest code, 1 native, 2 verify.
    void setMode(int mode);
    // For native code that would call them: 0x1A7910 with its arguments in a0 and a1, false: call the guest function.
    bool fadeColours(uint8_t *ram, R5900Context *ctx);
    // 1 if a material of the geometry is opaque, 0 if none is, -1: ask the guest.
    int anyOpaque(const uint8_t *ram, uint32_t geometry);
    void logCounters();
}
