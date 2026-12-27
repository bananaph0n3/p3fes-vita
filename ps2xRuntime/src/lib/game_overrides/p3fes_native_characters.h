#pragma once

class PS2Runtime;

// The frame of a character (model at a0), native in its usual case. Whatever is unusual, such as blending two movements or a
// part that is still being read, goes to the guest functions from there.
//   0x317730  update: place in the world, movements, parts that hang on it (weapons)
//   0x317A20  drawing: states, colour, and the lists of parts
// P3FES_NATIVE_CHARACTERS=0 turns them off.
namespace p3fes_native_characters
{
    bool install(PS2Runtime &runtime);
    void setEnabled(bool enabled);
    void logCounters();
}
