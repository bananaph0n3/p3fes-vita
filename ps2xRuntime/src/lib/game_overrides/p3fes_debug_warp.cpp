#include "p3fes_debug_warp.h"
#include "p3fes_party_control.h"
#include "p3fes_debug_skills.h"
#include "p3fes_native_frame_cuts.h"
#include "p3fes_native_model_matrices.h"
#include "p3fes_native_movie.h"
#include "p3fes_native_frames.h"
#include "p3fes_native_packets.h"
#include "p3fes_native_present.h"
#include "p3fes_native_user_data.h"
#include "p3fes_native_visibility.h"
#include "p3fes_hd_textures.h"
#include "p3fes_native_fnprof.h"
#include "p3fes_native_draw_lists.h"
#include "p3fes_native_haze.h"
#include "p3fes_native_characters.h"
#include "p3fes_native_shadows.h"
#include "p3fes_native_rooms.h"
#include "p3fes_native_haze_life.h"
#include "p3fes_native_panels.h"
#include "p3fes_self_compare.h"
#include "p3fes_story_bot.h"
#include "p3fes_answer_metrics.h"
#include "p3fes_call_trace.h"
#include "p3fes_test_menu.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_memory.h"

#if defined(__vita__)
#include "ps2_game_rounding.h"
#include <psp2/appmgr.h>
#include <psp2/display.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// Every address below was read from the recompiled functions in ps2xRuntime/src/runner (the comments there name
// the MIPS instructions); see the notes at the end of this file for the scene-system facts they rest on.
extern std::atomic<bool> g_ps2Measuring; // ps2_runtime.cpp
void ps2SetMeasuring(bool on);
std::atomic<bool> g_ps2SwizzleTextures{true};
std::atomic<int> g_ps2MeshGlCache{-1};
std::atomic<bool> g_ps2GpuMeshes{true}; // light, bones and reflections by the GPU (native_renderer/renderer_vitagl.cpp, drawOnGpu)
std::atomic<bool> g_ps2CompactTextures{true}; // pictures with palettes stay as they are (p3fes_renderware.cpp, compactTexture)
std::atomic<bool> g_ps2MeshPhases{false}; // times of the parts of a mesh draw ([native-mesh-phase])
std::atomic<bool> g_ps2SolidParts{true}; // solid things are drawn as solid (native_renderer/renderer_vitagl.cpp, solidPart)
bool ps2PadPress(const char *name, int milliseconds); // ps2_pad.cpp
void ps2PadAutoCross(int seconds);
void ps2PadBot(uint32_t buttons);
extern std::atomic<unsigned> g_ps2CardWrites; // sio2.cpp
void ps2FlushMemoryCards();                   // sio2.cpp
void ps2SetTurbo(int times); // EeScheduler.cpp
#if defined(PLATFORM_VITA)
extern "C" void ps2x_vita_pace_ab(int on); // raylib_vita.cpp
void ps2xVitaBotLog(int day);              // ps2_vita_runtime.cpp
std::string ps2xVitaAnswerLog(bool rotate);
void ps2xVitaPruneBotFiles(const std::string &folder, const char *suffix, size_t keep);
#endif

namespace p3fes_renderware_live
{
    void setSkinPaths(bool on); // p3fes_renderware.cpp
    void setStaticRules(bool on);
    void setQuickPalettes(bool on);
    void setStageTimes(bool on);
}

void ps2xReportGuestHeap(const uint8_t *ram, bool list); // ps2_runtime.cpp

namespace p3fes_debug_warp
{
    namespace
    {
        using GuestFunction = PS2Runtime::RecompiledFunction;

        constexpr uint32_t kKwlnUpdate = 0x001983A0u;      // per-frame function (called once per game frame)
        constexpr uint32_t kKwlnUpdateEnd = 0x001984C0u;
        constexpr uint32_t kAdminiChangeSeq = 0x0027C080u; // (seq id, params*, size, push flag)
        constexpr uint32_t kScrGetIntPara = 0x0035ED20u;   // script argument getter (a0 = index)
        constexpr uint32_t kCallBattleCmd = 0x0027D5E0u;   // btlScrCmd_CALL_BATTLE
        constexpr uint32_t kFieldCreate = 0x001BA5F0u;     // k_field_001ba5f0: creates the field task
        constexpr uint32_t kFieldGlobal = 0x00869F60u;     // K_Field_Get(): word 0 = field task pointer (0 = none)
        constexpr uint32_t kDatSetFlag = 0x0016F1F0u;      // datSetFlag(flag, value)
        constexpr uint32_t kSaveStartCmd = 0x001885A0u;    // script command: starts the save UI task (y_misc_00420340(0,1))
        constexpr uint32_t kSaveWaitCmd = 0x001885F0u;     // script command: 1 once that task has ended (state 3)
        constexpr uint32_t kDatDay = 0x0083679Cu;          // days since April 5, s16 (datGetDaysSinceApr5)
        constexpr uint32_t kDatTime = 0x0083679Eu;         // time of day, u8 (datGetTime / datSetTime)
        constexpr uint32_t kFlagNoCamp = 0x171u;           // set by the game's opening; blocks TRIANGLE (command menu) at 0x1C8AE4
        constexpr uint32_t kDatGetUnit = 0x0016CD60u;      // datGetUnit(pc id): protagonist (id 1) = 0x836224, others 0x834014 + (id-2)*0x364
        constexpr uint32_t kDatGetLevel = 0x0016C470u;     // datGetLevel(pc id)
        constexpr uint32_t kDatCalcSetHp = 0x002FFD90u;    // datCalcSetHp(unit, hp): stores the u16 at unit+8 (clamps to 999)
        constexpr uint32_t kDatCalcGetMaxHp = 0x002FFDF0u; // datCalcGetMaxHp(unit)
        constexpr uint32_t kDatCalcSetSp = 0x002FFDC0u;    // datCalcSetSp(unit, sp): stores the u16 at unit+0xA (clamps to 999)
        constexpr uint32_t kActionReady = 0x0028DBF0u;     // btlActionUpdateStateReady(action)
        constexpr uint32_t kSkillCandidates = 0x002BFF60u; // (action, list, skill id, 0): who the skill can be aimed at
        constexpr uint32_t kDatCalcAddHp = 0x00300410u;    // (unit, signed change): battle damage and healing, sets the u16 at unit+8
        constexpr uint32_t kDatPersonaAdd = 0x00174E70u;   // (persona id 1..255): fills a free slot of the stock, returns it or 0
        constexpr uint32_t kDatPersonaEquip = 0x00175200u; // (slot): equips an occupied slot, returns 1
        constexpr uint32_t kPersonaStock = 0x00836BACu;    // 12 slots of 0x34 bytes: +0 flags (1 = in use), +2 id, +4 level, +0xC eight skills
        constexpr uint32_t kProtagonistUnit = 0x00836224u; // datGetUnit(1); current HP = u16 at +8
        constexpr uint32_t kDatSetPartyId = 0x0016E990u;   // (slot, pc id): the active party, u16 each at kPartyIds
        constexpr uint32_t kPartyIds = 0x0083A6E0u;        // btlScrCmd_CALL_BATTLE takes slots 0 to 2, 0 = nobody
        constexpr uint32_t kFlagBits = 0x0083A21Cu;        // datGetFlag 0x16F190: bit n of a u32 array here
        constexpr uint32_t kAnswerStage = 0x0083A6F8u;     // datCalendar's AEGIS_SEQ index (0x17D810 / 0x17D820)

        constexpr uint32_t kSeqField = 2u;    // K_Seq 0x1B77B0 / 0x1B7850 / 0x1B78A0
        constexpr uint32_t kSeqDungeon = 5u;  // K_Seq_CallDungeon / ExitDungeon / CheckDungeon
        constexpr uint32_t kSeqBattle = 6u;   // adminiSeqCallBtl

        GuestFunction g_changeOriginal = nullptr;
        GuestFunction g_paraOriginal = nullptr;
        GuestFunction g_updateOriginal = nullptr;
        GuestFunction g_fieldCreateOriginal = nullptr;
        GuestFunction g_addHpOriginal = nullptr;
        GuestFunction g_readyOriginal = nullptr;
        GuestFunction g_encounterOriginal = nullptr;
        p3fes_debug_skills::State g_skills;

        struct Config
        {
            bool log = false;
            bool live = false;  // the test menu can be used, see p3fes_test_menu::allowed
            bool files = false; // P3FES_WARP_LIVE: requests from warp.req too
            bool field = false;
            uint32_t fieldWords[5] = {0u, 0u, 0u, 0u, 0u};
            bool tartarus = false;
            uint32_t tartarusWords[2] = {0u, 0u};
            bool battle = false;
            uint32_t encounter = 0u;
            bool raw = false;
            uint32_t rawSeq = 0u;
            std::vector<uint32_t> rawWords;
            double at = 5.0;
            double battleAt = -1.0;
            uint32_t dumpEncounters = 0u;
            std::vector<std::pair<uint32_t, uint32_t>> setFlags; // P3FES_WARP_FLAGS
            std::vector<uint32_t> logFlags;                      // P3FES_WARP_FLAGLOG
            bool logTasks = false;                               // P3FES_WARP_TASKS
            bool menu = false;                                   // P3FES_WARP_MENU
            uint32_t save = 0u;                                  // P3FES_WARP_SAVE (number of save UIs to open)
            bool hpSet = false;                                  // P3FES_WARP_HP
            uint32_t hp = 0u;
            bool spSet = false;                                  // live request `sp`
            bool party = false;                                  // live request `party`: hp and sp hold for its members too
            uint32_t sp = 0u;
            bool foeHp = false;                                  // live request `foehp`: enemies lose no HP
        } g_cfg;

        bool g_fieldSeen = false;
        std::chrono::steady_clock::time_point g_fieldSeenAt;
        bool g_fieldDone = false;
        bool g_tartarusDone = false;
        bool g_rawDone = false;
        bool g_battleDone = false;
        bool g_flagsDone = false;
        bool g_hpLogged = false;
        uint32_t g_saveRuns = 0u;
        double g_saveNextAt = 0.0;
        bool g_saveStarted = false;
        bool g_saveDone = false;
        double g_saveStartedAt = 0.0;
        uint32_t g_saveWaitFrames = 0u;
        double g_flagLogNext = 0.0;
        bool g_paraArmed = false;
        uint32_t g_paraValue = 0u;

        inline uint32_t r32(const uint8_t *rdram, uint32_t address)
        {
            uint32_t value;
            std::memcpy(&value, rdram + (address & PS2_RAM_MASK), sizeof(value));
            return value;
        }

        inline void w32(uint8_t *rdram, uint32_t address, uint32_t value)
        {
            std::memcpy(rdram + (address & PS2_RAM_MASK), &value, sizeof(value));
        }

        inline void w16(uint8_t *rdram, uint32_t address, uint16_t value)
        {
            std::memcpy(rdram + (address & PS2_RAM_MASK), &value, sizeof(value));
        }

        bool parseList(const char *text, std::vector<uint32_t> &out)
        {
            out.clear();
            if (!text)
                return false;
            const char *p = text;
            while (*p)
            {
                char *end = nullptr;
                const unsigned long v = std::strtoul(p, &end, 0);
                if (end == p)
                    return false;
                out.push_back(static_cast<uint32_t>(v));
                p = end;
                if (*p == ',' || *p == ':' || *p == ' ')
                    ++p;
                else if (*p)
                    return false;
            }
            return !out.empty();
        }

        // "n[=v],n[=v],..." (decimal or 0x hex; v defaults to 1)
        bool parseFlagList(const char *text, std::vector<std::pair<uint32_t, uint32_t>> &out)
        {
            out.clear();
            if (!text)
                return false;
            const char *p = text;
            while (*p)
            {
                char *end = nullptr;
                const uint32_t flag = static_cast<uint32_t>(std::strtoul(p, &end, 0));
                if (end == p)
                    return false;
                uint32_t value = 1u;
                p = end;
                if (*p == '=' || *p == ':')
                {
                    ++p;
                    value = static_cast<uint32_t>(std::strtoul(p, &end, 0));
                    if (end == p)
                        return false;
                    p = end;
                }
                out.emplace_back(flag, value);
                if (*p == ',' || *p == ' ')
                    ++p;
                else if (*p)
                    return false;
            }
            return !out.empty();
        }

        inline bool getFlag(const uint8_t *rdram, uint32_t flag)
        {
            return ((r32(rdram, kFlagBits + (flag >> 5) * 4u) >> (flag & 31u)) & 1u) != 0u;
        }

        // kwln task lists (heads at gp-0x4C8C / -0x4C80 / -0x4C74, next at +0x40): name, state nibble (+0x1C), timer,
        // update function and work pointer with its first word (the field-event task keeps its state machine there).
        void logTasks(const uint8_t *rdram, uint32_t gp, double t)
        {
            std::fprintf(stderr, "[p3fes-warp] t=%.1f event-candidate=%d (gp-0x45FC) tasks:", t,
                         static_cast<int16_t>(r32(rdram, gp - 0x45FCu) & 0xFFFFu));
            for (uint32_t head : {gp - 0x4C8Cu, gp - 0x4C80u, gp - 0x4C74u})
            {
                uint32_t task = r32(rdram, head);
                std::fprintf(stderr, " |");
                for (int n = 0; task != 0u && n < 96; ++n)
                {
                    char name[25] = {};
                    std::memcpy(name, rdram + (task & PS2_RAM_MASK), 24);
                    const uint32_t work = r32(rdram, task + 0x3Cu);
                    std::fprintf(stderr, " %s(%u", name, r32(rdram, task + 0x1Cu) & 0xFu);
                    if (work >= 0x100000u && work < 0x2000000u)
                        std::fprintf(stderr, ",w0=%u", r32(rdram, work));
                    std::fprintf(stderr, ")");
                    task = r32(rdram, task + 0x40u);
                }
            }
            std::fprintf(stderr, "\n");
        }

        // Runs `function` (a guest function, at `entry`) on a copy of the caller's context, on a scratch stack
        // frame below the caller's stack pointer. Returns false when the function did not return normally.
        bool callGuest(GuestFunction function, uint8_t *rdram, R5900Context *source, PS2Runtime *runtime, uint32_t a0,
                       uint32_t a1, uint32_t a2, uint32_t a3, uint32_t &v0)
        {
            R5900Context copy = *source;
            const uint32_t returnPc = getRegU32(source, 31);
            const uint32_t sp = getRegU32(source, 29);
            SET_GPR_U32(&copy, 29, sp - 0x400u);
            SET_GPR_U32(&copy, 4, a0);
            SET_GPR_U32(&copy, 5, a1);
            SET_GPR_U32(&copy, 6, a2);
            SET_GPR_U32(&copy, 7, a3);
            SET_GPR_U32(&copy, 31, returnPc);
            function(rdram, &copy, runtime);
            for (uint32_t steps = 0u; copy.pc != returnPc; ++steps)
            {
                // the callee yielded / unwound to the dispatcher: keep dispatching its continuation
                if (steps >= 20000u || !runtime->hasFunction(copy.pc))
                    return false;
                runtime->lookupFunction(copy.pc)(rdram, &copy, runtime);
            }
            v0 = getRegU32(&copy, 2);
            return true;
        }

        // Ends every task of this name with the game's own function.
        void removeTasks(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, const char *name)
        {
            constexpr uint32_t kTaskEnd = 0x00195020u; // kwln: (task), the exit of a fight (0x27CAA0) ends the fight's task with it
            const uint32_t gp = getRegU32(ctx, 28);
            for (uint32_t head : {gp - 0x4C8Cu, gp - 0x4C80u, gp - 0x4C74u})
            {
                uint32_t task = r32(rdram, head);
                for (int n = 0; task != 0u && n < 96; ++n)
                {
                    const uint32_t following = r32(rdram, task + 0x40u);
                    const uint32_t state = r32(rdram, task + 0x1Cu) & 0xFu;
                    if ((state == 1u || state == 2u) && std::strncmp(reinterpret_cast<const char *>(rdram + (task & PS2_RAM_MASK)), name, 24u) == 0)
                    {
                        uint32_t v0 = 0u;
                        const bool ok = callGuest(runtime->lookupFunction(kTaskEnd), rdram, ctx, runtime, task, 0u, 0u, 0u, v0);
                        std::fprintf(stderr, "[p3fes-warp] task %s at %08X ended%s\n", name, task, ok ? "" : " (DID NOT RETURN)");
                    }
                    task = following;
                }
            }
        }

