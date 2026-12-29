#pragma once

#include <cstddef>
#include <cstdint>

struct R5900Context;
class PS2Runtime;

// The program on the player's disc may differ from the one this port was made from: translations move texts on the screen, add small
// functions of their own and change numbers in the code. The game's code was translated to C++ long before, so those changes
// would be lost. Every function whose code differs is run from the disc's own program instead, instruction by instruction.
// That is slow, but translations only touch menus and texts.
namespace ps2_disc_code
{
    using Function = void (*)(uint8_t *, R5900Context *, PS2Runtime *);

    // How many functions of a program file (SLUS_216.21) are changed; -1 for another program. For the installer.
    int differences(const uint8_t *elf, size_t size);
    // Compares the program in memory with the original. Before anything replaces functions. False: this is another program.
    bool install(PS2Runtime &runtime, uint8_t *rdram, uint32_t programEnd);
    // For addresses outside of the original code, where a translation may keep functions of its own.
    Function at(uint32_t address) noexcept;
    bool changed(uint32_t address) noexcept; // the function that begins there runs from the disc's program
    int count() noexcept;
}
