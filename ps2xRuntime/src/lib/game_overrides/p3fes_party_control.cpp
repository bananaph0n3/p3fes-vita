#include "p3fes_party_control.h"
#include "p3fes_config_menu.h"
#include "p3fes_guest_frame.h"
#include "../../../../p3fes/native_renderer/overlay.h"
#include "ps2_host_backend.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace p3fes_party_control
{
namespace
{
using namespace p3fes_guest;
using Fn = PS2Runtime::RecompiledFunction;
constexpr U kGp = 0x7D2CF0u, kDirect = 11u, kFreely = 1u, kAssign = 7u, kOrgia = 10u;
constexpr U kBattle = kGp - 0x4904u, kMenu = kGp - 0x4A08u;
// Action: +0x14 the state that follows Ready to choose, +0x30 unit. Unit: +0xA2 side (0 = ours), +0xA4 who, +0xA2C his values
// (+0x10 the tactic, which is also what a save keeps).
constexpr U kTactics = 0x83395Cu, kMember = 868u, kMembers = 10u;
constexpr U kStateReady = 2u, kStateCommand = 5u, kStateAi = 8u;
// The command menu: +0x2E0 lines of the tactics page (24 bytes: +4 kind, 0 all, 1 one; +0xC who; +0x10 tactic), +0x3B0 the
// tactics to choose from (room for ten), +0x3D8 their letters (four at a time), +0x400 shown, +0x404 how many
constexpr U kLines = 0x2E0u, kChoice = 0x3B0u, kLetters = 0x3D8u, kShown = 0x400u, kCount = 0x404u;
constexpr U kLine = 0x7700u, kTop = 0x772Cu, kRows = 0x7730u, kCursor = 0x7734u, kTotal = 0x7738u, kOff = 0x77A0u;
constexpr U kPersonaOff = 8u, kEscapeOff = 0x10u;
constexpr U kGetFlag = 0x16F190u, kRememberTactics = 0x187u;
// Room for our texts: lines the game only prints for its makers ("OPERATION : OFF" and the like)
constexpr U kAllMembers = 0x685020u, kName = 0x685040u, kNames = 0x684F00u, kAllMembersAt = kGp - 0x68DCu;
constexpr char kNameText[16] = "Direct Commands", kAllMembersText[12] = "All Members";

enum Hook : U { SetState, Command, CommandTask, UnitByMember, PersonaByMember, FusionSpell, TacticList, HelpText, AiScript, Create, Title, Question, Timeline, CommandStep, HookCount };
constexpr U kEntry[HookCount]{0x299D60u, 0x28BD10u, 0x2BF3F0u, 0x1FF500u, 0x174800u, 0x30C0C0u, 0x2057C0u, 0x3A5540u, 0x2C6F50u, 0x27CED0u, 0x265030u, 0x39F410u, 0x36D030u, 0x28BF80u};
Fn g_guest[HookCount];
std::atomic<bool> g_on{false};
U g_member = 0u; // whose commands are being chosen, if it is a friend
U g_last[kMembers + 1u];
unsigned long long g_turns, g_lists;

bool ours(const R5900Context *ctx, Hook hook) { return ctx->pc == kEntry[hook] && getRegU32(ctx, 28) == kGp; }
U tacticAt(U member) { return kTactics + kMember * member; }

// The unit of an action, if it is one of ours other than the main character
U friendOf(const uint8_t *ram, U action)
{
    const U unit = inRam(action, 0x4ACu) ? word(ram, action + 0x30u) : 0u;
    if (!inRam(unit, 0xA30u) || ram[unit + 0xA2u] != 0u || half(ram, unit + 0xA4u) < 2u || half(ram, unit + 0xA4u) > kMembers || !inRam(word(ram, unit + 0xA2Cu), 0x14u))
        return 0u;
    return unit;
}

void texts(uint8_t *ram)
{
    std::memcpy(ram + kName, kNameText, sizeof(kNameText));
    if (word(ram, kAllMembersAt) == kNames + 4u * (kDirect - 1u)) // the names' table ends where this text is; a translated disc has its own elsewhere
    {
        std::memcpy(ram + kAllMembers, kAllMembersText, sizeof(kAllMembersText));
        put(ram, kAllMembersAt, kAllMembers);
    }
    put(ram, kNames + 4u * (kDirect - 1u), kName); // number 11
}

// A guest function can stop in the middle (its thread's time is up) and goes on from there later. These run it to its end.
bool finish(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime, U back)
{
    for (U steps = 0u; ctx->pc != back; ++steps)
    {
        if (steps >= 20000u || !runtime->hasFunction(ctx->pc))
            return false;
        runtime->lookupFunction(ctx->pc)(ram, ctx, runtime);
    }
    return true;
}
// A guest function with up to five numbers, called beside what is going on.
U run(uint8_t *ram, const R5900Context *ctx, PS2Runtime *runtime, U function, U a0 = 0u, U a1 = 0u, U a2 = 0u, U a3 = 0u, U t0 = 0u)
{
    R5900Context own = *ctx;
    own.pc = function;
    own.f[12] = 0.0f;
    SET_GPR_U32(&own, 29, getRegU32(ctx, 29) - 0x400u);
    SET_GPR_U32(&own, 4, a0);
    SET_GPR_U32(&own, 5, a1);
    SET_GPR_U32(&own, 6, a2);
    SET_GPR_U32(&own, 7, a3);
    SET_GPR_U32(&own, 8, t0);
    if (!runtime->hasFunction(function) || !finish(ram, &own, runtime, getRegU32(ctx, 31)))
        return 0u;
    return getRegU32(&own, 2);
}
U ask(uint8_t *ram, const R5900Context *ctx, PS2Runtime *runtime, U function, U a0) { return run(ram, ctx, runtime, function, a0); }

// A fight begins. The friends start with Direct Commands, unless the game's own "remember tactics" is on: then they keep what
// they had. Without the option nobody may have a tactic the original does not know.
void createHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (ours(ctx, Create))
    {
        const bool on = g_on, remember = on && ask(ram, ctx, runtime, kGetFlag, kRememberTactics) != 0u;
        if (on)
            texts(ram);
        for (U member = 2u; member <= kMembers; ++member)
        {
            uint8_t &tactic = ram[tacticAt(member)];
            if (!on && tactic == kDirect)
                tactic = kFreely;
            else if (on && !remember && tactic == kFreely)
                tactic = kDirect;
            g_last[member] = tactic;
        }
        g_member = 0u;
    }
    g_guest[Create](ram, ctx, runtime);
}

// btlActionSetState: a friend gets ready and will ask the AI what to do. With Direct Commands he gets the menu instead.
void setStateHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U action = getRegU32(ctx, 4);
    if (ours(ctx, SetState) && g_on && (getRegU32(ctx, 5) & 0xFFFFu) == kStateReady)
        if (const U unit = friendOf(ram, action))
        {
            const U member = half(ram, unit + 0xA4u);
            uint8_t &tactic = ram[word(ram, unit + 0xA2Cu) + 0x10u];
            if (tactic == kFreely && g_last[member] == kOrgia) // after Orgia Mode the game goes back to its first tactic
                tactic = kDirect;
            g_last[member] = tactic;
            if (tactic == kDirect && half(ram, action + 0x14u) == kStateAi)
            {
                putHalf(ram, action + 0x14u, kStateCommand);
                ++g_turns;
            }
        }
    g_guest[SetState](ram, ctx, runtime);
}

void commandHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (ours(ctx, Command))
    {
        const U unit = friendOf(ram, getRegU32(ctx, 4));
        g_member = unit ? half(ram, unit + 0xA4u) : 0u;
    }
    g_guest[Command](ram, ctx, runtime);
}

// Which commands there are: only the main character changes his Persona or gives the sign to run.
void commandTaskHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime) { g_guest[CommandTask](ram, ctx, runtime); }
void commandStepHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (ours(ctx, CommandStep) && g_member != 0u)
        if (const U menu = word(ram, kMenu); inRam(menu, 0x77B0u))
            put(ram, menu + kOff, word(ram, menu + kOff) | kPersonaOff | kEscapeOff);
    g_guest[CommandStep](ram, ctx, runtime);
}

// The pages of the menu ask for member 1. They get the one whose turn it is.
void unitHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (ours(ctx, UnitByMember) && g_member != 0u && getRegU32(ctx, 4) == 1u)
        SET_GPR_U32(ctx, 4, g_member);
    g_guest[UnitByMember](ram, ctx, runtime);
}
bool skillPage(U back) { return back == 0x2020A4u || back == 0x201F3Cu; }
void personaHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (ours(ctx, PersonaByMember) && g_member != 0u && getRegU32(ctx, 4) == 1u && skillPage(getRegU32(ctx, 31)))
        SET_GPR_U32(ctx, 4, g_member);
    g_guest[PersonaByMember](ram, ctx, runtime);
}
// The spell of two Personas together, which only the main character can have. In the hands of a friend it ends the game.
void fusionHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U back = getRegU32(ctx, 31);
    if (ours(ctx, FusionSpell) && g_member != 0u && (back == 0x2020D4u || back == 0x201F58u))
    {
        SET_GPR_U32(ctx, 2, 0u);
        ctx->pc = back;
        return;
    }
    g_guest[FusionSpell](ram, ctx, runtime);
}