        // Scratch parameter block lives just under the caller's stack, above the callee frames callGuest creates.
        uint32_t scratchParams(R5900Context *ctx)
        {
            return getRegU32(ctx, 29) - 0x100u;
        }

        void changeSeq(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t seq, const uint32_t *words,
                       uint32_t sizeBytes, const char *what)
        {
            const uint32_t base = scratchParams(ctx);
            for (uint32_t i = 0u; i < 0x40u; i += 4u)
                w32(rdram, base + i, 0u);
            for (uint32_t i = 0u; i < sizeBytes / 4u; ++i)
                w32(rdram, base + i * 4u, words[i]);
            uint32_t v0 = 0u;
            const bool ok = callGuest(g_changeOriginal, rdram, ctx, runtime, seq, base, sizeBytes, 0u, v0);
            std::fprintf(stderr, "[p3fes-warp] %s: adminiChangeSeq(seq=%u size=0x%X) %s\n", what, seq, sizeBytes,
                         ok ? "issued" : "DID NOT RETURN (unwound)");
        }

        void warpField(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            // 0x1C-byte parameter block: u16 major, u16 minor, u16 entry, s16 +6, s16 +8 (K_Seq 0x1B77B0 reads them)
            const uint32_t base = scratchParams(ctx);
            for (uint32_t i = 0u; i < 0x40u; i += 4u)
                w32(rdram, base + i, 0u);
            w16(rdram, base + 0u, static_cast<uint16_t>(g_cfg.fieldWords[0]));
            w16(rdram, base + 2u, static_cast<uint16_t>(g_cfg.fieldWords[1]));
            w16(rdram, base + 4u, static_cast<uint16_t>(g_cfg.fieldWords[2]));
            w16(rdram, base + 6u, static_cast<uint16_t>(g_cfg.fieldWords[3]));
            w16(rdram, base + 8u, static_cast<uint16_t>(g_cfg.fieldWords[4]));
            uint32_t v0 = 0u;
            const bool ok = callGuest(g_changeOriginal, rdram, ctx, runtime, kSeqField, base, 0x1Cu, 0u, v0);
            std::fprintf(stderr, "[p3fes-warp] field F%03u_%03u entry=%u: adminiChangeSeq(2) %s\n", g_cfg.fieldWords[0],
                         g_cfg.fieldWords[1], g_cfg.fieldWords[2], ok ? "issued" : "DID NOT RETURN (unwound)");
        }

        uint32_t r16(const uint8_t *rdram, uint32_t address)
        {
            uint16_t value;
            std::memcpy(&value, rdram + address, sizeof(value));
            return value;
        }

        uint32_t partyUnit(uint32_t id) // datGetUnit for the characters 2 to 10
        {
            return 0x00834014u + (id - 2u) * 0x364u;
        }

        // Outside a field (in a battle) only requests that change no scene, party or stock are taken, unless a line says `now`.
        bool needsNoField(const char *text)
        {
            const std::string lines = "\n" + std::string(text);
            if (lines.find("\nnow") != std::string::npos)
                return true;
            for (const char *kind : {"\nfield", "\nscene", "\ntartarus", "\nbattle", "\ntime", "\npersona", "\nparty", "\nequip", "\nwear"})
                if (lines.find(kind) != std::string::npos)
                    return false;
            return true;
        }

        uint32_t stockSlot(const uint8_t *rdram, uint32_t personaId) // 12: not in the stock
        {
            uint32_t slot = 0u;
            while (slot < 12u && ((r32(rdram, kPersonaStock + slot * 0x34u) & 1u) == 0u || r32(rdram, kPersonaStock + slot * 0x34u) >> 16u != personaId))
                ++slot;
            return slot;
        }

        p3fes_story_bot::Bot g_bot; // live request `bot`

        // The story bot on the console (test menu; P3FES_BOT_SESSION is set by ps2xVitaConfigure for one start): loads the save
        // on its own memory card, plays on, and starts the game again from the last save when nothing goes on for minutes.
        const char *const kBotFolder =
#if defined(PLATFORM_VITA)
            "ux0:data/p3fes/bot/";
#else
            "bot/";
#endif
        bool botSession() // not a global: those are made before ps2xVitaConfigure runs
        {
            static const bool on = [] { const char *v = std::getenv("P3FES_BOT_SESSION"); return v && *v == '1'; }();
            return on;
        }
        bool answerSession()
        {
            static const bool on = botSession() && [] {
                const char *v = std::getenv("P3FES_ANSWER_BOT");
                return v && *v == '1';
            }();
            return on;
        }
        bool answerScenario(const uint8_t *rdram, uint32_t gp)
        {
            return r32(rdram, gp - 0x4D4Cu) == 1u; // datGetScenarioMode
        }
        bool answerCheckpointOnCard()
        {
            // PS2 MC directory entries occupy one 512-byte page plus 16 ECC bytes.
            // The dedicated card always uses slot 1. Check the save file, not just the format or directory writes.
            FILE *card = std::fopen((std::string(kBotFolder) + "Answer.ps2").c_str(), "rb");
            if (!card)
                return false;
            bool found = false;
            uint8_t pages[528u * 32u];
            for (size_t count; !found && (count = std::fread(pages, 528u, 32u, card)) != 0u;)
                for (size_t i = 0u; i < count; ++i)
                    if (p3fes_story_bot::answerSaveEntry(pages + i * 528u))
                    {
                        found = true;
                        break;
                    }
            std::fclose(card);
            return found;
        }
        std::atomic<uint32_t> g_menuFrames{0u};
        std::atomic<int> g_botDay{-1}, g_botTime{-1};
        std::atomic<bool> g_botStuck{false};
        std::atomic<bool> g_answerStopped{false}, g_answerRestarting{false};
        using p3fes_story_bot::AnswerHelp;
        std::atomic<AnswerHelp> g_answerHelp{AnswerHelp::None};
        std::atomic<bool> g_answerPaused{false};
        std::atomic<int> g_answerRetryKey{-1};
        bool g_answerResume = false, g_answerDirectSave = false;
        int g_answerEncounter = -1, g_answerSceneMajor = -1, g_answerSceneMinor = -1;
#if defined(PLATFORM_VITA)
        std::atomic<uint32_t> g_answerPictures{0u};
#endif
        bool copyFile(const std::string &from, const std::string &to)
        {
            FILE *in = std::fopen(from.c_str(), "rb");
            FILE *out = in ? std::fopen(to.c_str(), "wb") : nullptr;
            bool ok = out != nullptr;
            std::vector<char> part(ok ? 256u * 1024u : 0u);
            for (size_t size; ok && (size = std::fread(part.data(), 1u, part.size(), in)) != 0u;)
                ok = std::fwrite(part.data(), 1u, size, out) == size;
            if (in)
                std::fclose(in);
            if (out)
                ok = std::fclose(out) == 0 && ok;
            return ok;
        }
        // Special places (`session 2`): the bot plays a list of saves, each from just before a night or trip that has places of
        // its own, until the day after it. stops/list.txt has a line for each: file name, that day, 1 to try everything there,
        // and what it is. stop.txt has the number of the one it is at (0 the first), Stop.ps2 is the memory card.
        struct Stop
        {
            std::string card, name;
            int until = 0;
            bool explore = false;
        };
        std::vector<Stop> botStops()
        {
            std::vector<Stop> stops;
            if (FILE *file = std::fopen((std::string(kBotFolder) + "stops/list.txt").c_str(), "r"))
            {
                char line[200], card[64], name[96];
                for (int until, explore; std::fgets(line, sizeof(line), file);)
                    if (name[0] = '\0'; std::sscanf(line, "%63s %d %d %95[^\r\n]", card, &until, &explore, name) >= 3)
                        stops.push_back({card, name, until, explore != 0});
                std::fclose(file);
            }
            return stops;
        }
        int botStop() // -1: none
        {
            int at = -1;
            if (FILE *file = std::fopen((std::string(kBotFolder) + "stop.txt").c_str(), "r"))
            {
                if (std::fscanf(file, "%d", &at) != 1)
                    at = -1;
                std::fclose(file);
            }
            return at;
        }
        bool botAtStops() // this start is for the list
        {
            static const bool on = [] { const char *v = std::getenv("P3FES_BOT_STOPS"); return v && *v == '1'; }();
            return on;
        }
        bool startAgain(int bot) // 0: no bot, 1: Journey, 2: stops, 3: Answer
        {
            const bool withBot = bot != 0;
            const std::string folder = kBotFolder, card = folder + (bot == 2 ? "Stop.ps2" : "Mcd001.ps2");
            if (withBot)
            {
#if defined(PLATFORM_VITA)
                sceIoMkdir(folder.substr(0u, folder.size() - 1u).c_str(), 0777);
#endif
                if (bot != 3)
                {
                    if (FILE *file = std::fopen(card.c_str(), "rb"))
                        std::fclose(file);
                    else if (!copyFile(folder + "first.ps2", card))
                        return false;
                }
                FILE *file = std::fopen((folder + "start.txt").c_str(), "w");
                if (!file)
                    return false;
                std::fprintf(file, "%d\n", bot);
                std::fclose(file);
            }
            std::fprintf(stderr, "[p3fes-warp] starts the game again%s\n", withBot ? " with the story bot" : "");
            ps2FlushMemoryCards();
            std::fflush(stdout);
            std::fflush(stderr);
#if defined(PLATFORM_VITA)
            if (sceAppMgrLoadExec("app0:eboot.bin", nullptr, nullptr) >= 0)
                return true;
            if (withBot)
                std::remove((folder + "start.txt").c_str());
            return false;
#else
            return false;
#endif
        }
        bool beginStop(int at)
        {
            const std::vector<Stop> stops = botStops();
            const std::string folder = kBotFolder;
            ps2FlushMemoryCards(); // nothing of the old card may come after the copy
            std::remove((folder + "tries.txt").c_str());
            if (at < 0 || at >= static_cast<int>(stops.size()))
            {
                std::fprintf(stderr, "[bot] the list is done\n");
                std::remove((folder + "stop.txt").c_str());
                return !stops.empty() && botAtStops() && startAgain(0);
            }
            if (!copyFile(folder + "stops/" + stops[at].card, folder + "Stop.ps2"))
                return false;
            if (FILE *file = std::fopen((folder + "stop.txt").c_str(), "w"))
            {
                std::fprintf(file, "%d\n", at);
                std::fclose(file);
            }
            std::fprintf(stderr, "[bot] next place %d of %u: %s\n", at + 1, static_cast<unsigned>(stops.size()), stops[at].name.c_str());
            return startAgain(2);
        }
        // At most three times from the same day: after that it waits for somebody, or goes on to the next save of the list.
        bool botStartAgain(int day, const char *why)
        {
            const bool answer = answerSession();
            if (answer && g_answerRestarting.exchange(true))
                return false;
            if (answer)
                day = g_answerRetryKey.load(std::memory_order_relaxed);
            const std::string path = std::string(kBotFolder) + (answer ? "answer-tries.txt" : "tries.txt");
            int before = -1, tries = 0;
            if (FILE *file = std::fopen(path.c_str(), "r"))
            {
                if (std::fscanf(file, "%d %d", &before, &tries) != 2)
                    before = -1;
                std::fclose(file);
            }
            tries = before == day ? tries + 1 : 1;
            std::fprintf(stderr, "[bot] %s at %s %d, try %d\n", why, answer ? "checkpoint" : "day", day, tries);
            if (tries > 3)
            {
                if (answer)
                    std::fprintf(stderr, "[bot] HELP The Answer restart limit reached\n");
                return botAtStops() && beginStop(botStop() + 1);
            }
            if (FILE *file = std::fopen(path.c_str(), "w"))
            {
                std::fprintf(file, "%d %d\n", day, tries);
                std::fclose(file);
            }
            const bool started = startAgain(answer ? 3 : botAtStops() ? 2 : 1);
            if (answer && !started)
                std::fprintf(stderr, "[bot] HELP The Answer restart failed\n");
            return started;
        }
        int g_stopUntil = 0;                      // the save of the list is done on this day
        int g_placeMajor = -1, g_placeMinor = -1; // the last field, or the last story scene
        int g_timeBefore = -1;    // the time of day to go back to after a story scene
        bool g_sceneRuns = false; // a story scene the user chose: the game has no place to go to after it
        bool g_skin = true; // live request `skin`
        bool g_new = true;   // live request `new`
        bool g_testFilm = false; // live request `film` is playing one
        p3fes_self_compare::Compare g_compare; // live request `compare`
        int g_profileFrames = 0;               // after it: every function on its own, for this many frames

        bool g_pace = [] { const char *v = std::getenv("SOTC_PACE110"); return !(v && *v == '0'); }(); // live request `pace`
        void setPace(bool on)
        {
            g_pace = on;
#if defined(PLATFORM_VITA)
            ps2x_vita_pace_ab(on ? 1 : 0);
#endif
            std::fprintf(stderr, "[p3fes-warp] pictures shown %s\n", on ? "as far apart as their game frames began" : "as soon as they are ready");
        }
        void setNew(bool on)
        {
            g_new = on;
            p3fes_native_packets::setEnabled(on);
            p3fes_native_visibility::setEnabled(on);
            p3fes_native_draw_lists::setEnabled(on);
            p3fes_native_haze::setEnabled(on);
            p3fes_native_characters::setEnabled(on);
            p3fes_native_shadows::setEnabled(on);
            p3fes_native_rooms::setEnabled(on);
            p3fes_native_haze_life::setEnabled(on);
            p3fes_native_panels::setEnabled(on);
            p3fes_renderware_live::setStaticRules(on);
            p3fes_renderware_live::setQuickPalettes(on);
            p3fes_native_frames::setQuickTrees(on);
            p3fes_native_frames::setQuickDirty(on);
            p3fes_native_model_matrices::setQuick(on);
            p3fes_native_frames::setEnabled(on);
        }

        void setSkin(bool on)
        {
            g_skin = on;
            p3fes_renderware_live::setSkinPaths(on);
        }

        void startProfile(PS2Runtime *runtime)
        {
            g_profileFrames = 1000;
            p3fes_native_fnprof::start(*runtime);
            p3fes_renderware_live::setStageTimes(true);
            p3fes_test_menu::setNotice("measuring every function");
        }

        uint64_t gameThreadRan() // microseconds
        {
#if defined(__vita__)
            SceKernelThreadInfo info{};
            info.size = sizeof(info);
            if (sceKernelGetThreadInfo(sceKernelGetThreadId(), &info) >= 0)
                return info.runClocks;
#endif
            return 0u;
        }

