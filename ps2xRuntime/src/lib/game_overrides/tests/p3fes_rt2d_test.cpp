// Host test of p3fes_rt2d.h. From the repository root:
// g++ -std=gnu++20 -O2 ps2xRuntime/src/lib/game_overrides/tests/p3fes_rt2d_test.cpp -o rt2d-test && ./rt2d-test
#include "../p3fes_rt2d.h"

#include <cstdio>
#include <cstdlib>

using namespace p3fes_rt2d;
static std::vector<uint8_t> ram(0x2000000);
static void put(uint32_t a, float v) { std::memcpy(&ram[a], &v, 4); }
static void put(uint32_t a, uint32_t v) { std::memcpy(&ram[a], &v, 4); }
static void near(float a, float b, int line) { if (std::fabs(a - b) > 0.01f) { std::printf("line %d: %f, expected %f\n", line, a, b); std::exit(1); } }
#define NEAR(a, b) near(a, b, __LINE__)

int main()
{
    const uint32_t matrix = 0x10000, brush = 0x11000, points = 0x12000;
    put(kMatrixIndex, 1u);
    put(kMatrixStack + 4, matrix);
    put(matrix, 1.0f); put(matrix + 0x14, 1.0f); put(matrix + 0x30, 5.0f); // moved 5 to the right
    put(kBase, 1.0f); put(kBase + 0x14, 1.0f);
    put(kMetric + 8, 640.0f); put(kMetric + 12, 448.0f);
    put(kBrush, brush);
    // v = 1: red 0 to 200 along u; v = 0: red 100 all along; alpha 255; texture u = u, v = 1 - v
    put(brush, 0.0f); put(brush + 0x18, 200.0f); put(brush + 0x30, 100.0f);
    put(brush + 0x0C, 255.0f); put(brush + 0x3C, 255.0f);
    put(brush + 0x28, 1.0f); put(brush + 0x58, 1.0f); put(brush + 0x44, 1.0f);
    put(brush + 0x70, 2.0f);
    // the square (100,100) to (200,300), y up; the closing point is not sent
    const float xs[] = {100, 200, 200, 100}, ys[] = {100, 100, 300, 300};
    for (int i = 0; i < 4; ++i) { put(points + 24 * i + 4, xs[i]); put(points + 24 * i + 8, ys[i]); put(points + 24 * i + 20, 100.0f * i); }
    put(kFirst, points); put(kLast, points + 72); put(kCount, 4u); put(kLength, 300.0f);
    put(kMinX, 100.0f); put(kMinY, 100.0f); put(kScaleU, 0.01f); put(kScaleV, 0.005f);
    std::vector<Vertex> out;
    if (!buildStrip(ram.data(), ram.size(), false, 640, 448, out) || out.size() != 4) return 1;
    NEAR(out[0].x, 105); NEAR(out[0].y, 348); NEAR(out[0].color[0], 100); NEAR(out[0].v, 1); NEAR(out[0].color[3], 255);
    NEAR(out[1].x, 105); NEAR(out[1].y, 148); NEAR(out[1].color[0], 0); NEAR(out[1].v, 0);
    NEAR(out[2].x, 205); NEAR(out[2].y, 348); NEAR(out[2].u, 1);
    NEAR(out[3].x, 205); NEAR(out[3].y, 148); NEAR(out[3].color[0], 200);
    put(points + 16, 1.0f); // normal of the first point up, with an inset of 3
    put(kInset, 3.0f);
    if (!buildStrip(ram.data(), ram.size(), false, 640, 448, out)) return 1;
    NEAR(out[0].y, 351);
    put(kCount, 5u); put(kRepeated, 1u);
    if (!buildStrip(ram.data(), ram.size(), true, 640, 448, out) || out.size() != 8) return 1;
    NEAR(out[0].y, 353); NEAR(out[1].y, 349); NEAR(out[6].u, 1);
    // Values read on the Vita while a portrait was missing: the camera's metric, the 640 x 448 base matrix, and a first
    // point that is sent twice and so has no normal.
    put(kCount, 4u); put(kInset, 0.0f); put(matrix + 0x30, 0.0f);
    put(kMetric + 8, 0x3FE1E1E1u); put(kMetric + 12, 1.0f); put(kBase, 0x3B34B4B4u); put(kBase + 0x14, 0x3B124924u);
    put(points + 4, 202.0f); put(points + 8, 337.0f); put(points + 12, 0x7FFAB0CEu); put(points + 16, 0x7ECF77D7u);
    if (!buildStrip(ram.data(), ram.size(), false, 640, 448, out) || out.size() != 4) return 1;
    NEAR(out[0].x, 202); NEAR(out[0].y, 111);
    put(kLast, 0u);
    if (buildStrip(ram.data(), ram.size(), false, 640, 448, out)) return 1;
    std::puts("PASS");
}