// The list of tactics to choose from gets one more line at the end.
void listHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const bool mine = ours(ctx, TacticList) && g_on;
    const U back = getRegU32(ctx, 31);
    if (mine)
        texts(ram);
    g_guest[TacticList](ram, ctx, runtime);
    const U menu = word(ram, kMenu);
    if (!mine || !finish(ram, ctx, runtime, back) || !inRam(menu, 0x77B0u))
        return;
    U count = word(ram, menu + kCount);
    const U before = count, chosen = word(ram, menu + kCursor);
    if (count == 0u || count > 10u)
        return;
    if (count == 10u) // Aigis, when all are known. Whoever is commanded does not need "Assign Target".
    {
        U to = 0u;
        for (U i = 0u; i < count; ++i)
            if (const U tactic = word(ram, menu + kChoice + 4u * i); tactic != kAssign)
                put(ram, menu + kChoice + 4u * to++, tactic);
        count = to;
        if (count == 10u)
            return;
    }
    put(ram, menu + kChoice + 4u * count, kDirect);
    // The line that was chosen. The game puts the cursor behind the last one when it does not know the tactic.
    const U line = menu + kLines + 24u * word(ram, menu + kLine);
    U cursor = chosen;
    if (inRam(line, 24u) && word(ram, line + 4u) == 1u)
    {
        cursor = 0u;
        for (U i = 0u; i <= count; ++i)
            if (word(ram, menu + kChoice + 4u * i) == word(ram, line + 0x10u))
                cursor = i;
    }
    ++count;
    const U old = word(ram, menu + kShown), shown = count < 4u ? count : 4u;
    const U top = cursor == count - 1u ? count - shown : cursor > shown - 2u ? cursor - (shown - 2u) : 0u;
    put(ram, menu + kCount, count);
    put(ram, menu + kTotal, count);
    put(ram, menu + 0x6A00u, count);
    put(ram, menu + kCursor, cursor);
    put(ram, menu + 0x6A04u, cursor);
    put(ram, menu + kTop, top);
    put(ram, menu + 0x6A08u, top);
    if (shown > old)
    {
        put(ram, menu + kShown, shown);
        put(ram, menu + kRows, shown);
        put(ram, menu + 0x6A0Cu, shown);
        const U row = shown - 1u, text = run(ram, ctx, runtime, 0x3B0970u, kName, 2u);
        put(ram, menu + kLetters + 4u * row, text);
        run(ram, ctx, runtime, 0x3B0D70u, text, 0x1450u, (18u * row + 0x118u) * 8u);
        run(ram, ctx, runtime, 0x3B2C60u, text);
        run(ram, ctx, runtime, 0x3B0E20u, text, ~0u);
        put(ram, menu + 0x64B0u + 0x110u * (shown - 1u), 0u);
        put(ram, menu + 0x64B4u + 0x110u * (shown - 1u), word(ram, menu + kLetters + 4u * (shown - 1u)));
    }
    ++g_lists;
    if (g_lists <= 8u)
        std::fprintf(stderr, "[p3fes-party] tactics to choose from: %u -> %u, cursor %u -> %u, first line %u\n", before, count, chosen, cursor, top);
}

