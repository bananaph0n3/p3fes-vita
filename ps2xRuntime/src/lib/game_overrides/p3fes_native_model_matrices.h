#pragma once
#include <cstdint>
class PS2Runtime;

namespace p3fes_native_model_matrices
{
struct Counters
{
    uint64_t hierarchyNative{}, hierarchyGuest{}, hierarchyBones{}, quickBones{}, sorted{};
    uint64_t hybrid{}, native{}, bones{}, resumed{}, flags{}, callback{}, pointer{}, hierarchy{}, special{};
    uint64_t badCount{}, badStride{}, badKey{}, badOp{}, earlyPop{}, pushOverflow{}, unclosedPush{},
        mixedRoots{}, ancestorDepth{}, ancestorCycle{}, ancestorRoot{}, overlap{};
    uint64_t scaleFallback{}, matches{}, mismatches{}, interrupted{}, synced{}, specialWhy{};
};
bool install(PS2Runtime &runtime);
// Live switch, called on the guest thread: 0 guest code, 1 native, 2 verify.
void setMode(int mode);
// Stretches of bones worked out in one go (off: one by one), for comparisons.
void setQuick(bool on);
Counters counters();
void resetCounters();
void logCounters();
} // namespace p3fes_native_model_matrices