        // The spots of the loaded place where the player can do something: first the areas on the floor (doors, counters,
        // things to look at; units of kind 13 with the corners of the area at +0x11C, 12 bytes each), then the people
        // (kind 3, model at +0x128). The game itself decides what a spot does and when it is there.
        struct Spot
        {
            bool person = false, shadow = false;
            uint32_t id = 0u;
            float x = 0.0f, y = 0.0f, z = 0.0f; // where the player stands
            float dx = 0.0f, dz = 1.0f;         // and looks
        };
        constexpr uint32_t kHeroModel = 0x008717F0u; // matrix at its start: right, up, front, position (16 bytes each)
        int g_useSpot = -1, g_useFrames = 0;
        bool g_useLeave = false; // out of an area that starts again and again: stands there for some frames whatever starts
        float rf32(const uint8_t *rdram, uint32_t address)
        {
            const uint32_t bits = r32(rdram, address);
            float f;
            std::memcpy(&f, &bits, 4u);
            return f;
        }
        void wf32(uint8_t *rdram, uint32_t address, float f)
        {
            uint32_t bits;
            std::memcpy(&bits, &f, 4u);
            w32(rdram, address, bits);
        }
        std::vector<Spot> spotsOf(const uint8_t *rdram, uint32_t gp)
        {
            std::vector<Spot> spots;
            const uint32_t field = r32(rdram, gp - 0x57B0u);
            const uint32_t heads = field != 0u ? r32(rdram, field + 8u) : 0u;
            if (heads == 0u)
                return spots;
            for (uint32_t unit = r32(rdram, heads + 13u * 4u); unit != 0u && spots.size() < 200u; unit = r32(rdram, unit + 0xF8u))
            {
                Spot s;
                s.id = r32(rdram, unit) & 0xFFFFu;
                // A leftover of the developers in the hall of Tartarus asks in Japanese whether to set the flags of the game.
                if (g_placeMajor == 32 && g_placeMinor == 2 && (s.id & 0x3FFu) == 7u)
                    continue;
                for (uint32_t c = 0u; c < 4u; ++c)
                {
                    s.x += 0.25f * rf32(rdram, unit + 0x11Cu + c * 12u);
                    s.z += 0.25f * rf32(rdram, unit + 0x124u + c * 12u);
                }
                s.y = rf32(rdram, unit + 0x120u);
                // Word 8 of the area's row: what the player has to look at (within 60 degrees) before cross counts. 0: the
                // middle at +0x104, 1 to 4: the middle of the edge between two of the corners (0x1C9E74).
                if (const uint32_t row = s.id & 0x3FFu; row < r32(rdram, 0x00869F60u + 0x1144u))
                {
                    // An area without a script or a goal, that starts by itself: used, it leads to the place 0,0 (a dark screen for
                    // ever at 35,1). They lie where nobody can walk.
                    const uint32_t at = r32(rdram, 0x00869F60u + 0x1148u) + row * 44u;
                    if (r32(rdram, at + 12u) == 0u && r32(rdram, at + 16u) == 0xFFFFu && r32(rdram, at + 20u) == 0u)
                        continue;
                    static constexpr uint32_t kEdges[5][2] = {{0x104u, 0x104u}, {0x11Cu, 0x128u}, {0x11Cu, 0x134u}, {0x134u, 0x140u}, {0x128u, 0x140u}};
                    const uint32_t edge = r32(rdram, r32(rdram, 0x00869F60u + 0x1148u) + row * 44u + 32u);
                    const uint32_t *corners = kEdges[edge < 5u ? edge : 0u];
                    const float fx = 0.5f * (rf32(rdram, unit + corners[0]) + rf32(rdram, unit + corners[1])) - s.x;
                    const float fz = 0.5f * (rf32(rdram, unit + corners[0] + 8u) + rf32(rdram, unit + corners[1] + 8u)) - s.z;
                    if (const float length = std::sqrt(fx * fx + fz * fz); length > 1.0f && length < 5000.0f)
                    {
                        s.dx = fx / length;
                        s.dz = fz / length;
                    }
                }
                spots.push_back(s);
            }
            uint32_t people = 0u;
            for (uint32_t unit = r32(rdram, heads + 3u * 4u); unit != 0u && ++people < 100u; unit = r32(rdram, unit + 0xF8u))
            {
                const uint32_t model = r32(rdram, unit + 0x128u);
                if (model == 0u)
                    continue;
                Spot s;
                s.person = true;
                s.id = r32(rdram, unit) & 0xFFFFu;
                const float fx = rf32(rdram, model + 0x20u), fz = rf32(rdram, model + 0x28u); // in front of the person, face to face
                const float length = std::sqrt(fx * fx + fz * fz);
                const float nx = length > 0.01f ? fx / length : 0.0f, nz = length > 0.01f ? fz / length : 1.0f;
                s.x = rf32(rdram, model + 0x30u) + 90.0f * nx;
                s.y = rf32(rdram, model + 0x34u);
                s.z = rf32(rdram, model + 0x38u) + 90.0f * nz;
                s.dx = -nx;
                s.dz = -nz;
                spots.push_back(s);
            }
            if (r32(rdram, gp - 0x4A88u) != 0u && g_placeMajor != 32) // a floor of Tartarus (32 is the entrance hall)
            {
                // Shadows are units of kind 1 like the party, from number 100 on; chests and the like kind 10 with the numbers
                // counted down from 1023 (model +0x104). Shadows first, then those, the ways out last.
                std::vector<Spot> first;
                const auto beside = [&](uint32_t model, uint32_t id, bool shadow) {
                    Spot s;
                    s.person = true;
                    s.shadow = shadow;
                    s.id = id;
                    s.x = rf32(rdram, model + 0x30u);
                    s.y = rf32(rdram, model + 0x34u);
                    s.z = rf32(rdram, model + 0x38u) - 90.0f; // looks along +z
                    first.push_back(s);
                };
                uint32_t n = 0u;
                for (uint32_t unit = r32(rdram, heads + 1u * 4u); unit != 0u && ++n < 60u; unit = r32(rdram, unit + 0xF8u))
                    if (const uint32_t id = r32(rdram, unit) & 0xFFFFu, model = r32(rdram, unit + 0x128u); (id & 0x3FFu) >= 100u && model != 0u)
                        beside(model, id, true);
                n = 0u;
                for (uint32_t unit = r32(rdram, heads + 10u * 4u); unit != 0u && ++n < 60u; unit = r32(rdram, unit + 0xF8u))
                    if (const uint32_t id = r32(rdram, unit) & 0xFFFFu, model = r32(rdram, unit + 0x104u); (id & 0x3FFu) >= 1000u && model != 0u)
                        beside(model, id, false);
                std::stable_partition(spots.begin(), spots.end(), [](const Spot &s) { return s.person; });
                spots.insert(spots.begin(), first.begin(), first.end());
            }
            return spots;
        }
        // The player can walk: the event task of the loaded place (its name lies at 0x683760) is in state 1; 2: a script runs.
        uint32_t fieldEventState(const uint8_t *rdram, uint32_t gp)
        {
            const char *name = reinterpret_cast<const char *>(rdram + 0x00683760u);
            for (uint32_t head : {gp - 0x4C8Cu, gp - 0x4C80u, gp - 0x4C74u})
            {
                uint32_t task = r32(rdram, head);
                for (int n = 0; task != 0u && n < 128; ++n, task = r32(rdram, task + 0x40u))
                    if (std::strncmp(reinterpret_cast<const char *>(rdram + (task & PS2_RAM_MASK)), name, 24u) == 0)
                        return r32(rdram, r32(rdram, task + 0x3Cu));
            }
            return 0xFFu;
        }
        void standAt(uint8_t *rdram, const Spot &s)
        {
            const uint32_t model = r32(rdram, kHeroModel);
            if (model == 0u)
                return;
            const float front[3] = {s.dx, 0.0f, s.dz}, right[3] = {s.dz, 0.0f, -s.dx};
            for (uint32_t i = 0u; i < 3u; ++i)
            {
                wf32(rdram, model + i * 4u, right[i]);
                wf32(rdram, model + 0x10u + i * 4u, i == 1u ? 1.0f : 0.0f);
                wf32(rdram, model + 0x20u + i * 4u, front[i]);
            }
            wf32(rdram, model + 0x30u, s.x);
            wf32(rdram, model + 0x34u, s.y);
            wf32(rdram, model + 0x38u, s.z);
            // The others of the party walk at his heels, and cross talks to whoever is nearer than the door: they wait
            // some steps behind. The party lies at 0x8717A0, 448 bytes each: model +0x50, in use +0x48.
            for (uint32_t slot = 1u; slot < 4u && !s.shadow; ++slot)
            {
                const uint32_t unit = 0x008717A0u + slot * 448u, other = r32(rdram, unit + 0x50u);
                if (r32(rdram, unit + 0x48u) == 0u || other < 0x100000u || other >= 0x2000000u || other == model)
                    continue;
                wf32(rdram, other + 0x30u, s.x - s.dx * 350.0f + s.dz * 60.0f * (static_cast<float>(slot) - 2.0f));
                wf32(rdram, other + 0x34u, s.y);
                wf32(rdram, other + 0x38u, s.z - s.dz * 350.0f - s.dx * 60.0f * (static_cast<float>(slot) - 2.0f));
            }
        }
        // `use`: a quarter of a second to arrive (doors one walks into start by themselves), then cross. Counters and signs
        // want to be looked at: areas are tried in four directions until something starts.
        void useSpotFrame(uint8_t *rdram, uint32_t gp, bool field)
        {
            if (g_useSpot < 0)
                return;
            const auto message = p3fes_native_present::messageSeen();
            const std::vector<Spot> spots = field && (message.date || (g_bot.answer() && !message.save)) ? spotsOf(rdram, gp) : std::vector<Spot>{};
            const bool person = static_cast<size_t>(g_useSpot) < spots.size() && spots[static_cast<size_t>(g_useSpot)].person;
            if (static_cast<size_t>(g_useSpot) >= spots.size() || ++g_useFrames > (person ? 16 : 64) || (!(g_useLeave && g_useFrames <= 8) && (p3fes_native_present::messageSeen().open || fieldEventState(rdram, gp) != 1u)))
            {
                g_useSpot = -1;
                return;
            }
            Spot s = spots[static_cast<size_t>(g_useSpot)];
            const int step = (g_useFrames - 1) % 16, turn = (g_useFrames - 1) / 16;
            if (!s.person)
            {
                const float x = s.dx, z = s.dz; // as the game wants it, then the other three
                static constexpr float kTurns[4][2] = {{1.0f, 0.0f}, {-1.0f, 0.0f}, {0.0f, 1.0f}, {0.0f, -1.0f}};
                s.dx = x * kTurns[turn][0] - z * kTurns[turn][1];
                s.dz = z * kTurns[turn][0] + x * kTurns[turn][1];
            }
            if (step < 8)
                standAt(rdram, s);
            if (step == 7)
                ps2PadPress("CROSS", 130);
        }

