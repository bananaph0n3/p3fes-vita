#pragma once

class PS2Runtime;

// RenderWare reads its files (rooms, models, textures, 2-D animations) in pieces of mostly 4 to 32 bytes, each through several guest
// functions: 20 to 40 ms in one frame when a 2-D animation with some hundred keys is loaded (first Vita log of the story bot).
//   0x4C5250 RwStreamRead, 0x4C1910 and 0x4C18B0 the same for whole and real numbers
//   0x4C1450 head of a chunk, 0x4C1600 look for a chunk (only when it is the next one)
// For streams in memory, the ones of the game's file cache (0x101810 reads them) included. Everything else is left to the guest,
// errors too. P3FES_NATIVE_STREAMS=0 turns it off.
namespace p3fes_native_streams
{
bool install(PS2Runtime &runtime);
void logCounters();
}