// The line that explains a tactic. There is no text for number 11 on the disc: the first one is shown with our letters in the
// place of its own. What stands before its first letter and after its last one is kept: it says how to write.
constexpr U kHelp = 0x684F58u, kHelpRoom = 0xC0u; // more lines for the makers, "ATTACK : OFF" to "ESCAPE : ON"
constexpr char kHelpText[] = "Choose their actions yourself.";
void helpHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (ours(ctx, HelpText) && getRegU32(ctx, 31) == 0x20622Cu && getRegU32(ctx, 10) == kDirect - 1u)
    {
        SET_GPR_U32(ctx, 10, 0u);
        const U texts = 0x959EECu + 52u * (getRegU32(ctx, 9) & 0xFFu), info = inRam(texts, 4u) ? word(ram, texts) : 0u;
        const U list = inRam(info, 8u) ? word(ram, info + 4u) : 0u, message = inRam(list, 0x28u) ? word(ram, list + 0x24u) : 0u;
        const U text = inRam(message, 0x20u) ? word(ram, message + 0x1Cu) : 0u;
        if (text >= 0x1000u && text < PS2_RAM_SIZE - 512u)
        {
            U size = 0u, from = 0u, to = 0u;
            while (size < 256u && ram[text + size] != 0u)
                ++size;
            const auto letter = [&](U at) { return ram[text + at] >= 0x20u && ram[text + at] < 0x7Fu; };
            while (from < size && !(letter(from) && letter(from + 1u) && letter(from + 2u)))
                ++from;
            for (to = size; to > from && !letter(to - 1u);)
                --to;
            static bool told = false;
            if (!told)
            {
                told = true;
                std::fprintf(stderr, "[p3fes-party] help text at %X, %u bytes, letters %u to %u:", text, size, from, to);
                for (U k = 0u; k < size + 1u; ++k)
                    std::fprintf(stderr, " %02X", ram[text + k]);
                std::fprintf(stderr, "\n");
            }
            constexpr U letters = sizeof(kHelpText) - 1u;
            if (from + letters + (size - to) + 1u <= kHelpRoom)
            {
                constexpr U own = kHelp;
                std::memcpy(ram + own, ram + text, from);
                std::memcpy(ram + own + from, kHelpText, letters);
                std::memcpy(ram + own + from + letters, ram + text + to, size - to + 1u);
                put(ram, message + 0x1Cu, own);
                g_guest[HelpText](ram, ctx, runtime);
                put(ram, message + 0x1Cu, text);
                return;
            }
        }
    }
    g_guest[HelpText](ram, ctx, runtime);
}

// The AI has no script for number 11. If it is asked all the same (a friend who lost his head), he acts freely.
void scriptHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    const U unit = ours(ctx, AiScript) ? friendOf(ram, getRegU32(ctx, 4)) : 0u;
    const U at = unit ? word(ram, unit + 0xA2Cu) + 0x10u : 0u;
    const bool direct = at != 0u && ram[at] == kDirect;
    if (direct)
        ram[at] = kFreely;
    g_guest[AiScript](ram, ctx, runtime);
    if (direct)
        ram[at] = kDirect;
}

