#pragma once

#include <cstdint>
class PS2Runtime;

// A tool against hangs: counts the calls of every guest function of an address range (live requests
// `trace 27c000-300000`, `calls`: what was called since the last time, with the return value of the last call).
namespace p3fes_call_trace
{
int wrap(PS2Runtime &runtime, uint32_t from, uint32_t to); // how many functions it counts now
void report(uint32_t most);                                // functions called more often than `most` since the last report are left out (0: none)
}