        void applyLines(char *text, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::fprintf(stderr, "[p3fes-warp] now: day %d, time %u\n", static_cast<int16_t>(r32(rdram, kDatDay) & 0xFFFFu),
                         rdram[kDatTime & PS2_RAM_MASK]);
            for (char *line = std::strtok(text, "\r\n"); line; line = std::strtok(nullptr, "\r\n"))
            {
                char name[16] = {}, value[256] = {};
                std::sscanf(line, "%15s %255s", name, value);
                std::vector<uint32_t> list;
                const bool numbers = parseList(value, list) && !list.empty();
                const std::string kind = name;
                if (answerSession() || g_bot.answer())
                {
                    if (kind == "skiptime")
                    {
                        std::fprintf(stderr, "[answer] calendar request ignored\n");
                        continue;
                    }
                    if (kind == "field" || kind == "scene" || kind == "tartarus" || kind == "battle" || kind == "leave")
                    {
                        if (!g_bot.stuck())
                        {
                            std::fprintf(stderr, "[answer] recovery warp ignored while the bot is progressing\n");
                            continue;
                        }
                        std::fprintf(stderr, "[answer] recovery warp %s %s\n", name, value);
                    }
                }
                bool known = true;
                if (kind == "field" && numbers && list.size() >= 2u && list.size() <= 5u)
                {
                    std::fill(std::begin(g_cfg.fieldWords), std::end(g_cfg.fieldWords), 0u);
                    std::copy(list.begin(), list.end(), g_cfg.fieldWords);
                    g_cfg.field = true;
                    g_fieldDone = false;
                    g_timeBefore = -1;
                }
                else if (kind == "scene" && numbers && list.size() >= 2u && list.size() <= 3u)
                {
                    // EVENT/E<major>_<minor>: words 3, 4 and 5 of the block (0x1B7900 reads them)
                    g_cfg.raw = true;
                    g_cfg.rawSeq = 3u;
                    g_cfg.rawWords = {0u, 0u, 0u, list[0], list[1], list.size() > 2u ? list[2] : 0u, 0u};
                    g_rawDone = false;
                    g_sceneRuns = true;
                }
                else if (kind == "tartarus" && numbers && list.size() <= 2u)
                {
                    g_cfg.tartarusWords[0] = list[0];
                    g_cfg.tartarusWords[1] = list.size() > 1u ? list[1] : 0u;
                    g_cfg.tartarus = true;
                    g_tartarusDone = false;
                }
                else if (kind == "battle" && numbers && list.size() == 1u)
                {
                    g_cfg.encounter = list[0];
                    g_cfg.battle = true;
                    g_cfg.battleAt = 0.0;
                    g_battleDone = false;
                }
                else if (kind == "time" && numbers && list.size() == 1u && list[0] <= 9u)
                {
                    g_timeBefore = g_sceneRuns ? g_timeBefore : rdram[kDatTime & PS2_RAM_MASK];
                    rdram[kDatTime & PS2_RAM_MASK] = static_cast<uint8_t>(list[0]);
                }
                else if (kind == "frames" && numbers && list.size() == 1u && list[0] <= 100u)
                    p3fes_native_present::logFrames(static_cast<int>(list[0]));
                else if (kind == "bones" && numbers && list.size() == 1u && list[0] <= 2u)
                    p3fes_native_model_matrices::setMode(static_cast<int>(list[0]));
                else if (kind == "lookups" && numbers && list.size() == 1u && list[0] <= 2u)
                    p3fes_native_user_data::setMode(static_cast<int>(list[0]));
                else if (kind == "states" && numbers && list.size() == 1u && list[0] <= 2u)
                    p3fes_native_frame_cuts::setStateMode(static_cast<int>(list[0]));
                else if ((kind == "hp" || kind == "sp") && numbers && list.size() == 1u && list[0] <= 999u)
                {
                    (kind == "hp" ? g_cfg.hpSet : g_cfg.spSet) = list[0] != 0u; // 0 lets it go again
                    (kind == "hp" ? g_cfg.hp : g_cfg.sp) = list[0];
                }
                else if (kind == "skin" && numbers && list.size() == 1u && list[0] <= 1u)
                    setSkin(list[0] != 0u);
                else if (kind == "new" && numbers && list.size() == 1u && list[0] <= 1u)
                    setNew(list[0] != 0u);
                else if (kind == "hd" && numbers && list.size() == 1u && list[0] <= 1u)
                    p3fes_hd_textures::setOn(list[0] != 0u);
                else if (kind == "profile")
                    startProfile(runtime);
                else if (kind == "compare")
                    g_compare.start({{"moved frames at camera begin", &p3fes_native_frames::setQuickDirty, g_new},
                                     {"frame trees", &p3fes_native_frames::setQuickTrees, g_new},
                                     {"bones of skinned parts", &p3fes_renderware_live::setQuickPalettes, g_new},
                                     {"bones in stretches", &p3fes_native_model_matrices::setQuick, g_new},
                                     {"model parts in changing light", &p3fes_renderware_live::setStaticRules, g_new},
                                     {"newest speedups", &setNew, g_new},
                                     {"graphics packets", &p3fes_native_packets::setEnabled, g_new},
                                     {"draw lists", &p3fes_native_draw_lists::setEnabled, g_new},
                                     {"haze", &p3fes_native_haze::setEnabled, g_new},
                                     {"characters keep state and bones", &setSkin, g_skin}});
                else if (kind == "measure" && numbers && list.size() == 1u && list[0] <= 1u)
                    ps2SetMeasuring(list[0] != 0u);
                else if (kind == "solid" && numbers && list.size() == 1u && list[0] <= 1u)
                    g_ps2SolidParts.store(list[0] != 0u, std::memory_order_relaxed);
                else if (kind == "compact" && numbers && list.size() == 1u && list[0] <= 1u) // for textures loaded from now on
                    g_ps2CompactTextures.store(list[0] != 0u, std::memory_order_relaxed);
                else if (kind == "phases" && numbers && list.size() == 1u && list[0] <= 1u)
                    g_ps2MeshPhases.store(list[0] != 0u, std::memory_order_relaxed);
                else if (kind == "gpumesh" && numbers && list.size() == 1u && list[0] <= 1u)
                    g_ps2GpuMeshes.store(list[0] != 0u, std::memory_order_relaxed);
                else if (kind == "swizzle" && numbers && list.size() == 1u && list[0] <= 1u) // for textures loaded from now on
                    g_ps2SwizzleTextures.store(list[0] != 0u, std::memory_order_relaxed);
                else if (kind == "glcache" && numbers && list.size() == 1u && list[0] <= 1u)
                    g_ps2MeshGlCache.store(static_cast<int>(list[0]), std::memory_order_relaxed);
                else if (kind == "pace" && numbers && list.size() == 1u && list[0] <= 1u)
                    setPace(list[0] != 0u);
                else if (kind == "fps" && numbers && list.size() == 1u && list[0] <= 1u)
                    p3fes_test_menu::showFps(list[0] != 0u);
                else if (kind == "mark")
                    std::fprintf(stderr, "[p3fes-mark] ---- the user marked this moment ----\n");
                else if (kind == "now")
                    ; // see needsNoField
                else if ((kind == "foeskill" || kind == "myskill") && numbers && list.size() <= 2u &&
                         list[0] < p3fes_debug_skills::kSkills)
                {
                    // foeskill/myskill id[,enemy or pc id]: the next such action uses the skill; 0 takes the request back
                    auto &request = kind == "foeskill" ? g_skills.foe : g_skills.my;
                    request.skill = list[0];
                    request.unit = list.size() > 1u ? list[1] : 0u;
                    g_skills.noTargetFor = 0u;
                }
                else if (kind == "foeskills")
                    p3fes_debug_skills::list(rdram, getRegU32(ctx, 28));
                else if (kind == "foeturn" && (!numbers || (list.size() == 1u && list[0] <= 1u)))
                {
                    // party actions wait until an enemy acts
                    g_skills.foeTurn = !numbers || list[0] != 0u;
                    g_skills.waited = 0u;
                }
                else if (kind == "foehp" && numbers && list.size() == 1u && list[0] <= 1u)
                    g_cfg.foeHp = list[0] != 0u;
                else if (kind == "party" && numbers && list.size() <= 3u && std::all_of(list.begin(), list.end(), [](uint32_t id) { return id == 0u || (id >= 2u && id <= 10u); }))
                {
                    for (uint32_t slot = 0u; slot < 3u; ++slot)
                    {
                        uint32_t v0 = 0u;
                        callGuest(runtime->lookupFunction(kDatSetPartyId), rdram, ctx, runtime, slot, slot < list.size() ? list[slot] : 0u, 0u, 0u, v0);
                        const uint32_t id = r16(rdram, kPartyIds + 2u * slot);
                        if (id < 2u || id > 10u)
                            continue;
                        const uint32_t unit = partyUnit(id);
                        uint32_t maxHp = 0u, level = 0u;
                        callGuest(runtime->lookupFunction(kDatCalcGetMaxHp), rdram, ctx, runtime, unit, 0u, 0u, 0u, maxHp);
                        callGuest(runtime->lookupFunction(kDatGetLevel), rdram, ctx, runtime, id, 0u, 0u, 0u, level);
                        std::fprintf(stderr, "[p3fes-warp] party slot %u: character %u (unit id %u) level %u hp %u of %u sp %u\n", slot, id, r16(rdram, unit + 2u),
                                     level & 0xFFu, r16(rdram, unit + 8u), maxHp & 0xFFFFu, r16(rdram, unit + 10u));
                    }
                    g_cfg.party = std::any_of(list.begin(), list.end(), [](uint32_t id) { return id != 0u; });
                }
                else if (kind == "persona" && numbers && list.size() <= 11u &&
                         std::all_of(list.begin(), list.end(), [](uint32_t id) { return id >= 1u && id <= 255u; }))
                {
                    for (const uint32_t id : list)
                    {
                        if (stockSlot(rdram, id) < 12u)
                            continue; // already there
                        uint32_t entry = 0u;
                        const bool ok = callGuest(runtime->lookupFunction(kDatPersonaAdd), rdram, ctx, runtime, id, 0u, 0u, 0u, entry);
                        std::fprintf(stderr, "[p3fes-warp] persona %u: %s\n", id, !ok ? "DID NOT RETURN" : entry ? "added" : "no free slot");
                        if (!ok)
                            break;
                    }
                    for (uint32_t slot = 0u; slot < 12u; ++slot)
                    {
                        const uint32_t entry = kPersonaStock + slot * 0x34u;
                        if ((r32(rdram, entry) & 1u) == 0u)
                            continue;
                        std::fprintf(stderr, "[p3fes-warp] stock %u: id %u level %u skills", slot, r32(rdram, entry) >> 16u, rdram[entry + 4u]);
                        for (uint32_t i = 0u; i < 4u; ++i)
                            std::fprintf(stderr, " %X %X", r32(rdram, entry + 0xCu + i * 4u) & 0xFFFFu, r32(rdram, entry + 0xCu + i * 4u) >> 16u);
                        std::fprintf(stderr, "\n");
                    }
                }
                else if ((kind == "equip" || kind == "wear") && numbers && list.size() == 1u &&
                         (kind == "wear" ? (list[0] = stockSlot(rdram, list[0])) : list[0]) < 12u)
                {
                    uint32_t v0 = 0u;
                    const bool ok = callGuest(runtime->lookupFunction(kDatPersonaEquip), rdram, ctx, runtime, list[0], 0u, 0u, 0u, v0);
                    std::fprintf(stderr, "[p3fes-warp] equip slot %u: %s\n", list[0], ok && v0 ? "ok" : "refused");
                }
                else if (kind == "peek" && numbers && list.size() == 2u && list[1] <= 0x4000u &&
                         list[0] < PS2_RAM_SIZE && list[1] <= PS2_RAM_SIZE - list[0])
                {
                    for (uint32_t at = 0u; at < list[1]; at += 16u)
                    {
                        char text[17] = {};
                        uint32_t words[4] = {};
                        for (uint32_t i = 0u; i < 16u; ++i)
                        {
                            const uint8_t byte = at + i < list[1] ? rdram[list[0] + at + i] : 0u;
                            words[i / 4u] |= static_cast<uint32_t>(byte) << (8u * (i % 4u));
                            text[i] = byte >= 32u && byte < 127u ? static_cast<char>(byte) : '.';
                        }
                        if (words[0] | words[1] | words[2] | words[3])
                            std::fprintf(stderr, "[p3fes-peek] %08X %08X %08X %08X %08X %s\n", static_cast<unsigned>(list[0] + at),
                                         static_cast<unsigned>(words[0]), static_cast<unsigned>(words[1]),
                                         static_cast<unsigned>(words[2]), static_cast<unsigned>(words[3]), text);
                    }
                }
                else if (kind == "press") // press cross[,300]: a button for some milliseconds
                {
                    std::string button = value;
                    int time = 250;
                    if (const size_t comma = button.find(','); comma != std::string::npos)
                    {
                        time = std::clamp(std::atoi(button.c_str() + comma + 1u), 50, 10000);
                        button.resize(comma);
                    }
                    for (char &c : button)
                        c = c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
                    known = ps2PadPress(button.c_str(), time);
                }
                else if (kind == "auto" && numbers && list.size() == 1u && list[0] <= 3600u)
                    ps2PadAutoCross(static_cast<int>(list[0])); // cross again and again for so many seconds, 0 stops it
                else if (kind == "smooth" && numbers && list.size() == 1u && (list[0] == 0u || list[0] == 2u || list[0] == 4u)) // smooth edges (raylib_vita.cpp)
                {
                    std::FILE *file = std::fopen("ux0:data/p3fes/smoothing.txt", "w");
                    known = file && std::fprintf(file, "%u\n", list[0]) > 0;
                    if (file)
                        std::fclose(file);
                }
                else if (kind == "film" && numbers && list.size() == 1u && list[0] < 64u) // plays a film by its number; the game goes on behind it
                {
                    std::string name;
                    for (uint32_t at = r32(rdram, 0x5D4B74u + list[0] * 40u); at != 0u && rdram[at & PS2_RAM_MASK] != 0u && name.size() < 64u; ++at)
                        name.push_back(static_cast<char>(std::toupper(rdram[at & PS2_RAM_MASK])));
                    if (const size_t slash = name.find_last_of("/\\"); slash != std::string::npos)
                        name.erase(0u, slash + 1u);
                    name.resize(std::min(name.size(), name.find('.')));
                    known = !name.empty() && p3fes_native_movie::request({name, "", p3fes_disc_films::subtitlesOf(rdram, list[0], name), 0u});
                    std::fprintf(stderr, "[p3fes-warp] film %u is %s\n", list[0], name.c_str());
                    if (known)
                        p3fes_native_present::setHostPresentationPaused(true), g_testFilm = true;
                }
                else if (kind == "direct" && numbers && list.size() == 1u) // the player chooses for his friends (p3fes_party_control.cpp)
                    p3fes_party_control::setEnabled(list[0] != 0u);
                else if (kind == "heap") // who holds the memory of the game
                    ps2xReportGuestHeap(rdram, true);
                else if (kind == "quit") // ends the game; storybot.py then starts it again from the newest save, with the build that lies there by then
                {
                    std::fprintf(stderr, "[p3fes-warp] quit\n");
                    ps2FlushMemoryCards();
                    std::fflush(stderr);
                    std::_Exit(0);
                }
                else if (kind == "keys") // keys down,down,cross: helps the bot, which then goes on by itself
                    known = g_bot.help(value);
                else if (kind == "bot" && numbers && list.size() == 1u && (list[0] == 2u || list[0] == 3u)) // 2: waits, 3: goes on where it was
                {
                    g_bot.pause(list[0] == 2u);
                    if (answerSession())
                        g_answerPaused.store(list[0] == 2u);
                }
                else if (kind == "bot" && numbers && list.size() == 1u && (list[0] <= 1u || list[0] == 4u)) // plays the story by itself, 4: and tries everything
                {
                    g_bot.start(list[0] != 0u, list[0] == 4u, answerSession() || answerScenario(rdram, getRegU32(ctx, 28)));
                    if (answerSession())
                    {
                        g_answerStopped.store(list[0] == 0u);
                        g_answerPaused.store(false);
                        g_answerHelp.store(AnswerHelp::None);
                    }
                    ps2PadBot(0u);
                    g_cfg.party = g_cfg.hpSet = g_cfg.spSet = list[0] != 0u;
                    g_cfg.hp = g_cfg.sp = 999u;
                }
                else if (kind == "transfer" && numbers && list.size() == 1u && list[0] <= 1u) // a file or picture is being fetched: slow frames until 0 are not the game's
                    std::fprintf(stderr, "[transfer] %s\n", list[0] != 0u ? "begins" : "ends");
                else if (kind == "session" && numbers && list.size() == 1u && list[0] <= 1u) // the story bot with its own card, 0: back to the user's game
                {
                    if (answerSession() && list[0] == 0u)
                        std::fprintf(stderr, "[answer] stopped by request\n");
                    known = startAgain(static_cast<int>(list[0]));
                }
                else if (kind == "session" && numbers && list.size() == 1u && list[0] == 3u)
                    known = startAgain(3);
                else if (kind == "session" && numbers && list.size() <= 2u && list[0] == 2u) // the list of saves; 2,5: from the fifth
                    known = list.size() == 2u ? beginStop(static_cast<int>(list[1]) - 1) : botStop() >= 0 ? startAgain(2) : beginStop(0);
                else if (kind == "spots") // what the player can use here
                {
                    const std::vector<Spot> spots = spotsOf(rdram, getRegU32(ctx, 28));
                    std::fprintf(stderr, "[spots] %d,%d: %u, event state %u\n", g_placeMajor, g_placeMinor, static_cast<unsigned>(spots.size()),
                                 fieldEventState(rdram, getRegU32(ctx, 28)));
                    const uint32_t count = r32(rdram, 0x00869F60u + 0x1144u), table = r32(rdram, 0x00869F60u + 0x1148u); // what each area does
                    for (size_t i = 0u; i < spots.size(); ++i)
                    {
                        const Spot &s = spots[i];
                        std::fprintf(stderr, "[spots] %u %s id=%u at %.0f %.0f %.0f", static_cast<unsigned>(i), s.shadow ? "shadow" : s.person ? "person" : "area", s.id, s.x, s.y, s.z);
                        for (uint32_t w = 0u; !s.person && (s.id & 0x3FFu) < count && w < 11u; ++w)
                            std::fprintf(stderr, " %08X", r32(rdram, table + (s.id & 0x3FFu) * 44u + w * 4u));
                        std::fputc('\n', stderr);
                    }
                    // every unit of the place, with the words that point to a model (a matrix)
                    const uint32_t world = r32(rdram, getRegU32(ctx, 28) - 0x57B0u), heads = world ? r32(rdram, world + 8u) : 0u;
                    for (uint32_t k = 0u; heads != 0u && k < 22u; ++k)
                        for (uint32_t unit = r32(rdram, heads + k * 4u), n = 0u; unit != 0u && n < 40u; unit = r32(rdram, unit + 0xF8u), ++n)
                        {
                            std::fprintf(stderr, "[units] kind %u id=%04X %08X", k, r32(rdram, unit) & 0xFFFFu, unit);
                            for (uint32_t o = 0x10u; o < 0x220u; o += 4u)
                            {
                                const uint32_t p = r32(rdram, unit + o);
                                if (p < 0x100000u || p >= 0x2000000u || (p & 15u) != 0u)
                                    continue;
                                const float a = rf32(rdram, p + 0x20u), b = rf32(rdram, p + 0x24u), c = rf32(rdram, p + 0x28u), l = a * a + b * b + c * c;
                                if (l > 0.98f && l < 1.02f)
                                    std::fprintf(stderr, " +%X:(%.0f %.0f %.0f)", o, rf32(rdram, p + 0x30u), rf32(rdram, p + 0x34u), rf32(rdram, p + 0x38u));
                            }
                            std::fputc('\n', stderr);
                        }
                }
                else if (kind == "use" && numbers && list.size() == 1u && list[0] < 200u) // stands on spot n and presses cross
                {
                    g_useSpot = static_cast<int>(list[0]);
                    g_useFrames = 0;
                    g_useLeave = false;
                }
                else if (kind == "turbo" && numbers && list.size() == 1u && list[0] >= 1u && list[0] <= 8u) // tests: n times as fast
                    ps2SetTurbo(static_cast<int>(list[0]));
                else if (kind == "day" && numbers && list.size() == 1u && list[0] <= 364u) // only the number; no events, flags stay
                    w32(rdram, kDatDay, (r32(rdram, kDatDay) & 0xFFFF0000u) | list[0]);
                else if (kind == "trace") // trace 27c000-300000
                {
                    unsigned from = 0u, to = 0u;
                    known = std::sscanf(value, "%x-%x", &from, &to) == 2 && from < to;
                    if (known)
                        std::fprintf(stderr, "[calls] counts %d functions\n", p3fes_call_trace::wrap(*runtime, from, to));
                }
                else if (kind == "rounding" && numbers && list.size() == 1u && list[0] <= 1u) // 1: like the PS2, 0: to the nearest
                {
                    // 1 + 3/4 of the last digit: 1.0 when results are cut off
                    volatile float one = 1.0f, bit = 8.940697e-8f;
                    const auto cut = [&] { return one + bit == 1.0f ? "cut off" : "rounded"; };
                    const char *before = cut();
                    ps2_game_rounding::g_cutOff = list[0] != 0u;
                    ps2_game_rounding::keep();
                    const char *after = cut();
#if defined(PLATFORM_VITA)
                    sceKernelDelayThread(100);
#endif
                    const char *later = cut();
                    std::fprintf(stderr, "[p3fes-warp] results were %s, now %s, after a system call %s; put back %u times\n", before, after, later,
                                 static_cast<unsigned>(ps2_game_rounding::g_lost));
                }
                else if (kind == "calls") // calls [most]
                    p3fes_call_trace::report(numbers ? list[0] : 0u);
                else if (kind == "skiptime") // the calendar goes on to the next part of the day (clndReqSkip)
                {
                    uint32_t v0 = 0u;
                    known = callGuest(runtime->lookupFunction(0x0017FA10u), rdram, ctx, runtime, 0u, 0u, 0u, 0u, v0);
                }
                else if (kind == "shot" && numbers && list.size() == 1u && list[0] <= 999999u)
                    p3fes_native_present::requestShot(static_cast<int>(list[0]));
                else if (kind == "skip")
                {
                    std::vector<p3fes::native_renderer::MeshId> ids;
                    for (const char *cursor = value; *cursor;)
                    {
                        char *end = nullptr;
                        const unsigned long long id = std::strtoull(cursor, &end, 16);
                        if (end == cursor)
                            break;
                        ids.push_back(id);
                        cursor = *end == ',' ? end + 1 : end;
                    }
                    p3fes_native_present::setSkippedMeshes(std::move(ids));
                }
                else
                    known = false;
                std::fprintf(stderr, "[p3fes-warp] live request '%s %s' %s\n", name, value, known ? "accepted" : "NOT UNDERSTOOD");
            }
        }

