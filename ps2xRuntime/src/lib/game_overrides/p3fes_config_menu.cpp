#include "p3fes_config_menu.h"
#include "p3fes_guest_frame.h"
#include "p3fes_test_menu.h"
#include "../../../../p3fes/native_renderer/overlay.h"
#include "ps2_host_backend.h"

#include <atomic>
#include <cstdio>
#include <mutex>
#include <vector>

namespace p3fes_config_menu
{
namespace
{
using namespace p3fes_guest;
using Fn = PS2Runtime::RecompiledFunction;
constexpr U kGp = 0x7D2CF0u;
enum Hook : U { Piece, TitlePage, CampPage, HookCount };
constexpr U kEntry[HookCount]{0x155830u, 0x15B430u, 0x14F7D0u};
Fn g_guest[HookCount] = {};

// The page: +0 state (7 opens, 8 is used, 9 closes), +0x30 all pieces have arrived, +0x154 line, +0x158 seven settings
constexpr U kConfirm = 7u, kOurs = 8u;
constexpr float kPitch = 33.0f; // from line to line
bool g_value = false;           // what stands there. It counts once CONFIRM is pressed, like the others.

struct Note { int left = 0; float x = 0.0f, y = 0.0f; unsigned char alpha = 0u; bool chosen = false; };
std::mutex g_mutex;
Note g_label, g_help;

bool ours(const R5900Context *ctx, Hook hook) { return ctx->pc == kEntry[hook] && getRegU32(ctx, 28) == kGp; }
float real(const uint8_t *ram, U at)
{
    float value;
    std::memcpy(&value, ram + at, 4u);
    return value;
}

// A guest function beside what is going on, to its end
void run(uint8_t *ram, const R5900Context *ctx, PS2Runtime *runtime, U function, U a0, U a1, U a2, U a3, float f12 = 0.0f, float f13 = 0.0f, float f14 = 0.0f)
{
    R5900Context own = *ctx;
    const U back = getRegU32(ctx, 31);
    own.pc = function;
    own.f[12] = f12;
    own.f[13] = f13;
    own.f[14] = f14;
    SET_GPR_U32(&own, 29, getRegU32(ctx, 29) - 0x400u);
    SET_GPR_U32(&own, 4, a0);
    SET_GPR_U32(&own, 5, a1);
    SET_GPR_U32(&own, 6, a2);
    SET_GPR_U32(&own, 7, a3);
    for (U steps = 0u; own.pc != back && steps < 20000u && runtime->hasFunction(own.pc); ++steps)
        runtime->lookupFunction(own.pc)(ram, &own, runtime);
}

void drawNotes(int, int height)
{
    Note label, help;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        label = g_label;
        help = g_help;
        g_label.left -= g_label.left > 0;
        g_help.left -= g_help.left > 0;
    }
    if (label.left > 0)
        label.chosen ? draw(p3fes_menu_words::kLabel, label.x, label.y, height, 220u, 241u, 255u, label.alpha)
                     : draw(p3fes_menu_words::kLabel, label.x, label.y, height, 13u, 139u, 236u, label.alpha);
    if (help.left > 0)
    {
        draw(p3fes_menu_words::kHelp1, help.x, help.y, height, 8u, 46u, 72u, help.alpha);
        draw(p3fes_menu_words::kHelp2, help.x, help.y + 22.0f, height, 8u, 46u, 72u, help.alpha);
    }
}

// 0x155830(piece, pictures, number, line, settings): draws one piece of the page. The game has lines 0 to 7.
void pieceHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U piece = getRegU32(ctx, 4), pictures = getRegU32(ctx, 5), number = getRegU32(ctx, 6), line = getRegU32(ctx, 7);
    if (!ours(ctx, Piece) || !inRam(piece, 0x44u) || !inRam(pictures, 8u))
        return g_guest[Piece](ram, ctx, runtime);
    const float x = real(ram, piece + 0x38u), y = real(ram, piece + 0x3Cu), z = real(ram, piece + 0x24u), under = y + 8.0f * kPitch;
    const uint8_t alpha = ram[piece + 0x40u];
    const auto sprite = [&](U picture, U part, float px, float py) { run(ram, ctx, runtime, 0x1159F0u, 0u, picture, part, alpha, px, py, z); };
    // Menus of the whole screen stand in the middle of the wide one: 448 lines on 544, 640 columns with 91 free on both sides.
    constexpr float scale = 544.0f / 448.0f, edge = (960.0f - 640.0f * scale) * 0.5f;
    const auto note = [&](Note &to, float px, float py) {
        std::lock_guard<std::mutex> lock(g_mutex);
        to = {2, edge + px * scale, py * scale, static_cast<uint8_t>(255u - alpha), line == kOurs}; // the game says how much one sees through
        p3fes::native_renderer::g_configNote.store(&drawNotes, std::memory_order_release);
    };
    const U first = word(ram, pictures);
    switch (number)
    {
    case 2u: // the ends of the line
        sprite(first, 0xEu, x, under);
        sprite(first, 0xEu, x + 292.0f, under);
        break;
    case 4u: // ON and OFF
        sprite(first, 0x9Au, x, under);
        break;
    case 5u: // the one that is chosen
        g_value ? sprite(first, 0x9Cu, x, under) : sprite(first, 0x9Du, x + 44.0f, under);
        break;
    case 6u:
        note(g_label, x + 1.0f, under + 2.6f);
        break;
    case 99u: // the explanation, a picture for each line: ours has none
        if (line == kOurs)
        {
            const U second = word(ram, pictures + 4u), buttons = word(ram, 0x833BA0u);
            sprite(second, 0u, x, y);
            sprite(second, 0xDu, x + 16.0f, y);
            sprite(buttons, 0u, x + 102.0f, y + 30.0f);
            sprite(buttons, 1u, x + 169.0f, y + 30.0f);
            note(g_help, x - 345.0f + 7.0f, y + 3.5f);
            ctx->pc = getRegU32(ctx, 31);
            return;
        }
        break;
    default:
        break;
    }
    g_guest[Piece](ram, ctx, runtime);
}

