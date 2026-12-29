#pragma once

#include <cstdint>
#include <map>
#include <utility>
#include <vector>
#include <string>
#include <string_view>

// Plays the story by itself, for tests (live request `bot 1`): presses cross while something talks or runs, wins every fight,
// and has the calendar go on to the next part of the day when the player is free. It decides from the state of the game, not
// from the picture. It says what it does and where it is stuck in the log ("[bot] ..."); the runner outside
// (work/sweep/storybot.py) keeps the reports, the pictures and the restarts.
namespace p3fes_story_bot
{
enum class SpotRole : uint8_t { Other, Shadow, Save, Forward, Return, Warp, Ignore };
enum Button : uint32_t { kCross = 1u, kDown = 2u, kLeft = 4u, kCircle = 8u, kUp = 16u, kRight = 32u, kTriangle = 64u, kSquare = 128u, kStart = 256u };

uint32_t answerTitleButton(unsigned state, unsigned cursor, bool resume);
SpotRole answerHitRole(int major, int floor, unsigned procedure, unsigned door);
SpotRole answerScriptRole(std::string_view name);
bool answerSaveEntry(const uint8_t *page);

struct State
{
    int sequence = -1, next = -1; // sequence manager: 2 field, 3 story scene, 5 Tartarus, 6 fight, 7 shop, 0 calendar
    int day = 0, time = 0;        // days since April 5, part of the day
    int major = -1, minor = -1;   // place, or scene in a story scene
    bool field = false, dungeon = false;
    bool control = false;         // the player can walk (the field's event task is in state 1, no script runs)
    bool date = false;            // the date panel is on screen: neither a save screen nor another full one
    bool talking = false;         // a message box was drawn in the last frames
    uint32_t talk = 0u;           // changes when the message does
    uint32_t choice = 0u;         // answers are open: the same number for the same question, 0: none
    bool fight = false;           // fighters stand there (Tartarus keeps its own sequence number during its fights)
    uint32_t fightSteps = 0u;     // changes while somebody walks in the fight
    uint32_t cardWrites = 0u;     // how often the game has written to the memory card
    int shadows = 0;              // the first of the spots are Shadows (Tartarus)
    int saveSpot = -1;            // the one of them where one can save, -1: none
    int spots = 0;                // doors, things and people the player can use here
    int people = 0;               // the last of them are people
    int stage = -1, floor = -1;
    bool fixedFloor = false, saveMenu = false, saveReady = false, spotActive = false, film = false;
    uint32_t progress = 0u;
    std::vector<SpotRole> roles;
    std::vector<uint32_t> ids;    // of the units, in the same order: the kind above bit 10 (13: an area of the floor). Places in the list move.
};
enum class Action : uint8_t { None, SkipTime, UseSpot, GoTo, OpenSave, Saved, RetrySave };

class Bot
{
public:
    void start(bool on, bool explore = false, bool answer = false);
    bool running() const { return m_on; }
    bool paused() const { return m_paused; }
    bool answer() const { return m_answerMode; }
    bool saving() const { return m_saving != 0u; }
    void checkpoint(bool success);
    uint32_t buttons() const { return m_buttons; } // what it holds now
    bool help(const char *keys);     // "down,down,cross": somebody helps; it presses these first and then goes on by itself
    void pause(bool on);             // hands off, but it forgets nothing
    bool wantsPicture();             // once when it is stuck
    bool stuck() const { return m_stuck; }
    uint32_t slotFrames() const { return m_slotFrames; } // in this part of the day
    int savedDay() const { return m_savedDay; }
    int spot() const { return m_spot; } // for UseSpot
    bool leaving() const { return m_leaving; }
    std::pair<int, int> goal() const { return m_goal; }
    Action frame(const State &state); // once per game frame (30 per second)

private:
    bool m_on = false, m_picture = false, m_stuck = false;
    State m_last;
    uint32_t m_answerFrame = 0u, m_answer = 1u;
    uint32_t m_buttons = 0u;
    std::vector<uint32_t> m_keys; // still to press, the next one last
    uint32_t m_keyFrame = 0u;
    bool m_paused = false;
    Action explore(const State &s);
    bool m_explore = false;
    bool m_answerMode = false;
    bool m_checkpointDue = true, m_saveMenuSeen = false;
    uint32_t m_lastSave = 0u;
    unsigned m_saveAttempts = 0u;
    uint32_t m_saveClosed = 0u; // frames since the save screen closed and he cannot walk yet
    std::map<uint32_t, unsigned> m_tries; // The Answer, in this place: how often it has used what
    int m_triesPlace = -1;
    uint32_t m_tried0 = 0xFFFFFFFFu;      // the last one
    uint32_t m_leaveFrame = 0u, m_sinceUse = 0u; // of the question of the way out, and since it used something
    uint32_t m_lastFightSteps = 0u;
    uint32_t m_fightStill = 0u; // nobody has moved in the fight for so long, whatever is said
    unsigned m_floorFights = 0u, m_floorThings = 0u;
    unsigned m_refused = 0u; // questions of the way out answered with "No" on this floor
    Action answerField(const State &s, bool free);
    Action answerSave(const State &s);
    std::pair<int, int> m_goal{7, 2};
    std::map<int, int> m_tried; // by month and place: how many of its spots
    uint32_t m_walks = 0u;      // places in this part of the day
    uint32_t m_uses = 0u;
    uint32_t choose(const State &s); // the buttons while answers are open
    struct Question { uint32_t choice; uint32_t answer; };
    std::vector<Question> m_questions; // of this talk, in the order they came
    std::vector<uint32_t> m_asked;     // since the last other set of answers
    uint32_t m_choice = 0u, m_choiceFrame = 0u, m_answers = 3u;
    uint32_t m_saving = 0u; // frames since it went to the desk in the lounge, 0: not saving
    int m_savedDay = -1000, m_savedHall = -1000;
    uint32_t m_cardStart = 0u, m_cardLast = 0u, m_cardQuiet = 0u, m_back = 0u, m_noControl = 0u;
    int m_spot = 0, m_shadowTries = 0;
    bool m_leaving = false;
    uint32_t m_sinceSpot = 0u;
    std::map<int, int> m_nextSpot; // by place: where it goes on trying
    uint32_t m_frames = 0u, m_slotFrames = 0u, m_sinceChange = 0u, m_idle = 0u, m_sinceDay = 0u, m_samePlace = 0u, m_sameTalk = 0u, m_skips = 0u;
};
}