        // P3FES_WARP_LIVE: turns the lines of warp.req into the same requests the environment variables make. A thread of its
        // own looks for the file once a second. The game thread did it up to fast45: about 2 ms each time on the memory card,
        // and most likely the 30 to 43 ms of native time in kwlnUpdate (0x1983A0) while a room was still loading
        // (fast44prof-1.log at 70.9 and 296.5 s, vita-1226-evening.log at 122.5 s).
        std::mutex g_liveMutex;
        std::string g_liveText;          // guarded by g_liveMutex
        std::atomic<int> g_liveState{0}; // 0 the thread looks, 1 text for the game thread, 2 taken: the file can go

#if defined(PLATFORM_VITA)
        struct AnswerPlace
        {
            const char *kind = "title";
            int major = -1, minor = -1, stage = -1, floor = -1, encounter = -1;
            bool scene = false;
            bool operator==(const AnswerPlace &) const = default;
        };
        std::mutex g_answerPlaceMutex;
        AnswerPlace g_answerPlace;
        bool g_answerPictureRequested = false;

        int answerFreeMemory()
        {
            SceKernelFreeMemorySizeInfo info{};
            info.size = sizeof(info);
            return sceKernelGetFreeMemorySize(&info) >= 0 ? info.size_user / 1024 : -1;
        }

        bool answerScreenshot(const std::string &name)
        {
            SceDisplayFrameBuf buf{};
            buf.size = sizeof(buf);
            if (sceDisplayGetFrameBuf(&buf, SCE_DISPLAY_SETBUF_IMMEDIATE) < 0 || !buf.base ||
                buf.pixelformat != SCE_DISPLAY_PIXELFORMAT_A8B8G8R8 || buf.width < 2u || buf.width > 960u ||
                buf.height < 2u || buf.height > 544u || buf.pitch < buf.width)
                return false;
            const unsigned w = buf.width / 2u, h = buf.height / 2u;
            std::vector<uint8_t> rgb(w * h * 3u);
            const auto *pixels = static_cast<const uint8_t *>(buf.base);
            for (unsigned y = 0; y < h; ++y)
                for (unsigned x = 0; x < w; ++x)
                    std::memcpy(rgb.data() + (y * w + x) * 3u, pixels + (y * buf.pitch + x) * 8u, 3u);
            if (std::none_of(rgb.begin(), rgb.end(), [](uint8_t value) { return value != 0u; }))
                return false;
            const std::string dir = std::string(kBotFolder) + "pictures";
            sceIoMkdir(dir.c_str(), 0777);
            const std::string path = dir + "/" + name + ".ppm", part = dir + "/answer-picture.tmp";
            FILE *file = std::fopen(part.c_str(), "wb");
            if (!file)
                return false;
            const bool header = std::fprintf(file, "P6\n%u %u\n255\n", w, h) > 0;
            const bool pixelsWritten = header && std::fwrite(rgb.data(), 1, rgb.size(), file) == rgb.size();
            if (std::fclose(file) != 0 || !pixelsWritten || std::rename(part.c_str(), path.c_str()) != 0)
            {
                std::remove(part.c_str());
                return false;
            }
            ps2xVitaPruneBotFiles(dir, ".ppm", 120u);
            return true;
        }

        void answerWatchTick(uint32_t gameFrame)
        {
            using namespace std::chrono;
            const uint64_t ms = static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
            static uint64_t lastBeat = ms, lastShot = ms, logStart = ms, entered = ms, lastSizeCheck = ms;
            static unsigned beat = 0u, shot = 0u;
            static std::string log = ps2xVitaAnswerLog(false), run = log.substr(0u, log.size() - 4u), picture;
            static AnswerPlace place{"boot"};
            static p3fes_story_bot::FrameStats stats;
            static p3fes_story_bot::AnswerScenePicture scenePicture;
            static bool pictureDue = false;
            const uint32_t frames = g_answerPictures.load(std::memory_order_relaxed);
            AnswerPlace next;
            bool force;
            {
                std::lock_guard<std::mutex> lock(g_answerPlaceMutex);
                next = g_answerPlace;
                force = std::exchange(g_answerPictureRequested, false);
            }
            if (p3fes_native_movie::status() == p3fes_native_movie::Status::Playing)
                next.kind = "film";
            const auto report = [&](const char *event) {
                std::fprintf(stderr, "[answer] %s %s %d,%d stage=%d floor=%d encounter=%d mean=%.2f worst=%.2f missed30=%u free_user_kib=%d\n",
                             event, place.kind, place.major, place.minor, place.stage, place.floor, place.encounter,
                             stats.mean(ms, frames), stats.worst(ms, frames), stats.missed(ms, frames), answerFreeMemory());
            };
            const bool changed = !(next == place);
            bool rotate = ms - logStart >= 5u * 60u * 1000u;
            if (ms - lastSizeCheck >= 10000u)
            {
                lastSizeCheck = ms;
                SceIoStat file{};
                if (sceIoGetstat((std::string(kBotFolder) + "log/" + log).c_str(), &file) >= 0 && file.st_size >= 2 * 1024 * 1024)
                    rotate = true;
            }
            if (std::strcmp(place.kind, "boot") != 0 && stats.sample(ms, frames))
                report("[slow]");
            if (changed)
            {
                if (std::strcmp(place.kind, "boot") != 0)
                    report("end");
                if (pictureDue)
                    std::fprintf(stderr, "[answer] picture request coalesced after %s %d,%d\n", place.kind, place.major, place.minor);
                if ((next.stage >= 0 && next.stage != place.stage) || rotate)
                {
                    log = ps2xVitaAnswerLog(true);
                    logStart = ms;
                }
                place = next;
                entered = ms;
                stats.reset(ms, frames);
                report("entry");
                std::fprintf(stderr, "[answer] picture requested %s %d,%d\n", place.kind, place.major, place.minor);
                pictureDue = true;
            }
            else if (rotate)
            {
                log = ps2xVitaAnswerLog(true);
                logStart = ms;
                report("continues");
            }
            pictureDue = pictureDue || force || ms - lastShot >= 5u * 60u * 1000u;
            const bool capture = scenePicture.due(ms, next.scene, next.major, next.minor) || (pictureDue && ms - entered >= 200u);
            if (capture)
            {
                lastShot = ms;
                pictureDue = false;
                char id[16];
                std::snprintf(id, sizeof(id), "-%06u", ++shot);
                picture = run + id;
                const bool saved = answerScreenshot(picture);
                std::fprintf(stderr, "[answer] picture %s %s %s %d,%d floor=%d encounter=%d\n", picture.c_str(),
                             saved ? "saved" : "watcher", place.kind, place.major, place.minor, place.floor, place.encounter);
                picture += saved ? ".ppm" : ".png";
            }
            if (!capture && beat && ms - lastBeat < 10000u)
                return;
            lastBeat = ms;
            const std::string path = std::string(kBotFolder) + "now.txt", part = path + ".tmp";
            if (FILE *file = std::fopen(part.c_str(), "w"))
            {
                std::fprintf(file, "beat %u frame %u render %u mode answer run %s log %s stage %d floor %d place %d,%d kind %s stuck %d done %d picture %s\n",
                             ++beat, gameFrame, frames, run.c_str(), log.c_str(), place.stage, place.floor, place.major, place.minor,
                             place.kind, g_botStuck.load() ? 1 : 0, g_answerStopped.load() ? 1 : 0, picture.empty() ? "-" : picture.c_str());
                if (std::fclose(file) == 0 && std::rename(part.c_str(), path.c_str()) != 0)
                {
                    std::remove(path.c_str());
                    std::rename(part.c_str(), path.c_str());
                }
            }
        }
#endif
        bool isAnswerHelpRequest(std::string_view text)
        {
            while (!text.empty())
            {
                const size_t first = text.find_first_not_of(" \t\r\n");
                if (first == std::string_view::npos)
                    break;
                text.remove_prefix(first);
                const auto command = text.substr(0, text.find_first_of(" \t\r\n"));
                for (const std::string_view name : {"keys", "press", "use", "spots", "shot", "bot", "session", "quit",
                                                   "field", "scene", "tartarus", "battle", "leave", "auto", "direct"})
                    if (command == name)
                        return true;
                const size_t next = text.find('\n');
                if (next == std::string_view::npos)
                    break;
                text.remove_prefix(next + 1u);
            }
            return false;
        }

        bool watchRequestFile(const char *path, int &waited, bool immediate = false)
        {
            const int state = g_liveState.load(std::memory_order_acquire);
            if (state == 2)
            {
                std::remove(path);
                g_liveState.store(0, std::memory_order_release);
                return false;
            }
            if (!immediate && waited < 20)
                return false;
            waited = 0;
            int taken = 1; // not taken for a second (no live field yet): the file may be a newer one
            if (state == 1 && !g_liveState.compare_exchange_strong(taken, 0, std::memory_order_acq_rel))
                return false;
            FILE *file = std::fopen(path, "rb");
            if (!file)
                return false;
            char text[512] = {};
            const size_t size = std::fread(text, 1u, sizeof(text) - 1u, file);
            std::fclose(file);
            if (size == 0u || text[size - 1u] != '\n')
                return false; // still being written
            bool help;
            {
                std::lock_guard<std::mutex> lock(g_liveMutex);
                const std::string_view request(text, size);
                help = answerSession() && (state != 1 || request != g_liveText) && isAnswerHelpRequest(request);
                g_liveText.assign(request);
            }
            g_liveState.store(1, std::memory_order_release);
            return help;
        }

        void answerRestartTick(bool noFrames, bool request, const char *path, int &waited)
        {
            static p3fes_story_bot::AnswerHelpWait wait;
            static bool warned = false;
            AnswerHelp reason = g_answerHelp.load();
            if (reason == AnswerHelp::None && noFrames)
                reason = AnswerHelp::NoFrames;
            const bool paused = g_answerPaused.load() || g_answerStopped.load();
            if (reason == AnswerHelp::NoFrames && !paused && !warned)
                std::fprintf(stderr, "[bot] HELP The Answer game thread stopped producing frames\n");
            warned = reason == AnswerHelp::NoFrames && !paused;
            using namespace std::chrono;
            const auto ms = duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
            if (!wait.expired(static_cast<uint64_t>(ms), reason, request, paused) || g_answerRestarting.load())
                return;
            // Check for help that arrived after the final one-second file poll.
            if (waited != 0 && watchRequestFile(path, waited, true))
            {
                wait.expired(static_cast<uint64_t>(ms), reason, true, false);
                return;
            }
            const char *why = "The Answer stopped progressing";
            if (reason == AnswerHelp::BootTitle)
                why = "The Answer title did not advance";
            else if (reason == AnswerHelp::ReturnedToTitle)
                why = "unexpected title screen";
            else if (reason == AnswerHelp::NoFrames)
                why = "the game stands still";
            botStartAgain(-1, why);
        }

        void watchLiveRequests()
        {
#if defined(PLATFORM_VITA)
            const char *path = "ux0:data/p3fes/warp.req";
#else
            const char *path = "warp.req";
#endif
            for (int waited = 0;; ++waited)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                const bool request = watchRequestFile(path, waited);
                if (botSession()) // the game itself stands still: no frame for four minutes
                {
                    static uint32_t seen = 0u, same = 0u;
                    const uint32_t now = g_menuFrames.load(std::memory_order_relaxed);
                    same = now == seen ? same + 1u : 0u;
                    seen = now;
                    if (answerSession() && p3fes_native_movie::status() == p3fes_native_movie::Status::Playing)
                        same = 0u;
                    if (answerSession())
                        answerRestartTick(same >= 4u * 60u * 20u, request, path, waited);
                    else if (same == 4u * 60u * 20u)
                        botStartAgain(g_botDay.load(std::memory_order_relaxed), "the game stands still");
                    static uint32_t beat = 0u; // every ten seconds a small file: whoever watches from outside need not fetch the log
#if defined(PLATFORM_VITA)
                    if (answerSession())
                        answerWatchTick(now);
                    else
#endif
                    if (++beat % 200u == 0u)
                        if (FILE *file = std::fopen((std::string(kBotFolder) + "now.txt").c_str(), "w"))
                        {
                            std::fprintf(file, "beat %u frame %u day %d time %d place %d,%d stuck %d\n", beat / 200u, now, g_botDay.load(std::memory_order_relaxed), g_botTime.load(std::memory_order_relaxed),
                                         g_placeMajor, g_placeMinor, g_botStuck.load(std::memory_order_relaxed) ? 1 : 0);
                            std::fclose(file);
                        }
                }
            }
        }
        void readLiveRequests(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            static const bool started = [] {
                std::thread(watchLiveRequests).detach();
                return true;
            }();
            (void)started;
            if (g_liveState.load(std::memory_order_acquire) != 1)
                return;
            char text[512] = {};
            {
                std::lock_guard<std::mutex> lock(g_liveMutex);
                std::memcpy(text, g_liveText.data(), std::min(g_liveText.size(), sizeof(text) - 1u));
            }
            if (r32(rdram, kFieldGlobal) == 0u && !needsNoField(text))
                return; // a scene request waits for a live field
            int ready = 1;
            if (g_liveState.compare_exchange_strong(ready, 2, std::memory_order_acq_rel))
                applyLines(text, rdram, ctx, runtime);
        }

        // The sequence manager's work area: +8 current sequence, +9 requested one (s8, -1 = none). 0: not found.
        uint32_t findAdmini(const uint8_t *rdram, uint32_t gp)
        {
            const char *name = reinterpret_cast<const char *>(rdram + ((gp - 0x67F0u) & PS2_RAM_MASK));
            for (uint32_t head : {gp - 0x4C8Cu, gp - 0x4C80u, gp - 0x4C74u})
            {
                uint32_t task = r32(rdram, head);
                for (int n = 0; task != 0u && n < 96; ++n, task = r32(rdram, task + 0x40u))
                    if (std::strncmp(reinterpret_cast<const char *>(rdram + (task & PS2_RAM_MASK)), name, 24u) == 0)
                        return r32(rdram, task + 0x3Cu);
            }
            return 0u;
        }

        std::string_view answerProcedure(const uint8_t *rdram, uint32_t script, uint32_t size, unsigned procedure)
        {
            // FLW0's first section is a table of procedure labels. Validate the guest file's bounds before indexing it.
            if (!script || size < 48u || script > PS2_RAM_MASK || size - 1u > PS2_RAM_MASK - script ||
                r32(rdram, script + 8u) != 0x30574C46u || r32(rdram, script + 32u) != 0u)
                return {};
            const uint32_t stride = r32(rdram, script + 36u), count = r32(rdram, script + 40u), offset = r32(rdram, script + 44u);
            if (stride != 32u || offset > size || count > (size - offset) / stride || procedure >= count)
                return {};
            const char *name = reinterpret_cast<const char *>(rdram + script + offset + procedure * stride);
            const char *end = std::find(name, name + 24u, '\0');
            return {name, static_cast<size_t>(end - name)};
        }

