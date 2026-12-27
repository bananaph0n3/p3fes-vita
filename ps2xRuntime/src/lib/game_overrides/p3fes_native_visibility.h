#pragma once

#include <cstdint>

class PS2Runtime;

// What the game asks for every part of a scene before it draws or walks on it, native:
//   0x4912B0  RpAtomicGetWorldBoundingSphere, unless the part's place in the world has yet to be worked out
//   0x4C9DF0  RwCameraFrustumTestSphere
//   0x1AD220  a field part and a collision line: nothing to do if the camera does not see the part
// P3FES_NATIVE_VISIBILITY=0 turns all off.
namespace p3fes_native_visibility
{
    bool install(PS2Runtime &runtime);
    // Both questions at once: 0 the camera does not see the part, 1 or 2 it does, -1 ask the guest.
    int seen(uint8_t *ram, uint32_t camera, uint32_t atomic);
    void setEnabled(bool enabled);
    void logCounters();
}
