#pragma once

class PS2Runtime;

// 0x1BD450 makes the plan of a random Tartarus floor: it lays blocks on a grid of 16 x 16 cells until the plan is good, and starts
// again if it is not. Most of its time went into tens of thousands of calls of a function that returns one fixed address
// (0x1B9120). It was the largest part of the longest frame when a floor is made (239 and 231 ms in vita-1226-evening.log).
// Same dice, same plan. P3FES_NATIVE_FLOORS=0 turns it off.
namespace p3fes_native_floors
{
    bool install(PS2Runtime &runtime);
}