        void answerState(const uint8_t *rdram, uint32_t gp, const std::vector<Spot> &spots, p3fes_story_bot::State &state)
        {
            using p3fes_story_bot::SpotRole;
            state.stage = static_cast<int>(r32(rdram, kAnswerStage));
            // The first seven unlocks are the successive entry tests in the hub's f039 script.
            constexpr unsigned cleared[] = {734u, 722u, 723u, 724u, 725u, 726u, 728u};
            unsigned door = 0u;
            while (door < std::size(cleared) && getFlag(rdram, cleared[door]))
                ++door;
            for (unsigned flag = 720u; flag <= 734u; ++flag)
                if (getFlag(rdram, flag))
                    state.progress |= 1u << (flag - 720u);
            uint32_t script = r32(rdram, gp - 0x4AC8u), scriptSize = r32(rdram, gp - 0x4ACCu);
            if (const uint32_t task = r32(rdram, gp - 0x4A88u))
                if (const uint32_t data = r32(rdram, task + 0x3Cu))
                {
                    state.floor = static_cast<int>(r32(rdram, data + 4u));
                    const uint32_t table = r32(rdram, data + 0x20u);
                    state.fixedFloor = state.floor < 2 || state.floor >= 400 ||
                        (table != 0u && r16(rdram, table + 16u * static_cast<unsigned>(state.floor) + 2u) != 0u);
                    if (r32(rdram, kFieldGlobal + 0x1148u) && r32(rdram, kFieldGlobal + 0x1144u)) // the made floors have no such table
                        state.fixedFloor = true;
                    if (!state.fixedFloor)
                    {
                        script = r32(rdram, data + 0x34u);
                        scriptSize = r32(rdram, data + 0x38u);
                    }
                }
            state.spotActive = g_useSpot >= 0;
            state.saveReady = answerSession() && state.control && !state.saveMenu && !state.fight && !state.choice &&
                (state.sequence == 2 || state.sequence == 5);
            const uint32_t count = r32(rdram, kFieldGlobal + 0x1144u), table = r32(rdram, kFieldGlobal + 0x1148u);
            // The hub: a dungeon's own doors to the floors it has reached (word 0 of the row is their flag) save the climb.
            unsigned warp = 0u;
            if (state.major == 39 && table)
            {
                constexpr unsigned kDoors[] = {6u, 8u, 10u, 13u, 16u, 19u, 22u, 25u};
                for (uint32_t row = 0u; row < count && row < 64u && door < 7u; ++row)
                    if (const unsigned procedure = r16(rdram, table + row * 44u + 16u), flag = r32(rdram, table + row * 44u);
                        procedure > kDoors[door] && procedure < kDoors[door + 1u] && procedure > warp && flag != 0xFFFFFFFFu && getFlag(rdram, flag))
                        warp = procedure;
            }
            state.saveSpot = -1;
            for (size_t i = 0u; i < spots.size(); ++i)
            {
                const Spot &spot = spots[i];
                const unsigned row = spot.id & 0x3FFu;
                SpotRole role = spot.shadow ? SpotRole::Shadow : SpotRole::Other;
                if (!spot.person && table && row < count)
                {
                    const unsigned procedure = r16(rdram, table + row * 44u + 16u);
                    role = p3fes_story_bot::answerHitRole(state.major, state.fixedFloor ? -1 : state.floor, procedure, door);
                    if (warp != 0u && (procedure == warp || role == SpotRole::Forward))
                        role = procedure == warp ? SpotRole::Forward : SpotRole::Ignore;
                    if (state.major == 39 && procedure == 25u && getFlag(rdram, 732u)) // done: the way on is the door in the middle of the hub
                        role = SpotRole::Ignore;
                    if (role == SpotRole::Other)
                        role = p3fes_story_bot::answerScriptRole(answerProcedure(rdram, script, scriptSize, procedure));
                    if (state.major == 5 && role == SpotRole::Return) // the mall: the golden door back is the story's way
                        role = SpotRole::Forward;
                    if (state.major == 4 && state.minor == 10 && role == SpotRole::Other) // the lounge: down to the Desert of Doors, and the way to the Velvet Room
                        role = procedure == 24u ? SpotRole::Forward : row == 6u ? SpotRole::Ignore : role;
                }
                if (role == SpotRole::Save && state.saveReady)
                    state.saveSpot = static_cast<int>(i);
                state.roles.push_back(role);
                state.ids.push_back(spot.id);
            }
            // Who stands in the way out is the device itself, or somebody who asks the same.
            for (size_t i = 0u; i < spots.size(); ++i)
                for (size_t k = 0u; k < spots.size() && state.floor >= 2 && spots[i].person && !spots[i].shadow; ++k)
                    if (state.roles[k] == SpotRole::Return && !spots[k].person && std::hypot(spots[i].x - spots[k].x, spots[i].z - spots[k].z) < 250.0f)
                        state.roles[i] = SpotRole::Return;
        }

        bool answerTitle(const uint8_t *rdram, uint32_t gp, bool playing)
        {
            if (!answerSession())
                return false;
            const uint32_t root = r32(rdram, gp - 0x4968u);
            const bool active = root && (r32(rdram, root) & 1u) != 0u;
            if (!active)
                return false;
            const unsigned state = r32(rdram, root + 4u), cursor = r32(rdram, root + 0x4520u);
            if (playing && state != 8u && state != 9u)
                return false; // the title task can still be cleaning up while the campaign initializes
            static unsigned frames = 0u;
            const auto button = p3fes_story_bot::answerTitleButton(state, cursor, g_answerResume);
            const bool booting = !playing && !g_answerStopped.load() && !g_answerPaused.load();
            ps2PadBot(booting && ++frames % 24u < 4u ? button : 0u);
            static unsigned waiting = 0u, lastState = 0u, lastCursor = 0u;
            waiting = booting && button && state == lastState && cursor == lastCursor ? waiting + 1u : 0u;
            lastState = state;
            lastCursor = cursor;
            if (booting && g_botStuck.exchange(waiting >= 90u * 30u, std::memory_order_relaxed) && waiting < 90u * 30u)
                std::fprintf(stderr, "[bot] goes on from the title\n");
            if (waiting == 90u * 30u)
                std::fprintf(stderr, "[bot] HELP The Answer title did not advance, state=%u cursor=%u\n", state, cursor);
            if (booting)
                g_answerHelp.store(waiting >= 90u * 30u ? AnswerHelp::BootTitle : AnswerHelp::None);
#if defined(PLATFORM_VITA)
            const std::lock_guard<std::mutex> lock(g_answerPlaceMutex);
            g_answerPlace = {g_answerStopped.load() ? "done" : "title", static_cast<int>(state), -1};
            g_answerPictureRequested = g_answerPictureRequested || waiting == 90u * 30u;
#endif
            return true;
        }

        void answerLoadout(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            // The Journey's test loadout. Keep the equipped test Persona after tutorial or battle scripts replace it.
            uint32_t result = 0u;
            for (unsigned id : {62u, 104u, 111u})
                if (stockSlot(rdram, id) == 12u)
                    callGuest(runtime->lookupFunction(kDatPersonaAdd), rdram, ctx, runtime, id, 0u, 0u, 0u, result);
            const unsigned slot = stockSlot(rdram, 111u);
            if (slot < 12u && callGuest(runtime->lookupFunction(0x0016C860u), rdram, ctx, runtime, 1u, 0u, 0u, 0u, result) && result != 111u)
                callGuest(runtime->lookupFunction(kDatPersonaEquip), rdram, ctx, runtime, slot, 0u, 0u, 0u, result);
        }

        // Once per game frame: tells the test menu where the game is and applies what the user chose there.
        void menuFrame(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_menuFrames.fetch_add(1u, std::memory_order_relaxed);
            const uint32_t gp = getRegU32(ctx, 28);
            static uint32_t admini = 0u; // the task lives as long as the game
            if (admini == 0u)
                admini = findAdmini(rdram, gp);
            const int seq = admini ? static_cast<int8_t>(rdram[(admini + 8u) & PS2_RAM_MASK]) : -1;
            const int next = admini ? static_cast<int8_t>(rdram[(admini + 9u) & PS2_RAM_MASK]) : -1;
            const bool field = r32(rdram, kFieldGlobal) != 0u, dungeon = r32(rdram, gp - 0x4A88u) != 0u;
            static bool answerStarted = false;
            static bool answerEnding = false;
            if (answerTitle(rdram, gp, answerStarted))
            {
                if (answerStarted && answerEnding && !g_answerStopped.exchange(true))
                {
                    g_bot.start(false, false, true);
                    std::fprintf(stderr, "[answer] complete, returned to title\n");
                }
                else if (answerStarted && !g_answerStopped.load() &&
                         g_answerHelp.exchange(AnswerHelp::ReturnedToTitle) != AnswerHelp::ReturnedToTitle)
                {
                    std::fprintf(stderr, "[bot] HELP The Answer returned to the title before the last story stage\n");
                }
                return;
            }
            if (answerSession())
            {
                const AnswerHelp help = g_answerHelp.load();
                if (help == AnswerHelp::BootTitle || help == AnswerHelp::ReturnedToTitle)
                    g_answerHelp.store(AnswerHelp::None);
            }
            if (answerSession() && !answerStarted && !g_answerStopped.load() && answerScenario(rdram, gp) && seq >= 0)
            {
                answerStarted = true;
                char start[] = "bot 1\n";
                std::fprintf(stderr, "[answer] title route: %s\n", g_answerResume ? "load slot 1" : "new game");
                applyLines(start, rdram, ctx, runtime);
            }
            static int emptyFrames = 0;
            emptyFrames = g_sceneRuns && seq == 0 && next == -1 && !field ? emptyFrames + 1 : 0;
            if (emptyFrames == 20 && !g_bot.answer()) // sequence 0 stays empty: back to the Journey lounge
            {
                g_sceneRuns = false;
                std::fprintf(stderr, "[p3fes-warp] the scene is over\n");
                if (g_timeBefore >= 0)
                    rdram[kDatTime & PS2_RAM_MASK] = static_cast<uint8_t>(g_timeBefore);
                char lounge[] = "field 7,2\n";
                applyLines(lounge, rdram, ctx, runtime);
            }
            // Left a fight through the menu while somebody talked: the picture of the speaker is a task of its own that only the
            // fight takes down when it ends by itself. The fight is gone here and the next place is not there yet.
            static bool fromFight = false;
            fromFight = (seq == static_cast<int>(kSeqBattle) && next >= 0) || (fromFight && seq == -1);
            if (fromFight && seq == -1 && !field)
                removeTasks(rdram, ctx, runtime, "H_CutInPlayer");
            static int shown = -100;
            if (const int now = ((seq * 16 + next) * 2 + field) * 2 + dungeon; now != shown)
            {
                shown = now;
                std::fprintf(stderr, "[p3fes-warp] sequence %d, next %d, field %d, dungeon %d\n", seq, next, field, dungeon);
                if (field && next < 0)
                    ps2xReportGuestHeap(rdram, false);
            }
            useSpotFrame(rdram, getRegU32(ctx, 28), field);
            static bool botStarted = false;
            if (botSession() && !answerSession() && !botStarted) // PS2X_PAD_SCRIPT has pressed cross from the title to the saved game
            {
                static int ready = 0;
                ready = field && next < 0 ? ready + 1 : 0;
                if (ready == 60)
                {
                    botStarted = true;
                    char start[] = "bot 1\nfps 1\n", startAll[] = "bot 4\nfps 1\n";
                    const std::vector<Stop> stops = botAtStops() ? botStops() : std::vector<Stop>{};
                    const int at = botStop();
                    const bool listed = at >= 0 && at < static_cast<int>(stops.size());
                    if (listed)
                    {
                        g_stopUntil = stops[at].until;
                        std::fprintf(stderr, "[bot] place %d of %u until day %d: %s\n", at + 1, static_cast<unsigned>(stops.size()), g_stopUntil, stops[at].name.c_str());
                    }
                    applyLines(listed && stops[at].explore ? startAll : start, rdram, ctx, runtime);
                }
            }
            if (botSession() && !answerSession() && g_bot.running())
            {
                static int logDay = -1000, notice = -1;
                const int day = static_cast<int16_t>(r32(rdram, kDatDay) & 0xFFFFu);
                if (day != logDay && field && next < 0)
                {
                    logDay = day;
                    g_botDay.store(day, std::memory_order_relaxed);
                    std::fprintf(stderr, "[bot] log goes on in the one of day %d\n", day);
#if defined(PLATFORM_VITA)
                    ps2xVitaBotLog(day);
#endif
                    std::fprintf(stderr, "[bot] log of day %d\n", day);
                }
                static uint32_t stuck = 0u;
                stuck = g_bot.stuck() ? stuck + 1u : 0u;
                g_botStuck.store(stuck != 0u, std::memory_order_relaxed);
                g_botTime.store(rdram[kDatTime & PS2_RAM_MASK], std::memory_order_relaxed);
                if (const int now = stuck != 0u ? 1 : 0; now != notice)
                {
                    notice = now;
                    p3fes_test_menu::setNotice(now ? "Story bot is stuck" : "");
                }
                // nothing new for five more minutes, or the same part of the day for an hour
                static bool gaveUp = false;
                if (!gaveUp && g_stopUntil > 0 && day >= g_stopUntil && field && next < 0)
                    gaveUp = !beginStop(botStop() + 1);
                if (!gaveUp && (stuck >= 5u * 60u * 30u || g_bot.slotFrames() >= 60u * 60u * 30u))
                    gaveUp = !botStartAgain(day, stuck ? "stuck" : "goes round in circles");
            }
            if (g_bot.running())
            {
                p3fes_story_bot::State now;
                now.sequence = seq;
                now.next = next;
                now.day = static_cast<int16_t>(r32(rdram, kDatDay) & 0xFFFFu);
                now.time = rdram[kDatTime & PS2_RAM_MASK];
                now.major = g_placeMajor;
                now.minor = g_placeMinor;
                now.field = field;
                now.dungeon = dungeon;
                now.cardWrites = g_ps2CardWrites.load(std::memory_order_relaxed);
                const auto message = p3fes_native_present::messageSeen();
                now.saveMenu = message.save;
                now.date = message.date;
                now.control = field && next < 0 && fieldEventState(rdram, getRegU32(ctx, 28)) == 1u;
                if (g_bot.answer())
                {
                    now.control = now.control && !message.camp && !message.save;
                    now.date = !message.save && !message.camp; // a walkable Answer room can have no date panel
                }
                const std::vector<Spot> spots = field && now.date && next < 0 ? spotsOf(rdram, gp) : std::vector<Spot>{};
                now.spots = static_cast<int>(spots.size());
                // where one can save: the visitors' book of the lounge, the clock in the hall of Tartarus
                const uint32_t book = g_placeMajor == 7 && g_placeMinor == 2 ? 5u : g_placeMajor == 32 && g_placeMinor == 2 ? 4u : 0xFFFFu;
                for (size_t i = 0u; i < spots.size(); ++i)
                    if (!spots[i].person && (spots[i].id & 0x3FFu) == book)
                        now.saveSpot = static_cast<int>(i);
                now.people = static_cast<int>(std::count_if(spots.begin(), spots.end(), [](const Spot &s) { return s.person && !s.shadow; }));
                now.shadows = static_cast<int>(std::count_if(spots.begin(), spots.end(), [](const Spot &s) { return s.shadow; }));
                static uint32_t fighterFrames = 0u;
                now.fight = seq == static_cast<int>(kSeqBattle) || fighterFrames != p3fes_native_frames::fighterFrames();
                fighterFrames = p3fes_native_frames::fighterFrames();
                now.fightSteps = p3fes_native_frames::fighterSteps();
                now.talking = message.open;
                now.talk = message.content;
                now.choice = message.choice;
                if (g_bot.answer())
                {
                    const auto film = p3fes_native_movie::status();
                    now.film = film == p3fes_native_movie::Status::Pending || film == p3fes_native_movie::Status::Playing;
                    answerState(rdram, gp, spots, now);
                    if (now.sequence == 3 && g_answerSceneMajor >= 0)
                        now.major = g_answerSceneMajor, now.minor = g_answerSceneMinor;
                    if (answerSession())
                    {
                        answerEnding = answerEnding || now.stage >= 14 || (now.stage == 13 && getFlag(rdram, 732u));
                        // a floor it had not reached before is progress as well
                        static int highest = 0;
                        if (now.floor > highest && now.floor < 400)
                            highest = now.floor;
                        g_answerRetryKey.store(highest * 0x100000 + now.stage * 32768 + static_cast<int>(now.progress), std::memory_order_relaxed);
                    }
                    if (now.control && g_menuFrames.load(std::memory_order_relaxed) % 30u == 0u && !g_bot.saving())
                        answerLoadout(rdram, ctx, runtime);
                }
                if (g_bot.answer())
                {
                    // Alone and confused by a boss (floor 47) Aigis did not get to attack for eleven minutes. After a minute and a half
                    // every action of the party is a hit on all enemies (84, Megidolaon).
                    static unsigned fightFrames = 0u;
                    fightFrames = now.fight ? fightFrames + 1u : 0u;
                    if (fightFrames > 90u * 30u && !g_bot.paused())
                        g_skills.my = {84u, 0u};
                    else if (fightFrames == 0u && g_skills.my.skill == 84u)
                        g_skills.my = {};
                }
                const p3fes_story_bot::Action todo = g_bot.frame(now);
                if (answerSession())
                {
                    const bool stuck = g_bot.stuck() && !g_bot.paused();
                    g_botStuck.store(stuck, std::memory_order_relaxed);
                    g_answerHelp.store(stuck && !g_bot.saving() ? AnswerHelp::Stalled : AnswerHelp::None);
                }
                if (todo == p3fes_story_bot::Action::OpenSave)
                {
                    uint32_t result = 0u;
                    g_answerDirectSave = callGuest(runtime->lookupFunction(kSaveStartCmd), rdram, ctx, runtime, 0u, 0u, 0u, 0u, result) && result == 1u;
                    if (!g_answerDirectSave)
                        g_bot.checkpoint(false);
                    else
                        std::fprintf(stderr, "[answer] checkpoint stage=%d floor=%d place=%d,%d\n", now.stage, now.floor, now.major, now.minor);
                }
                if (todo == p3fes_story_bot::Action::Saved || todo == p3fes_story_bot::Action::RetrySave)
                {
                    if (g_answerDirectSave)
                    {
                        // The bot issued the start call, so it also owns the script's task slot.
                        w32(rdram, gp - 0x4CF0u, 0u);
                        g_answerDirectSave = false;
                    }
                    if (todo == p3fes_story_bot::Action::Saved)
                    {
                        ps2FlushMemoryCards();
                        g_answerResume = g_answerResume || answerCheckpointOnCard();
                    }
                    const bool saved = todo == p3fes_story_bot::Action::Saved && g_answerResume;
                    std::fprintf(stderr, "[answer] %s stage=%d floor=%d place=%d,%d\n",
                                 saved ? "saved slot 1" : "checkpoint retry", now.stage, now.floor, now.major, now.minor);
                    g_bot.checkpoint(saved);
                }
#if defined(PLATFORM_VITA)
                if (answerSession())
                {
                    const char *kind = now.fight ? "fight" : now.saveMenu ? "save-menu" : message.camp ? "camp-menu" : now.sequence == 7 ? "shop-menu" :
                        now.choice ? "choice-menu" : now.sequence == 3 ? "scene" : now.floor >= 0 ? "floor" : now.field ? "place" : "loading";
                    const std::lock_guard<std::mutex> lock(g_answerPlaceMutex);
                    g_answerPlace = {kind, now.major, now.minor, now.stage, now.floor, now.fight ? g_answerEncounter : -1,
                                     now.sequence == 3 && now.next == -1};
                    g_answerPictureRequested = g_bot.wantsPicture() || g_answerPictureRequested;
                }
#endif
                if (todo == p3fes_story_bot::Action::UseSpot)
                {
                    g_useSpot = g_bot.spot();
                    g_useFrames = 0;
                    g_useLeave = g_bot.leaving();
                }
                if (todo == p3fes_story_bot::Action::GoTo)
                {
                    char go[32];
                    std::snprintf(go, sizeof(go), "field %d,%d\n", g_bot.goal().first, g_bot.goal().second);
                    applyLines(go, rdram, ctx, runtime);
                }
                if (todo == p3fes_story_bot::Action::SkipTime && !g_bot.answer())
                {
                    char skip[] = "skiptime\n";
                    applyLines(skip, rdram, ctx, runtime);
                }
                ps2PadBot(g_useSpot >= 0 ? 0u : g_bot.buttons()); // at a spot only its own press counts
            }
            p3fes_test_menu::GameState state;
            state.fight = seq == static_cast<int>(kSeqBattle);
            state.scene = (field || dungeon) && !state.fight && next < 0;
            state.tartarus = dungeon;
            state.hp = g_cfg.hpSet;
            state.sp = g_cfg.spSet;
            state.foeHp = g_cfg.foeHp;
            state.skin = g_skin;
            state.speedups = g_new;
            state.hd = p3fes_hd_textures::on();
            state.pace = g_pace;
            if (const auto film = p3fes_native_movie::status(); g_testFilm && (film == p3fes_native_movie::Status::Finished || film == p3fes_native_movie::Status::Failed))
            {
                g_testFilm = false;
                p3fes_native_movie::reset();
                p3fes_native_present::setHostPresentationPaused(false);
                std::fprintf(stderr, "[p3fes-warp] film ended, %s\n", film == p3fes_native_movie::Status::Finished ? "good" : "FAILED");
            }
            state.measure = g_ps2Measuring.load(std::memory_order_relaxed);
            state.day = static_cast<int16_t>(r32(rdram, kDatDay) & 0xFFFFu);
            state.time = rdram[kDatTime & PS2_RAM_MASK];
            for (uint32_t slot = 0u; slot < 12u; ++slot)
                state.personas += r32(rdram, kPersonaStock + slot * 0x34u) & 1u;
            if (g_compare.running())
            {
                using namespace std::chrono;
                const auto wall = duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
                const std::string notice = g_compare.frame(gameThreadRan(), static_cast<uint64_t>(wall));
                p3fes_test_menu::setNotice(notice);
                if (notice.empty())
                    startProfile(runtime);
            }
            else if (g_profileFrames > 0 && --g_profileFrames == 0)
            {
                p3fes_native_fnprof::stop(*runtime);
                p3fes_renderware_live::setStageTimes(false);
                p3fes_test_menu::setNotice("");
                std::fprintf(stderr, "[compare] functions done\n");
            }
            std::string lines;
            if (p3fes_test_menu::update(state, lines))
                applyLines(lines.data(), rdram, ctx, runtime);
        }