// The menu of the title screen: a line of our own under the game's entries (which are pictures), and TRIANGLE to change it.
constexpr U kTitleWork = 0x7CE388u, kTitleState = 9u, kPressed = 0x7E094Eu, kTriangle = 0x10u;
std::atomic<int> g_titleLeft{0}; // pictures until the line goes, if the title screen does not come back
void drawTitleNote(int width, int height)
{
#ifdef PLATFORM_VITA
    if (g_titleLeft.load(std::memory_order_relaxed) <= 0 || g_titleLeft.fetch_sub(1, std::memory_order_relaxed) <= 0)
        return;
    if (g_on)
        p3fes_config_menu::draw(p3fes_menu_words::kTitleOn, 124.0f, 487.0f, height, 150u, 225u, 255u, 255u);
    else
        p3fes_config_menu::draw(p3fes_menu_words::kTitleOff, 124.0f, 487.0f, height, 100u, 112u, 160u, 255u);
#endif
    (void)width;
    (void)height;
}
void titleHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (ours(ctx, Title))
    {
        const U work = word(ram, kTitleWork);
        const bool menu = inRam(work, 0x20u) && word(ram, work + 4u) == kTitleState;
        if (menu && g_titleLeft.load(std::memory_order_relaxed) > 0 && (half(ram, kPressed) & kTriangle) != 0u)
        {
            setEnabled(!g_on);
            run(ram, ctx, runtime, 0x10A4E0u, 0u, 0u, 0u, 3u); // the sound of a menu
        }
        g_titleLeft.store(menu ? 12 : 0, std::memory_order_relaxed);
        p3fes::native_renderer::g_titleNote.store(menu ? &drawTitleNote : nullptr, std::memory_order_release);
    }
    g_guest[Title](ram, ctx, runtime);
}

// New Game: after the difficulty has been confirmed (in The Answer, which asks nothing, after its one message) the window of
// the event asks one more question. The object of its messages: +8 window, +0xC state (0 done), +0x10 message, +0x14 choices,
// +0x18 where the answer goes, +0x1C answer. The event goes on when the state is 0, so ours stands before its next step.
struct Asked { U object = 0u, window = 0u, saved[4] = {}; } g_asked;
U question(uint8_t *ram, PS2Runtime *runtime)
{
    static U at = 0u;
    constexpr U size = 0x300u;
    if (at == 0u)
        at = runtime->guestMalloc(size, 16u);
    if (!inRam(at, size))
        return 0u;
    std::memset(ram + at, 0, size);
    U end = at + 0x40u;
    const auto name = [&](const char *text) {
        const U here = end;
        std::snprintf(reinterpret_cast<char *>(ram + here), 24u, "%s", text);
        end += 24u;
        return here;
    };
    const auto text = [&](const char *line, bool page) { // colour, letters, for a page its end
        const U here = end;
        const uint8_t before[]{0xF2u, 0x08u, 0xFFu, 0xFFu, 0xF1u, 0x3Fu}, after[]{0x0Au, 0xF1u, 0x04u, 0x00u};
        std::memcpy(ram + end, before, sizeof(before));
        end += sizeof(before);
        std::memcpy(ram + end, line, std::strlen(line));
        end += static_cast<U>(std::strlen(line));
        if (page)
            std::memcpy(ram + end, after, sizeof(after));
        end += page ? sizeof(after) : 1u;
        return here;
    };
    const char *const pages[]{"> In the original game, your party\nmembers decide their own actions\nin battle.",
                              "> Do you want to control them\ndirectly? You can change this later\non the title screen."};
    const char *const choices[]{"No (original)", "Yes"};
    const U message = name("PARTY_CONTROL");
    putHalf(ram, message + 0x18u, 2u);
    putHalf(ram, message + 0x1Au, 0xFFFFu);
    end = message + 0x1Cu + 8u + 4u;
    const U from = end;
    for (U i = 0u; i < 2u; ++i)
        put(ram, message + 0x1Cu + 4u * i, text(pages[i], true));
    put(ram, message + 0x24u, end - from);
    end = (end + 3u) & ~3u;
    const U selection = name("PARTY_CONTROL_SEL");
    putHalf(ram, selection + 0x1Au, 2u);
    end = selection + 0x20u + 8u + 4u;
    const U first = end;
    for (U i = 0u; i < 2u; ++i)
        put(ram, selection + 0x20u + 4u * i, text(choices[i], false));
    put(ram, selection + 0x28u, end - first);
    put(ram, at, 7u);
    put(ram, at + 4u, size);
    std::memcpy(ram + at + 8u, "MSG1", 4u);
    put(ram, at + 0x18u, 2u);
    put(ram, at + 0x1Cu, 0x00020001u); // the pointers are addresses already
    put(ram, at + 0x20u, 0u);
    put(ram, at + 0x24u, message);
    put(ram, at + 0x28u, 1u);
    put(ram, at + 0x2Cu, selection);
    put(ram, at + 0x30u, message);
    return at;
}
U g_before = 0u; // the state of the window before its step
void questionHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
{
    if (const U object = getRegU32(ctx, 4); ours(ctx, Question) && inRam(object, 0x20u))
        g_before = word(ram, object + 0xCu);
    g_guest[Question](ram, ctx, runtime);
}
void askHere(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime, U work);
void timelineHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime) // right after the window's step
{
    if (const U work = getRegU32(ctx, 4); ours(ctx, Timeline) && g_before != 0u && inRam(work, 0x970u))
    {
        if (word(ram, work + 0x838u) == 0u)
            askHere(ram, ctx, runtime, work);
        g_before = 0u;
    }
    g_guest[Timeline](ram, ctx, runtime);
}
void askHere(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime, U work)
{
    const U object = work + 0x82Cu;
    if (g_asked.object == object)
    {
        const bool yes = word(ram, object + 0x1Cu) == 1u;
        run(ram, ctx, runtime, 0x3A3060u, word(ram, object + 8u));
        put(ram, object + 8u, g_asked.window);
        for (U i = 0u; i < 4u; ++i)
            put(ram, object + 0x10u + 4u * i, g_asked.saved[i]);
        g_asked = {};
        setEnabled(yes);
        return;
    }
    if (word(ram, work) != work || word(ram, work + 0x968u) != 401u)
        return;
    const U minor = word(ram, work + 0x96Cu), place = word(ram, object + 0x18u);
    if (!(minor == 1u && place >= 1u && place <= 3u && word(ram, object + 0x1Cu) == 0u) && !(minor == 3u && word(ram, object + 0x10u) == 0u))
        return;
    const U text = question(ram, runtime);
    if (text == 0u)
    {
        std::fprintf(stderr, "[p3fes-party] no memory for the question\n");
        return;
    }
    g_asked.object = object;
    g_asked.window = word(ram, object + 8u);
    for (U i = 0u; i < 4u; ++i)
        g_asked.saved[i] = word(ram, object + 0x10u + 4u * i);
    const U window = run(ram, ctx, runtime, 0x3A2D80u, text);
    run(ram, ctx, runtime, 0x3A4990u, window, 4u);
    put(ram, object + 8u, window);
    run(ram, ctx, runtime, 0x39F210u, object, 0u, 1u, ~0u);
    std::fprintf(stderr, "[p3fes-party] the question is asked (window %u, state %u)\n", window, word(ram, object + 0xCu));
}

