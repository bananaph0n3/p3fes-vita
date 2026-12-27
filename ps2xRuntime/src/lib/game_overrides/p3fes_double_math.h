#pragma once

class PS2Runtime;

// The game's C library has fabs, floor, cos and sin for doubles at 0x52E118, 0x52E148, 0x52E038 and 0x52E328. A double comes
// in $a0 and goes back in $v0. The recompiler took them by name for the runtime's functions, which look at a float in $f12 and
// leave $v0 alone: a negative number stayed negative (turning camera and characters), and wavy text got no wave.
namespace p3fes_double_math
{
    bool install(PS2Runtime &runtime);
}
