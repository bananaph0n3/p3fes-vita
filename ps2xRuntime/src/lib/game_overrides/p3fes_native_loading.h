#pragma once

class PS2Runtime;

// Loading steps that hold the game thread when a skill, a persona or a battle loads.
//
//   0x191AF0  H_Malloc: a table of {address, size} without any order. The guest tries an address, and whenever a block is in
//             the way it goes to the end of that block and reads the table from the start again (27 ms once in a fight).
//             Every address it passes over is taken, so the result is the lowest one that fits, which one pass over the
//             sorted blocks finds too. Without room, or with an unusual table, the guest runs.
//   0x21EC40  bpTexCreateTmxRaster: copies the palette and the pixels of a texture byte by byte or word by word.
//
//   0x4F8560  Compressed animation keys from complete RenderWare memory streams.
//
// P3FES_NATIVE_LOADING=0 turns all off. P3FES_NATIVE_KEYFRAMES=0 disables only the stream reader.
namespace p3fes_native_loading
{
    bool install(PS2Runtime &runtime);
    void logCounters();
}