void page(uint8_t *ram, const R5900Context *ctx, PS2Runtime *runtime)
{
    constexpr U kPressed = 0x7E094Eu, kRepeated = 0x7E0952u, kStickPressed = 0x7E0958u, kStickRepeated = 0x7E095Au;
    constexpr U kUp = 0x1000u, kRight = 0x2000u, kDown = 0x4000u, kLeft = 0x8000u, kCross = 0x40u;
    const U task = getRegU32(ctx, 4), work = inRam(task, 0x40u) ? word(ram, task + 0x3Cu) : 0u;
    if (!inRam(work, 0x17Cu))
        return;
    const U state = word(ram, work);
    if (state == 7u)
        g_value = p3fes_test_menu::allowed();
    if (state != 8u || word(ram, work + 0x30u) == 0u)
        return;
    const U line = word(ram, work + 0x154u), pressed = half(ram, kPressed) | half(ram, kStickPressed), repeated = half(ram, kRepeated) | half(ram, kStickRepeated);
    const auto taken = [&](U buttons) { // the page itself must not see them
        for (const U at : {kPressed, kRepeated, kStickPressed, kStickRepeated})
            putHalf(ram, at, half(ram, at) & ~buttons & 0xFFFFu);
    };
    const auto go = [&](U to) {
        put(ram, work + 0x154u, to);
        run(ram, ctx, runtime, 0x10A4E0u, 0u, 0u, 0u, 0u);
        taken(kUp | kDown);
    };
    if (line == kConfirm && (half(ram, kPressed) & kCross) != 0u)
    {
        if (g_value != p3fes_test_menu::allowed())
            p3fes_test_menu::allow(g_value);
    }
    else if (line == kConfirm && (repeated & kDown) != 0u && (repeated & kUp) == 0u)
        go(kOurs);
    else if (line == 0u && (pressed & kUp) != 0u)
        go(kOurs);
    else if (line == kOurs)
    {
        if ((repeated & kUp) != 0u)
            go(kConfirm);
        else if ((repeated & kDown) != 0u)
        {
            if ((pressed & kDown) != 0u) // from the last line to the first only with a new press, as in the game
                go(0u);
        }
        else if ((pressed & (kLeft | kRight)) != 0u)
        {
            // ON stands on the left
            const bool on = (pressed & kLeft) != 0u;
            if (on != g_value)
                run(ram, ctx, runtime, 0x10A4E0u, 0u, 0u, 0u, 5u);
            g_value = on;
        }
        taken(kUp | kDown | kLeft | kRight | kCross);
    }
}
void titleHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (ours(ctx, TitlePage))
        page(ram, ctx, runtime);
    g_guest[TitlePage](ram, ctx, runtime);
}
void campHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (ours(ctx, CampPage))
        page(ram, ctx, runtime);
    g_guest[CampPage](ram, ctx, runtime);
}
}

void draw(const p3fes_menu_words::Word &word, float x, float y, int height, unsigned char red, unsigned char green, unsigned char blue, unsigned char alpha)
{
#ifdef PLATFORM_VITA
    static struct { const p3fes_menu_words::Word *word; Texture2D texture; } made[8] = {};
    for (auto &one : made)
    {
        if (!one.word)
        {
            std::vector<uint8_t> texels(static_cast<size_t>(word.width) * word.height * 4u, 255u);
            for (int i = 0; i < word.width * word.height; ++i)
                texels[i * 4 + 3] = static_cast<uint8_t>((word.shades[i / 2] >> (i % 2 * 4) & 15) * 17);
            Image image{};
            image.data = texels.data();
            image.width = word.width;
            image.height = word.height;
            image.mipmaps = 1;
            image.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
            one = {&word, LoadTextureFromImage(image)};
        }
        if (one.word != &word)
            continue;
        const float scale = static_cast<float>(height) / 544.0f, w = static_cast<float>(word.width), h = static_cast<float>(word.height);
        DrawTexturePro(one.texture, Rectangle{0.0f, 0.0f, w, h}, Rectangle{x * scale, y * scale, w * scale, h * scale}, Vector2{0.0f, 0.0f}, 0.0f, Color{red, green, blue, alpha});
        return;
    }
#else
    (void)word, (void)x, (void)y, (void)height, (void)red, (void)green, (void)blue, (void)alpha;
#endif
}

bool install(PS2Runtime &runtime)
{
    constexpr Fn hooks[HookCount]{&pieceHook, &titleHook, &campHook};
    bool all = true;
    for (U i = 0u; i < HookCount; ++i)
    {
        const Fn current = runtime.hasFunction(kEntry[i]) ? runtime.lookupFunction(kEntry[i]) : nullptr;
        if (!current || current == hooks[i])
        {
            all &= current != nullptr;
            continue;
        }
        g_guest[i] = current;
        all &= runtime.replaceFunction(kEntry[i], hooks[i]);
    }
    std::fprintf(stderr, "[p3fes-config] test menu %s%s\n", p3fes_test_menu::allowed() ? "allowed" : "not allowed", all ? "" : ", NOT all hooks are in place");
    return all;
}
}
