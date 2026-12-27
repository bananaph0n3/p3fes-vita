// Host test: the pieces of the HELP window, boxes as captured in the emulator (April 7, the sign-in sheet).
#include "p3fes_screen_panels.h"
#include <cstdio>

int main()
{
    using p3fes_panels::Side;
    struct Piece { std::array<float, 4> box; size_t n; bool textured; Side side; }; // box: x0 x1 y0 y1
    const Piece pieces[] = {
        {{0, 10, 219, 229}, 6, true, Side::Left},    {{10, 680, 219, 229}, 6, true, Side::None},
        {{0, 640, 129, 217}, 6, false, Side::None},  {{0, 7, 125, 129}, 6, true, Side::Left},
        {{7, 647, 125, 129}, 6, true, Side::None},   {{0, 7, 217, 223}, 6, true, Side::Left},
        {{7, 647, 217, 223}, 6, true, Side::None},   {{74, 181, 129, 152}, 6, true, Side::Left},
        {{0, 321, 0, 180}, 3, false, Side::Left},    {{492, 640, 364, 448}, 3, false, Side::Right},
        {{71, 103, 156, 188}, 6, true, Side::Left},  {{430, 462, 156, 188}, 6, true, Side::Left},
        {{596, 624, 186, 214}, 6, true, Side::Right},
    };
    int bad = 0, corners = 0;
    for (const Piece &p : pieces)
    {
        corners += p3fes_panels::isHelpCorner(p.box, p.n, p.textured) ? 1 : 0;
        if (p3fes_panels::helpSide(p.box, p.n, p.textured, 640.0f) != p.side)
            bad++, std::printf("wrong: %g..%g %g..%g\n", p.box[0], p.box[1], p.box[2], p.box[3]);
    }
    // no other message piece is taken for a corner: a box's body, a letter, the dialogue's picture
    const Piece others[] = {{{0, 640, 129, 217}, 6, false, Side::None}, {{20, 273, 320, 342}, 6, true, Side::None}};
    for (const Piece &p : others)
        if (p3fes_panels::isHelpCorner(p.box, p.n, p.textured))
            bad++;
    bad += corners == 2 ? 0 : 1;
    std::printf("%s\n", bad ? "FAIL" : "ok");
    return bad ? 1 : 0;
}
