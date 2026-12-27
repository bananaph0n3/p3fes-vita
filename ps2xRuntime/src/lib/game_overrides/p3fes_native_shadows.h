#pragma once

class PS2Runtime;

// Shadows of characters on the field, native:
//   0x19C4B0  the pictures of the shadows: camera of the light, the character, three faded strips over it
//   0x1997E0  one strip
//   0x19AB80  the surface a shadow falls on: every triangle near the character, drawn with that picture
//   0x19A420  one triangle of it
// P3FES_NATIVE_SHADOWS=0 turns all off.
namespace p3fes_native_shadows
{
    bool install(PS2Runtime &runtime);
    void setEnabled(bool enabled);
    void logCounters();
}
