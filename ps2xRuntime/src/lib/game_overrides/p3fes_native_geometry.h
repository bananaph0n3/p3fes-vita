#pragma once

class PS2Runtime;

// Native loops for geometry that is built while the game runs: the attack effects in fights make theirs anew for every use
// (see p3fes_native_geometry.cpp). P3FES_NATIVE_GEOMETRY=0 turns it off.
namespace p3fes_native_geometry
{
bool install(PS2Runtime &runtime);
void logCounters();
}