        // ---- hooks ----------------------------------------------------------------------------------------

        void changeSeqHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (getRegU32(ctx, 4) == 3u && getRegU32(ctx, 5) != 0u) // a story scene: words 3 and 4
            {
                g_placeMajor = static_cast<int>(r32(rdram, getRegU32(ctx, 5) + 12u));
                g_placeMinor = static_cast<int>(r32(rdram, getRegU32(ctx, 5) + 16u));
                g_answerSceneMajor = g_placeMajor;
                g_answerSceneMinor = g_placeMinor;
            }
            if (g_cfg.log)
            {
                const uint32_t seq = getRegU32(ctx, 4);
                const uint32_t params = getRegU32(ctx, 5);
                const uint32_t size = getRegU32(ctx, 6);
                std::fprintf(stderr, "[p3fes-warp] game adminiChangeSeq(seq=%d params=%08X size=0x%X push=%u) ra=%08X",
                             static_cast<int32_t>(seq), params, size, getRegU32(ctx, 7), getRegU32(ctx, 31));
                if (params && size && size <= 0x80u)
                {
                    std::fprintf(stderr, " words:");
                    for (uint32_t i = 0u; i + 4u <= size; i += 4u)
                        std::fprintf(stderr, " %08X", r32(rdram, params + i));
                }
                std::fprintf(stderr, "\n");
            }
            g_changeOriginal(rdram, ctx, runtime);
        }

        void encounterHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_bot.running() && g_bot.answer() && ctx->pc == 0x002FF3E0u)
            {
                g_answerEncounter = static_cast<int>(getRegU32(ctx, 4) & 0xFFFFu);
                answerLoadout(rdram, ctx, runtime);
            }
            g_encounterOriginal(rdram, ctx, runtime);
        }

        void fieldCreateHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if ((getRegU32(ctx, 5) & 0xFFFFu) != 0u)
            {
                g_placeMajor = static_cast<int>(getRegU32(ctx, 5) & 0xFFFFu);
                g_placeMinor = static_cast<int>(getRegU32(ctx, 6) & 0xFFFFu);
            }
            if (g_cfg.log)
                std::fprintf(stderr,
                             "[p3fes-warp] field create: major=%u minor=%u a3=%u t0=%d t1=%d ra=%08X\n",
                             getRegU32(ctx, 5) & 0xFFFFu, getRegU32(ctx, 6) & 0xFFFFu, getRegU32(ctx, 7) & 0xFFFFu,
                             static_cast<int16_t>(getRegU32(ctx, 8)), static_cast<int16_t>(getRegU32(ctx, 9)),
                             getRegU32(ctx, 31));
            g_fieldCreateOriginal(rdram, ctx, runtime);
        }

        void addHpHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t unit = getRegU32(ctx, 4);
            // The Answer's bot only attacks with the weapon, and there are enemies it heals: with them the fight never ended.
            if (g_bot.running() && g_bot.answer() && ctx->pc == kDatCalcAddHp && static_cast<int32_t>(getRegU32(ctx, 5)) > 0 && (r32(rdram, unit) & 4u) != 0u)
                SET_GPR_S32(ctx, 5, -1);
            if (g_bot.running() && ctx->pc == kDatCalcAddHp && static_cast<int32_t>(getRegU32(ctx, 5)) < 0 && (r32(rdram, unit) & 4u) != 0u)
            {
                // Half of what is left and a little more. Never all at once: fights of the story wait for things that happen
                // while an enemy lives (May 9, the first one on the train, stood still after a first hit that killed).
                const int32_t left = static_cast<int32_t>(r32(rdram, unit + 8u) & 0xFFFFu), hit = static_cast<int32_t>(getRegU32(ctx, 5));
                SET_GPR_S32(ctx, 5, std::min(hit, -(left / 2 + 15)));
            }
            // Flag 4 at unit+0 is the one datCalcSetHp checks before it lets HP pass 999: an enemy.
            if (g_cfg.foeHp && ctx->pc == kDatCalcAddHp && static_cast<int32_t>(getRegU32(ctx, 5)) < 0 &&
                (r32(rdram, unit) & 4u) != 0u)
            {
                static bool logged = false;
                if (!logged)
                    std::fprintf(stderr, "[p3fes-warp] foehp: unit %08X keeps %u hp, damage %d left out\n", unit,
                                 r32(rdram, unit + 8u) & 0xFFFFu, -static_cast<int32_t>(getRegU32(ctx, 5)));
                logged = true;
                SET_GPR_U32(ctx, 5, 0u);
            }
            g_addHpOriginal(rdram, ctx, runtime);
        }

        void readyHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kActionReady && (g_skills.foe.skill != 0u || g_skills.my.skill != 0u || g_skills.foeTurn))
                p3fes_debug_skills::ready(
                    g_skills, rdram, getRegU32(ctx, 28), getRegU32(ctx, 4),
                    [&](uint32_t action, uint32_t skill, uint32_t &scope) {
                        return callGuest(runtime->lookupFunction(kSkillCandidates), rdram, ctx, runtime, action,
                                         action + 0x88u, skill, 0u, scope);
                    });
            if (g_bot.running() && g_bot.answer() && ctx->pc == kActionReady)
            {
                // Spells that kill at once end the game whatever HP Aigis has, and charmed or confused she never gets to attack: the
                // bot's enemies cast a little fire instead, on one (1) or on all (4).
                namespace skills = p3fes_debug_skills;
                const uint32_t action = getRegU32(ctx, 4), unit = skills::unitOf(rdram, action), skill = skills::get16(rdram, action + 0x6Eu);
                if (unit != 0u && skills::isEnemy(rdram, unit) && skills::get16(rdram, action + 0x6Cu) == skills::kCommandSkill && skill >= 45u && skill <= 65u)
                {
                    const bool one = skill == 45u || skill == 47u || skill == 51u || skill == 53u || skill == 57u || skill == 59u || skill == 61u || skill == 63u;
                    skills::put16(rdram, action + 0x6Eu, one ? 1u : 4u);
                }
            }
            g_readyOriginal(rdram, ctx, runtime);
        }

        void paraHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_paraArmed && getRegU32(ctx, 4) == 0u)
            {
                setReturnU32(ctx, g_paraValue);
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            g_paraOriginal(rdram, ctx, runtime);
        }

        void updateHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            // A resumed (previously suspended) call re-enters at an internal label: just continue it.
            const uint32_t pc = ctx->pc;
            const bool fresh = !(pc > kKwlnUpdate && pc < kKwlnUpdateEnd);
            if (fresh)
            {
                using Clock = std::chrono::steady_clock;
                const Clock::time_point now = Clock::now();
                if (answerSession() && !g_fieldSeen)
                {
                    readLiveRequests(rdram, ctx, runtime);
                    menuFrame(rdram, ctx, runtime);
                }
                if (!g_fieldSeen)
                {
                    if (r32(rdram, kFieldGlobal) != 0u)
                    {
                        g_fieldSeen = true;
                        g_fieldSeenAt = now;
                        std::fprintf(stderr, "[p3fes-warp] first frame with a live field (warp timers start) gp=%08X field task=%08X\n",
                                     getRegU32(ctx, 28), r32(rdram, kFieldGlobal));
                    }
                }
                else
                {
                    const double t = std::chrono::duration<double>(now - g_fieldSeenAt).count();
                    if ((!g_cfg.logFlags.empty() || g_cfg.logTasks) && t >= g_flagLogNext)
                    {
                        g_flagLogNext = t + 2.0;
                        if (g_cfg.logTasks)
                            logTasks(rdram, getRegU32(ctx, 28), t);
                        if (!g_cfg.logFlags.empty())
                        std::fprintf(stderr, "[p3fes-warp] t=%.1f flags:", t);
                        for (uint32_t f : g_cfg.logFlags)
                            std::fprintf(stderr, " %X=%u", f, getFlag(rdram, f) ? 1u : 0u);
                        if (!g_cfg.logFlags.empty())
                            std::fprintf(stderr, "\n");
                    }
                    if (!g_cfg.setFlags.empty() && !g_flagsDone && t >= g_cfg.at)
                    {
                        g_flagsDone = true;
                        for (const auto &fv : g_cfg.setFlags)
                        {
                            uint32_t v0 = 0u;
                            const bool before = getFlag(rdram, fv.first);
                            const bool ok = callGuest(runtime->lookupFunction(kDatSetFlag), rdram, ctx, runtime, fv.first, fv.second, 0u, 0u, v0);
                            std::fprintf(stderr, "[p3fes-warp] datSetFlag(0x%X,%u): %u -> %u %s\n", fv.first, fv.second, before,
                                         getFlag(rdram, fv.first), ok ? "ok" : "DID NOT RETURN (unwound)");
                        }
                    }
                    if (g_cfg.menu && getFlag(rdram, kFlagNoCamp))
                    {
                        // keep the command menu available: the field-event task (0x1C8AE4) refuses TRIANGLE while it is set
                        uint32_t v0 = 0u;
                        callGuest(runtime->lookupFunction(kDatSetFlag), rdram, ctx, runtime, kFlagNoCamp, 0u, 0u, 0u, v0);
                        std::fprintf(stderr, "[p3fes-warp] menu: cleared flag 0x%X (command menu was blocked)\n", kFlagNoCamp);
                    }
                    if (g_saveDone && g_saveRuns < g_cfg.save)
                    {
                        // another save UI after the previous one ended (P3FES_WARP_SAVE=n)
                        g_saveDone = g_saveStarted = false;
                        g_saveWaitFrames = 0u;
                        g_saveNextAt = t + 4.0;
                    }
                    if (g_cfg.save && g_saveRuns < g_cfg.save && !g_saveStarted && t >= std::max(g_cfg.at, g_saveNextAt))
                    {
                        g_saveStarted = true;
                        ++g_saveRuns;
                        g_saveStartedAt = t;
                        uint32_t v0 = 0u;
                        const bool ok = callGuest(runtime->lookupFunction(kSaveStartCmd), rdram, ctx, runtime, 0u, 0u, 0u, 0u, v0);
                        std::fprintf(stderr, "[p3fes-warp] save #%u: script command 0x%X (start save UI) %s v0=%u\n", g_saveRuns, kSaveStartCmd,
                                     ok ? "issued" : "DID NOT RETURN (unwound)", v0);
                    }
                    else if (g_saveStarted && !g_saveDone && (++g_saveWaitFrames % 10u) == 0u)
                    {
                        uint32_t v0 = 0u;
                        const uint32_t saveTask = r32(rdram, getRegU32(ctx, 28) - 0x4CF0u);
                        if (g_cfg.log && (g_saveWaitFrames % 100u) == 0u)
                            std::fprintf(stderr, "[p3fes-warp] save: task=%08X state=%u\n", saveTask,
                                         saveTask ? r32(rdram, saveTask + 0x1Cu) & 0xFu : 99u);
                        // The task is torn down by the save UI itself (state 0, not 3): treat that as the end as well and
                        // clear the script's slot (gp-0x4CF0) the way the wait command does.
                        const bool torn = saveTask != 0u && (r32(rdram, saveTask + 0x1Cu) & 0xFu) == 0u;
                        if (torn)
                            w32(rdram, getRegU32(ctx, 28) - 0x4CF0u, 0u);
                        if (torn || (callGuest(runtime->lookupFunction(kSaveWaitCmd), rdram, ctx, runtime, 0u, 0u, 0u, 0u, v0) && v0 == 1u))
                        {
                            g_saveDone = true;
                            std::fprintf(stderr, "[p3fes-warp] save: save UI task ended after %.1fs\n",
                                         t - g_saveStartedAt);
                        }
                    }
                    if (g_cfg.hpSet && t >= g_cfg.at)
                    {
                        // keep the protagonist's current HP (u16 at unit+8) at the requested value through the game's own
                        // setter (datCalcSetHp); only written when it differs, so the HUD sees a stable value
                        const uint32_t cur = r32(rdram, kProtagonistUnit + 8u) & 0xFFFFu;
                        if (cur != g_cfg.hp)
                        {
                            uint32_t v0 = 0u;
                            const bool ok = callGuest(runtime->lookupFunction(kDatCalcSetHp), rdram, ctx, runtime, kProtagonistUnit, g_cfg.hp, 0u, 0u, v0);
                            if (!g_hpLogged)
                            {
                                g_hpLogged = true;
                                uint32_t maxHp = 0u;
                                callGuest(runtime->lookupFunction(kDatCalcGetMaxHp), rdram, ctx, runtime, kProtagonistUnit, 0u, 0u, 0u, maxHp);
                                std::fprintf(stderr, "[p3fes-warp] t=%.1f hp: datCalcSetHp(protagonist, %u) %s, was %u, now %u / max %u\n", t, g_cfg.hp,
                                             ok ? "ok" : "DID NOT RETURN (unwound)", cur, r32(rdram, kProtagonistUnit + 8u) & 0xFFFFu, maxHp & 0xFFFFu);
                            }
                        }
                    }
                    if (g_cfg.spSet && t >= g_cfg.at && r32(rdram, kProtagonistUnit + 8u) >> 16u != g_cfg.sp)
                    {
                        uint32_t v0 = 0u;
                        callGuest(runtime->lookupFunction(kDatCalcSetSp), rdram, ctx, runtime, kProtagonistUnit, g_cfg.sp, 0u, 0u, v0);
                    }
                    if (g_cfg.party && t >= g_cfg.at)
                        for (uint32_t slot = 0u; slot < 3u; ++slot)
                        {
                            const uint32_t id = r16(rdram, kPartyIds + 2u * slot);
                            if (id < 2u || id > 10u)
                                continue;
                            const uint32_t unit = partyUnit(id);
                            uint32_t v0 = 0u;
                            if (g_cfg.hpSet && r16(rdram, unit + 8u) != g_cfg.hp)
                                callGuest(runtime->lookupFunction(kDatCalcSetHp), rdram, ctx, runtime, unit, g_cfg.hp, 0u, 0u, v0);
                            if (g_cfg.spSet && r16(rdram, unit + 10u) != g_cfg.sp)
                                callGuest(runtime->lookupFunction(kDatCalcSetSp), rdram, ctx, runtime, unit, g_cfg.sp, 0u, 0u, v0);
                        }
                    if (g_cfg.live)
                        p3fes_debug_skills::frame(
                            g_skills, rdram, getRegU32(ctx, 28),
                            std::chrono::duration<double, std::milli>(now.time_since_epoch()).count());
                    if (g_cfg.files || botSession())
                        readLiveRequests(rdram, ctx, runtime);
                    if (g_cfg.live)
                        menuFrame(rdram, ctx, runtime);
                    const bool anyPre = g_cfg.field || g_cfg.tartarus || g_cfg.raw;
                    if (g_cfg.field && !g_fieldDone && t >= g_cfg.at)
                    {
                        g_fieldDone = true;
                        warpField(rdram, ctx, runtime);
                    }
                    else if (g_cfg.tartarus && !g_tartarusDone && t >= g_cfg.at)
                    {
                        g_tartarusDone = true;
                        changeSeq(rdram, ctx, runtime, kSeqDungeon, g_cfg.tartarusWords, 8u, "tartarus");
                    }
                    else if (g_cfg.raw && !g_rawDone && t >= g_cfg.at)
                    {
                        g_rawDone = true;
                        changeSeq(rdram, ctx, runtime, g_cfg.rawSeq, g_cfg.rawWords.data(),
                                  static_cast<uint32_t>(g_cfg.rawWords.size()) * 4u, "raw");
                    }
                    const double battleAt = g_cfg.battleAt >= 0.0 ? g_cfg.battleAt : (anyPre ? g_cfg.at + 25.0 : g_cfg.at);
                    if (g_cfg.battle && !g_battleDone && t >= battleAt)
                    {
                        g_battleDone = true;
                        if (g_cfg.log)
                        {
                            // encounter table: pointer at gp-0x4848, 0x1C bytes per entry (btlScrCmd_CALL_BATTLE)
                            const uint32_t table = r32(rdram, getRegU32(ctx, 28) - 0x4848u);
                            std::fprintf(stderr, "[p3fes-warp] encounter table at %08X\n", table);
                            for (uint32_t id = 0u; table != 0u && id < g_cfg.dumpEncounters; ++id)
                            {
                                std::fprintf(stderr, "[p3fes-warp] enc %3u:", id);
                                for (uint32_t i = 0u; i < 0x1Cu; i += 4u)
                                    std::fprintf(stderr, " %08X", r32(rdram, table + id * 0x1Cu + i));
                                std::fprintf(stderr, "\n");
                            }
                        }
                        g_paraArmed = true;
                        g_paraValue = g_cfg.encounter;
                        uint32_t v0 = 0u;
                        const bool ok = callGuest(runtime->lookupFunction(kCallBattleCmd), rdram, ctx, runtime, 0u, 0u, 0u, 0u, v0);
                        g_paraArmed = false;
                        std::fprintf(stderr, "[p3fes-warp] battle encounter %u: btlScrCmd_CALL_BATTLE %s\n", g_cfg.encounter,
                                     ok ? "issued" : "DID NOT RETURN (unwound)");
                    }
                }
            }
            g_updateOriginal(rdram, ctx, runtime);
        }

        bool installOne(PS2Runtime &runtime, uint32_t address, GuestFunction hook, GuestFunction &original)
        {
            if (!runtime.hasFunction(address))
                return false;
            GuestFunction current = runtime.lookupFunction(address);
            if (!current || current == hook)
                return false;
            original = current;
            return runtime.replaceFunction(address, hook);
        }

        double readSeconds(const char *name, double fallback)
        {
            const char *v = std::getenv(name);
            if (!v || !*v)
                return fallback;
            return std::strtod(v, nullptr);
        }
    }

