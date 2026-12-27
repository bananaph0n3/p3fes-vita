// g++ -std=gnu++20 <this file> && ./a.out
#include "../p3fes_self_compare.h"
#undef NDEBUG
#include <cassert>
int main()
{
    bool a = true, b = false;
    unsigned changes = 0u;
    p3fes_self_compare::Compare compare;
    assert(compare.frame(0, 0).empty());
    compare.start({{"a", [&](bool on) { a = on; ++changes; }, true}, {"b", [&](bool on) { b = on; ++changes; }, false}});
    uint64_t ran = 0u, wall = 0u;
    int frames = 0;
    std::string last;
    while (compare.running())
    {
        ran += 30000u + (a ? 0u : 2000u) + (b ? 1000u : 0u) + frames % 7 * 10u;
        wall += 33366u;
        last = compare.frame(ran, wall);
        ++frames;
        assert(frames < 10000);
    }
    assert(last.empty() && a && !b && frames == 2 * 12 * 51 && changes > 24u);
    compare.start({{"b", [&](bool on) { b = on; }, false}});
    compare.stop();
    assert(!b && !compare.running());
    std::puts("PASS");
}
