// Host test for p3fes_panels::pinCorners on the HUD of Tartarus 2F, captured on a physical Vita.
// Build from the repository root: g++ -std=gnu++20 -I ps2xRuntime/src/lib/game_overrides <this file> -o panels_test
#include "p3fes_screen_panels.h"

#include <cstdio>

int main()
{
    struct Piece { int slot; std::array<float, 4> box; p3fes_panels::Side side; };
    constexpr auto Left = p3fes_panels::Side::Left, Right = p3fes_panels::Side::Right, None = p3fes_panels::Side::None;
    static const Piece pieces[] = {
        {78, {7.0f, 95.0f, 227.0f, 313.0f}, Left},
        {79, {95.0f, 183.0f, 227.0f, 313.0f}, Left},
        {80, {7.0f, 95.0f, 313.0f, 399.0f}, Left},
        {81, {95.0f, 183.0f, 313.0f, 399.0f}, Left},
        {138, {149.6f, 166.6f, 234.5f, 249.5f}, Left},
        {139, {47.7f, 66.7f, 327.1f, 345.1f}, Left},
        {174, {32.0f, 243.0f, 175.0f, 251.0f}, Left},
        {175, {-44.0f, 32.0f, 175.0f, 377.0f}, Left},
        {176, {-44.0f, 158.0f, 377.0f, 453.0f}, Left},
        {177, {158.0f, 243.0f, 251.0f, 453.0f}, Left},
        {178, {82.0f, 108.0f, 301.0f, 327.0f}, Left},
        {179, {140.0f, 177.0f, 233.0f, 270.0f}, Left},
        {180, {104.0f, 141.0f, 251.0f, 288.0f}, Left},
        {181, {176.0f, 213.0f, 269.0f, 306.0f}, Left},
        {182, {104.0f, 123.0f, 287.0f, 306.0f}, Left},
        {183, {140.0f, 159.0f, 287.0f, 306.0f}, Left},
        {184, {158.0f, 177.0f, 287.0f, 306.0f}, Left},
        {185, {14.0f, 33.0f, 305.0f, 324.0f}, Left},
        {186, {32.0f, 51.0f, 305.0f, 324.0f}, Left},
        {187, {86.0f, 105.0f, 305.0f, 324.0f}, Left},
        {188, {104.0f, 123.0f, 305.0f, 324.0f}, Left},
        {189, {122.0f, 141.0f, 305.0f, 324.0f}, Left},
        {190, {140.0f, 159.0f, 305.0f, 324.0f}, Left},
        {191, {158.0f, 177.0f, 305.0f, 324.0f}, Left},
        {192, {14.0f, 33.0f, 323.0f, 342.0f}, Left},
        {193, {32.0f, 51.0f, 323.0f, 342.0f}, Left},
        {194, {50.0f, 69.0f, 323.0f, 342.0f}, Left},
        {195, {68.0f, 87.0f, 323.0f, 342.0f}, Left},
        {196, {104.0f, 123.0f, 323.0f, 342.0f}, Left},
        {197, {140.0f, 159.0f, 323.0f, 342.0f}, Left},
        {198, {50.0f, 69.0f, 341.0f, 360.0f}, Left},
        {199, {68.0f, 87.0f, 341.0f, 360.0f}, Left},
        {200, {86.0f, 105.0f, 341.0f, 360.0f}, Left},
        {201, {104.0f, 123.0f, 341.0f, 360.0f}, Left},
        {202, {68.0f, 105.0f, 359.0f, 396.0f}, Left},
        {204, {194.0f, 321.0f, 399.0f, 434.0f}, Left},
        {205, {-206.0f, 194.0f, 399.0f, 434.0f}, Left},
        {206, {14.0f, 23.0f, 415.0f, 423.0f}, Left},
        {207, {24.8f, 52.8f, 403.0f, 431.0f}, Left},
        {208, {37.4f, 65.4f, 403.0f, 431.0f}, Left},
        {209, {53.0f, 81.0f, 403.0f, 431.0f}, Left},
        {210, {65.2f, 93.2f, 403.0f, 431.0f}, Left},
        {211, {81.0f, 109.0f, 403.0f, 431.0f}, Left},
        {212, {90.6f, 118.6f, 403.0f, 431.0f}, Left},
        {213, {97.5f, 125.5f, 403.0f, 431.0f}, Left},
        {214, {110.9f, 138.9f, 403.0f, 431.0f}, Left},
        {215, {123.1f, 151.1f, 403.0f, 431.0f}, Left},
        {216, {554.0f, 608.0f, 342.0f, 398.0f}, Right},
        {217, {554.0f, 608.0f, 342.0f, 398.0f}, Right},
        {218, {578.0f, 629.0f, 363.0f, 402.0f}, Right},
        {219, {584.0f, 616.0f, 370.0f, 390.0f}, Right},
        {220, {584.0f, 616.0f, 375.0f, 395.0f}, Right},
        {221, {514.0f, 640.0f, 23.0f, 147.0f}, Right},
        {222, {390.0f, 646.0f, -8.0f, 73.0f}, Right},
        {223, {584.0f, 636.0f, 57.0f, 105.0f}, Right},
        {224, {595.0f, 625.0f, 67.0f, 95.0f}, Right},
        {225, {584.0f, 636.0f, 57.0f, 105.0f}, Right},
        {226, {532.0f, 549.0f, 15.0f, 28.0f}, Right},
        {227, {548.0f, 557.0f, 15.0f, 28.0f}, Right},
        {228, {574.0f, 591.0f, 15.0f, 28.0f}, Right},
        {229, {592.0f, 624.0f, 13.0f, 28.0f}, Right},
        {230, {528.0f, 628.0f, 29.0f, 56.0f}, Right},
        {231, {514.0f, 562.0f, 66.0f, 80.0f}, Right},
        {232, {571.0f, 588.0f, 67.0f, 80.0f}, Right},
        // four party portraits, one above the other
        {310, {554.0f, 608.0f, 160.0f, 216.0f}, Right},
        {311, {578.0f, 629.0f, 181.0f, 220.0f}, Right},
        {312, {554.0f, 608.0f, 221.0f, 277.0f}, Right},
        {313, {554.0f, 608.0f, 282.0f, 338.0f}, Right},
        // not corner elements: a choice box, a line of text near the margin, a lone letter, a wide panel
        {300, {330.0f, 540.0f, 180.0f, 260.0f}, None},
        {301, {14.0f, 300.0f, 120.0f, 140.0f}, None},
        {302, {630.0f, 639.0f, 300.0f, 320.0f}, None},
        {303, {-10.0f, 500.0f, -80.0f, -20.0f}, None},
    };
    std::vector<std::array<float, 4>> boxes(400), extent;
    std::vector<int32_t> slots, root;
    std::vector<p3fes_panels::Side> side;
    for (const Piece &piece : pieces)
    {
        slots.push_back(piece.slot);
        boxes[static_cast<size_t>(piece.slot)] = piece.box;
    }
    p3fes_panels::pinCorners(slots, boxes, 640.0f, root, extent, side);
    int bad = 0;
    for (size_t i = 0; i < slots.size(); ++i)
        if (side[i] != pieces[i].side)
        {
            std::printf("slot %d: side %d, expected %d\n", slots[i], static_cast<int>(side[i]), static_cast<int>(pieces[i].side));
            ++bad;
        }
    // "Kenji Tomochika" with a choice box over its end, then the message, then a choice (July 7 and the classroom, captured)
    const std::vector<std::array<float, 4>> letters = {{200.0f, 600.0f, 264.0f, 350.0f}, {180.0f, 212.0f, 315.0f, 347.0f}, {192.0f, 224.0f, 317.0f, 349.0f},
        {212.0f, 244.0f, 315.0f, 347.0f}, {46.0f, 78.0f, 355.0f, 387.0f}, {64.0f, 96.0f, 355.0f, 387.0f}, {231.0f, 259.0f, 296.0f, 324.0f}, {246.0f, 274.0f, 298.0f, 326.0f}};
    const std::vector<int32_t> layer(letters.size(), 0);
    const size_t starts[] = {0u, 1u, 1u, 1u, 4u, 4u, 6u, 6u};
    for (size_t i = 0; i < letters.size(); ++i)
        if (p3fes_panels::startOfLine(letters, layer, i) != starts[i])
            std::printf("letter %zu starts at %zu\n", i, p3fes_panels::startOfLine(letters, layer, i)), ++bad;
    // The arrow on the message box, in the bounce (a piece of its own) and beside a choice box
    const std::vector<p3fes_panels::StripPanel> panels = {{1.0f, 24.0f, 616.0f, 320.0f, 440.0f, true, 0}, {1.0f, 330.0f, 540.0f, 180.0f, 260.0f, false, 3},
        {1.0f, 568.0f, 596.0f, 396.0f, 424.0f, false, 5}, {1.0f, 400.0f, 420.0f, 200.0f, 220.0f, false, 6}, {2.0f, 568.0f, 596.0f, 396.0f, 424.0f, false, 7}};
    const bool on[] = {false, false, true, false, false};
    for (size_t i = 0; i < panels.size(); ++i)
        if (p3fes_panels::smallOnBox(panels, panels[i]) != on[i])
            std::printf("panel %zu on the box: %d\n", i, !on[i]), ++bad;
    std::printf("%s: %zu pieces\n", bad ? "FAILED" : "PASS", slots.size());
    return bad != 0;
}