#ifdef PLATFORM_VITA
constexpr const char *kFile = "ux0:data/p3fes/party-control.txt";
#else
constexpr const char *kFile = "party-control.txt";
#endif
}

bool enabled() { return g_on; }
void setEnabled(bool on)
{
    g_on = on;
    if (std::FILE *file = std::fopen(kFile, "w"))
    {
        std::fprintf(file, "%d\n", on ? 1 : 0);
        std::fclose(file);
    }
    std::fprintf(stderr, "[p3fes-party] direct commands %s\n", on ? "on" : "off");
}

bool install(PS2Runtime &runtime)
{
    if (const char *option = std::getenv("P3FES_PARTY_CONTROL"))
        g_on = *option == '1';
    else if (std::FILE *file = std::fopen(kFile, "r"))
    {
        int on = 0;
        g_on = std::fscanf(file, "%d", &on) == 1 && on == 1;
        std::fclose(file);
    }
    constexpr Fn hooks[HookCount]{&setStateHook, &commandHook, &commandTaskHook, &unitHook, &personaHook, &fusionHook, &listHook, &helpHook, &scriptHook, &createHook, &titleHook, &questionHook, &timelineHook, &commandStepHook};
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
    std::fprintf(stderr, "[p3fes-party] direct commands %s%s\n", g_on ? "on" : "off", all ? "" : ", NOT all hooks are in place");
    return all;
}

void logCounters()
{
    if (g_turns != 0u)
        std::fprintf(stderr, "[p3fes-party] turns commanded=%llu lists=%llu\n", g_turns, g_lists);
}
}