#if defined(PLATFORM_VITA)
    void answerPicturePresented()
    {
        if (answerSession())
            g_answerPictures.fetch_add(1u, std::memory_order_relaxed);
    }
#endif

    bool install(PS2Runtime &runtime)
    {
        g_cfg = Config{};
        std::vector<uint32_t> list;
        if (const char *v = std::getenv("P3FES_WARP_LOG"); v && *v && *v != '0')
            g_cfg.log = true;
        if (const char *v = std::getenv("P3FES_WARP_LIVE"); v && *v == '1')
            g_cfg.files = true;
        if (const char *v = std::getenv("P3FES_TEST_MENU"); g_cfg.files || !v || *v != '0') // the test menu can be allowed at any time
            g_cfg.live = true;
        if (const char *v = std::getenv("P3FES_WARP"); v && *v)
        {
            if (parseList(v, list) && list.size() >= 2u && list.size() <= 5u)
            {
                g_cfg.field = true;
                for (size_t i = 0u; i < list.size(); ++i)
                    g_cfg.fieldWords[i] = list[i];
            }
            else
                std::fprintf(stderr, "[p3fes-warp] ignoring P3FES_WARP='%s' (want major,minor[,entry[,w3[,w4]]])\n", v);
        }
        if (const char *v = std::getenv("P3FES_WARP_TARTARUS"); v && *v)
        {
            if (parseList(v, list) && list.size() <= 2u)
            {
                g_cfg.tartarus = true;
                g_cfg.tartarusWords[0] = list[0];
                g_cfg.tartarusWords[1] = list.size() > 1u ? list[1] : 0u;
            }
            else
                std::fprintf(stderr, "[p3fes-warp] ignoring P3FES_WARP_TARTARUS='%s' (want floor[,arg])\n", v);
        }
        if (const char *v = std::getenv("P3FES_WARP_BATTLE"); v && *v)
        {
            if (parseList(v, list) && list.size() == 1u)
            {
                g_cfg.battle = true;
                g_cfg.encounter = list[0];
            }
            else
                std::fprintf(stderr, "[p3fes-warp] ignoring P3FES_WARP_BATTLE='%s' (want encounter id)\n", v);
        }
        if (const char *v = std::getenv("P3FES_WARP_SEQ"); v && *v)
        {
            if (parseList(v, list) && list.size() >= 2u && list.size() <= 16u)
            {
                g_cfg.raw = true;
                g_cfg.rawSeq = list[0];
                g_cfg.rawWords.assign(list.begin() + 1, list.end());
            }
            else
                std::fprintf(stderr, "[p3fes-warp] ignoring P3FES_WARP_SEQ='%s' (want seq,word[,word...])\n", v);
        }
        if (const char *v = std::getenv("P3FES_WARP_FLAGS"); v && *v)
        {
            if (!parseFlagList(v, g_cfg.setFlags))
                std::fprintf(stderr, "[p3fes-warp] ignoring P3FES_WARP_FLAGS='%s' (want flag[=value],...)\n", v);
        }
        if (const char *v = std::getenv("P3FES_WARP_FLAGLOG"); v && *v)
        {
            std::vector<std::pair<uint32_t, uint32_t>> tmp;
            if (parseFlagList(v, tmp))
                for (const auto &fv : tmp)
                    g_cfg.logFlags.push_back(fv.first);
        }
        if (const char *v = std::getenv("P3FES_WARP_TASKS"); v && *v && *v != '0')
            g_cfg.logTasks = true;
        if (const char *v = std::getenv("P3FES_WARP_MENU"); v && *v && *v != '0')
            g_cfg.menu = true;
        if (const char *v = std::getenv("P3FES_WARP_SAVE"); v && *v)
            g_cfg.save = static_cast<uint32_t>(std::strtoul(v, nullptr, 0));
        if (const char *v = std::getenv("P3FES_WARP_HP"); v && *v)
        {
            char *end = nullptr;
            const unsigned long n = std::strtoul(v, &end, 0);
            if (end != v && n >= 1ul && n <= 999ul)
            {
                g_cfg.hpSet = true;
                g_cfg.hp = static_cast<uint32_t>(n);
            }
            else
                std::fprintf(stderr, "[p3fes-warp] ignoring P3FES_WARP_HP='%s' (want 1..999)\n", v);
        }
        g_cfg.at = readSeconds("P3FES_WARP_AT", 5.0);
        g_cfg.battleAt = readSeconds("P3FES_WARP_BATTLE_AT", -1.0);
        g_cfg.dumpEncounters = static_cast<uint32_t>(readSeconds("P3FES_WARP_DUMP_ENC", 0.0));
        if (answerSession())
        {
            g_cfg.field = g_cfg.tartarus = g_cfg.battle = g_cfg.raw = g_cfg.menu = g_cfg.foeHp = false;
            g_cfg.save = 0u;
            g_cfg.setFlags.clear();
        }

        const bool wanted = g_cfg.live || g_cfg.log || !g_cfg.setFlags.empty() || !g_cfg.logFlags.empty() || g_cfg.logTasks || g_cfg.menu || g_cfg.save != 0u || g_cfg.hpSet || g_cfg.field || g_cfg.tartarus || g_cfg.battle || g_cfg.raw;
        if (!wanted)
            return false;

        g_hpLogged = false; g_flagsDone = false; g_flagLogNext = 0.0; g_saveStarted = g_saveDone = false; g_saveWaitFrames = 0u; g_saveRuns = 0u; g_saveNextAt = 0.0;
        g_fieldSeen = g_fieldDone = g_tartarusDone = g_rawDone = g_battleDone = g_paraArmed = false;
        const bool change = installOne(runtime, kAdminiChangeSeq, &changeSeqHook, g_changeOriginal);
        const bool para = installOne(runtime, kScrGetIntPara, &paraHook, g_paraOriginal);
        const bool update = installOne(runtime, kKwlnUpdate, &updateHook, g_updateOriginal);
        if (answerSession())
        {
            g_answerResume = answerCheckpointOnCard();
            installOne(runtime, 0x002FF3E0u, &encounterHook, g_encounterOriginal);
        }
        if (g_cfg.live)
        {
            installOne(runtime, kDatCalcAddHp, &addHpHook, g_addHpOriginal);
            g_skills = p3fes_debug_skills::State{};
            installOne(runtime, kActionReady, &readyHook, g_readyOriginal);
            if (const char *v = std::getenv("P3FES_TEST_MENU"); !v || *v != '0')
                {
#if defined(PLATFORM_VITA)
                    p3fes_test_menu::readLists("ux0:data/p3fes/");
#else
                    p3fes_test_menu::readLists("");
#endif
                    p3fes_test_menu::enable();
                }
        }
        const bool create = g_cfg.log && installOne(runtime, kFieldCreate, &fieldCreateHook, g_fieldCreateOriginal);
        std::fprintf(stderr,
                     "[p3fes-warp] installed change=%u para=%u update=%u fieldlog=%u | field=%u(F%u_%u e=%u) tartarus=%u(floor %u) "
                     "battle=%u(enc %u) raw=%u at=%.1fs\n",
                     change, para, update, create, g_cfg.field, g_cfg.fieldWords[0], g_cfg.fieldWords[1], g_cfg.fieldWords[2],
                     g_cfg.tartarus, g_cfg.tartarusWords[0], g_cfg.battle, g_cfg.encounter, g_cfg.raw, g_cfg.at);
        return change && update;
    }
}

// Scene-system facts used above (all from the recompiled MIPS in ps2xRuntime/src/runner):
//  * The sequence manager ("admini") task owns the current/next sequence ids: task data +8 = current id (s8),
//    +9 = requested id (s8, -1 = none), +0x1C = malloc'd copy of the request parameters (adminiChangeSeq copies
//    `size` bytes from a1). adminiChangeSeq(id, params, size, push) at 0x27C080 only records the request; the next
//    adminiUpdateTask (0x27C3B0) runs the old sequence's Exit, waits for its Check, then the new sequence's Call.
//  * Function table at 0x68F020, 12 bytes per id {call, exit, check}: 1 test, 2 field (0x1B77B0/0x1B7850/0x1B78A0),
//    3 field-with-event (0x1B7900), 4 0x4241E0.., 5 dungeon (0x1B7A50/0x1B7A90/0x1B7AC0), 6 battle (0x27CA70),
//    7 0x27CB10 (fcl shop, 0x3E0780).
//  * Field params (0x1C bytes): u16 major, u16 minor, u16 entry, s16, s16 -> k_field_001ba5f0 (creates the field
//    task, global at 0x869F60 word 0).
//  * Dungeon params (8 bytes): u32 floor, u32 mode -> K_FldDungeon_CreateTask (task pointer at gp-0x4A88).
