#include "p3fes_story_bot.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>

namespace p3fes_story_bot
{
namespace
{
constexpr uint32_t kSecond = 30u;
constexpr uint32_t kFree = 4u * kSecond;        // nobody talks and nothing starts for so long: the player is free
constexpr uint32_t kStuck = 60u * kSecond;      // nothing at all has changed
constexpr uint32_t kSlot = 25u * 60u * kSecond; // or the same part of the day for so long: it goes round in circles

const char *nameOf(int sequence)
{
    switch (sequence)
    {
    case 0: return "calendar";
    case 2: return "field";
    case 3: return "scene";
    case 5: return "tartarus";
    case 6: return "fight";
    case 7: return "shop";
    default: return "other";
    }
}
}

uint32_t answerTitleButton(unsigned state, unsigned cursor, bool resume)
{
    if (state == 8u) // Press Start, before the campaign selector
        return kStart;
    if (state == 11u && resume) // the title's Load UI, with the dedicated card's first slot selected
        return kCross;
    if (state != 9u && state != 17u)
        return 0u;
    const unsigned target = state == 17u || !resume ? 1u : 0u;
    return cursor == target ? kCross : cursor < target ? kDown : kUp;
}

SpotRole answerHitRole(int major, int floor, unsigned procedure, unsigned door)
{
    if (major == 7 && procedure == 75u)
        return SpotRole::Save;
    if (major == 39 && floor < 0)
    {
        // The hub script pairs each entry procedure with zero or more return-to-checkpoint procedures.
        constexpr unsigned entries[] = {6u, 8u, 10u, 13u, 16u, 19u, 22u, 25u};
        if (procedure == 5u)
            return SpotRole::Return;
        if (procedure >= 6u && procedure <= 24u)
            return procedure == entries[std::min(door, 7u)] ? SpotRole::Forward : SpotRole::Ignore;
        if (procedure == 26u) // out of the place behind the eighth door; its way on is 27
            return SpotRole::Return;
        if (procedure == 25u || procedure == 27u || procedure == 28u)
            return door == 7u ? SpotRole::Forward : SpotRole::Ignore;
        if (procedure == 29u)
            return SpotRole::Ignore; // developer flag menu
    }
    // The fixed floors, by the procedures of their scripts (F041_050 to F046_050, F071 to F075): the names are not found with
    // every translation.
    if (major >= 41 && major <= 46 && floor < 0)
        return procedure == 7u ? SpotRole::Forward : procedure == 6u ? SpotRole::Return : SpotRole::Other;
    if (major >= 71 && major <= 75)
    {
        static constexpr struct { uint32_t forward, back, warp; } kFloors[] = {
            {1u << 7 | 1u << 8 | 1u << 13 | 1u << 14 | 1u << 19, 1u << 9 | 1u << 15 | 1u << 20, 1u << 12 | 1u << 16 | 1u << 21},
            {1u << 6 | 1u << 7 | 1u << 12, 1u << 8 | 1u << 13, 1u << 11 | 1u << 16},
            {1u << 7 | 1u << 8 | 1u << 13 | 1u << 18, 1u << 9 | 1u << 14 | 1u << 19, 1u << 12 | 1u << 17 | 1u << 22},
            {1u << 6 | 1u << 7 | 1u << 12, 1u << 8 | 1u << 13, 1u << 11 | 1u << 16},
            {1u << 6 | 1u << 7 | 1u << 12 | 1u << 17, 1u << 8 | 1u << 13, 1u << 11 | 1u << 16}};
        const auto &f = kFloors[major - 71];
        const uint32_t bit = procedure < 32u ? 1u << procedure : 0u;
        return f.forward & bit ? SpotRole::Forward : f.back & bit ? SpotRole::Return : f.warp & bit ? SpotRole::Warp : SpotRole::Other;
    }
    if (major == 5 && procedure == 21u) // the mall: the golden door is the story's way
        return SpotRole::Forward;
    if (floor >= 2 && floor < 400)
    {
        if (procedure == 0u)
            return SpotRole::Forward;
        if (procedure == 1u)
            return SpotRole::Return;
    }
    return SpotRole::Other;
}

SpotRole answerScriptRole(std::string_view name)
{
    if (name == "save_point")
        return SpotRole::Save;
    if (name == "dng_upstair" || name.starts_with("fix_downstair") || name.starts_with("end_keyfreephase"))
        return SpotRole::Forward;
    if (name == "dng_escape" || name.starts_with("fix_escape") || name.starts_with("return_to_"))
        return SpotRole::Return;
    if (name.starts_with("fix_warp")) // a door back to the hub. On some floors the stairs only open after it was used once
        return SpotRole::Warp;
    if (name.starts_with("debug"))
        return SpotRole::Ignore;
    return SpotRole::Other;
}

bool answerSaveEntry(const uint8_t *page)
{
    // This is a nonempty, live file entry on the bot's 528-byte-page PS2 card.
    constexpr char prefix[] = "BASLUS-21621SaveG";
    const auto *name = page + 0x40u;
    return (page[0] & 0x10u) && (page[1] & 0x80u) && (page[4] || page[5] || page[6] || page[7]) &&
           std::memcmp(name, prefix, sizeof(prefix) - 1u) == 0 &&
           (name[sizeof(prefix) - 1u] == '0' || name[sizeof(prefix) - 1u] == '1') && name[sizeof(prefix)] == '\0';
}

void Bot::start(bool on, bool explore, bool answer)
{
    *this = {};
    m_on = on;
    m_explore = explore;
    m_answerMode = answer;
    std::fprintf(stderr, "[bot] %s%s\n", on ? "starts" : "stops", answer ? " The Answer" : explore ? ", tries everything" : "");
}

void Bot::pause(bool on)
{
    m_paused = on;
    m_buttons = 0u;
    std::fprintf(stderr, on ? "[bot] waits\n" : "[bot] goes on\n");
}

bool Bot::help(const char *keys)
{
    static constexpr struct { const char *name; uint32_t button; } kNames[] = {
        {"cross", kCross}, {"down", kDown}, {"left", kLeft}, {"circle", kCircle}, {"up", kUp}, {"right", kRight},
        {"triangle", kTriangle}, {"square", kSquare}, {"start", kStart}, {"wait", 0u}};
    std::vector<uint32_t> list;
    std::string text = keys;
    for (size_t at = 0u; at <= text.size();)
    {
        const size_t end = std::min(text.find(',', at), text.size());
        const std::string name = text.substr(at, end - at);
        const auto known = std::find_if(std::begin(kNames), std::end(kNames), [&](const auto &n) { return name == n.name; });
        if (known == std::end(kNames))
            return false;
        list.push_back(known->button);
        at = end + 1u;
    }
    m_keys.assign(list.rbegin(), list.rend());
    m_keyFrame = 0u;
    return m_on;
}

bool Bot::wantsPicture()
{
    const bool wants = m_picture;
    m_picture = false;
    return wants;
}

// The first answer everywhere. When a question comes back in the same talk (the voice of July 7 asks its three until all are
// answered right), other answers: the last question changes first, like the digits of a counter.
uint32_t Bot::choose(const State &s)
{
    // The device that leads out of the dungeon asks "Return" or "Stay": down once, then cross. By itself and not by the number of the
    // question, because that number changes with the line that is lit: every step looked like another question, and it went round.
    const bool device = (m_tried0 >> 10u) == 10u && m_tried0 != 0xFFFFFFFFu;
    if (m_answerMode && m_saving == 0u && s.sequence == 5 && s.floor >= 2 && (device || !s.fixedFloor) && !s.fight && m_sinceUse < 60u * kSecond && m_refused < 8u)
    {
        const uint32_t t = m_leaveFrame++;
        if (t == 0u)
        {
            m_tries[m_tried0] += 3u; // the other things first
            std::fprintf(stderr, "[bot] floor=%d: stays (%x)\n", s.floor, static_cast<unsigned>(m_tried0));
        }
        if (t >= 150u) // still open: another question
        {
            m_leaveFrame = 0u;
            ++m_refused;
        }
        m_choiceFrame = 0u;
        return t >= 20u && t < 24u ? kDown : t >= 50u && t < 54u ? kCross : 0u;
    }
    if (s.choice != m_choice)
    {
        m_choice = s.choice;
        m_choiceFrame = 0u;
    }
    constexpr uint32_t kStill = 15u, kStep = 12u;
    const uint32_t t = m_choiceFrame++;
    if (t < kStill)
        return 0u; // still opening
    auto question = std::find_if(m_questions.begin(), m_questions.end(), [&](const Question &q) { return q.choice == s.choice; });
    if (t == kStill)
    {
        if (question == m_questions.end())
            question = m_questions.insert(m_questions.end(), {s.choice, 0u});
        if (std::find(m_asked.begin(), m_asked.end(), s.choice) != m_asked.end())
        {
            bool all = true; // every set of the first three answers was wrong: longer lists
            for (size_t i = m_questions.size(); all && i-- != 0u;)
            {
                m_questions[i].answer = (m_questions[i].answer + 1u) % m_answers;
                all = m_questions[i].answer == 0u;
            }
            if (all)
                m_answers = 6u;
            m_asked.clear();
            std::fprintf(stderr, "[bot] asked again in %s %d,%d, other answers:", nameOf(s.sequence), s.major, s.minor);
            for (const Question &q : m_questions)
                std::fprintf(stderr, " %u", q.answer + 1u);
            std::fprintf(stderr, "\n");
        }
        m_asked.push_back(s.choice);
    }
    if (question == m_questions.end())
        return 0u;
    // the first, the last (often "Done", and "Remove from your party" stands above it), the second, the last but one ...
    const uint32_t at = t - kStill, cross = kStep * ((question->answer + 1u) / 2u);
    if (at < cross)
        return at % kStep < 4u ? (question->answer % 2u != 0u ? kUp : kDown) : 0u;
    return (at - cross) % 60u < 4u ? kCross : 0u;
}

// Free time as somebody spends it who wants to see everything: each thing, person and door of a place once a month, some places
// in each part of the day. Doors lead on by themselves; shops and lists are left with circle.
Action Bot::explore(const State &s)
{
    static constexpr std::pair<int, int> kDay[] = {{6, 1}, {6, 3}, {6, 4}, {6, 5}, {6, 7}, {6, 16}, {8, 1}, {9, 1}, {9, 2}, {10, 1}, {10, 2}, {12, 1}};
    static constexpr std::pair<int, int> kEvening[] = {{7, 2}, {7, 3}, {7, 4}, {7, 5}, {7, 6}, {7, 7}, {8, 1}};
    constexpr uint32_t kWalks = 4u, kUses = 40u;
    const auto key = [&](int major, int minor) { return s.day / 30 * 1000000 + major * 1000 + minor; };
    int &tried = m_tried[key(s.major, s.minor)];
    if (tried == s.saveSpot)
        ++tried;
    if (tried < s.spots && m_uses < kUses)
    {
        m_idle = 0u;
        ++m_uses;
        m_spot = tried++;
        m_leaving = false;
        std::fprintf(stderr, "[bot] explores day=%d time=%d %d,%d: spot %d of %d\n", s.day, s.time, s.major, s.minor, m_spot, s.spots);
        return Action::UseSpot;
    }
    const bool evening = s.time >= 6;
    const auto *places = evening ? kEvening : kDay;
    const size_t count = evening ? std::size(kEvening) : std::size(kDay);
    if (m_walks < kWalks && m_uses < kUses)
        for (size_t i = 0u; i < count; ++i)
            if (m_tried.find(key(places[i].first, places[i].second)) == m_tried.end())
            {
                m_idle = 0u;
                ++m_walks;
                m_goal = places[i];
                std::fprintf(stderr, "[bot] explores day=%d time=%d: goes to %d,%d\n", s.day, s.time, m_goal.first, m_goal.second);
                return Action::GoTo;
            }
    return Action::None;
}

Action Bot::answerSave(const State &s)
{
    const uint32_t t = m_saving++;
    if (t == 1u)
        m_cardStart = m_cardLast = s.cardWrites, m_cardQuiet = 0u;
    m_saveMenuSeen = m_saveMenuSeen || s.saveMenu;
    m_cardQuiet = s.cardWrites == m_cardLast ? m_cardQuiet + 1u : 0u;
    m_cardLast = s.cardWrites;
    const bool written = s.cardWrites != m_cardStart;
    const uint32_t beat = t % 90u;
    m_buttons = 0u;
    // The cross that closes the save screen can speak to somebody who stands beside him: "Equip" is their first answer, and the
    // equipment covered the place until the time was over. Circle leads out of the question and of the screen.
    m_saveClosed = written && m_saveMenuSeen && !s.saveMenu && !s.control ? m_saveClosed + 1u : 0u;
    if (written && m_saveMenuSeen && !s.saveMenu && (s.choice || (!s.talking && m_saveClosed > 3u * kSecond)))
        m_buttons = t % 45u < 4u ? kCircle : 0u;
    else if (!written || m_cardQuiet >= 90u)
    {
        // Left selects Yes in the card prompts. On the file list it keeps the dedicated card on slot 1.
        if (s.saveMenu || s.choice || s.talking || !m_saveMenuSeen)
            m_buttons = beat < 4u ? kLeft : beat >= 25u && beat < 29u ? kCross : 0u;
    }
    m_back = m_saveMenuSeen && !s.saveMenu && s.control && !s.talking ? m_back + 1u : 0u;
    if (m_back < 2u * kSecond && t < 90u * kSecond)
        return Action::None;
    m_saving = m_idle = 0u;
    if (m_back >= 2u * kSecond && written)
        return Action::Saved; // the runtime checks that a real save exists after a first-time format
    return Action::RetrySave;
}

Action Bot::answerField(const State &s, bool free)
{
    if ((!free && !(s.control && !s.fight && s.next < 0 && m_sinceSpot >= 12u * kSecond)) || s.spotActive)
        return Action::None;
    if (m_sinceSpot < kFree || (m_idle < kFree && m_sinceSpot < 12u * kSecond))
        return Action::None;
    if (free && s.saveReady && m_saveAttempts < 3u && (m_checkpointDue || m_frames - m_lastSave >= 5u * 60u * kSecond))
    {
        ++m_saveAttempts;
        m_saving = 1u;
        m_back = 0u;
        m_saveMenuSeen = false;
        m_idle = 0u;
        if (s.saveSpot < 0)
            return Action::OpenSave;
        m_spot = s.saveSpot;
        m_leaving = false;
        return Action::UseSpot;
    }
    if (s.roles.empty())
        return Action::None;

    // What it used least often, and of those what leads on. By the number of the unit: the list gets shorter when a Shadow is
    // gone, and counting along it left out the stairs. A fixed floor may have its fight on an area instead of a Shadow. On the other
    // floors one fight and one thing each, then the areas.
    const int place = s.floor >= 0 ? -1 - s.floor : s.major * 1000 + s.minor;
    if (place != m_triesPlace)
    {
        m_triesPlace = place;
        m_tries.clear();
        m_tried0 = 0xFFFFFFFFu;
        m_floorFights = m_floorThings = 0u;
    }
    const bool made = s.floor >= 2 && !s.fixedFloor;
    const auto idOf = [&](size_t i) { return i < s.ids.size() ? s.ids[i] : static_cast<uint32_t>(i); };
    const auto rank = [&](size_t i) -> unsigned {
        const bool area = (idOf(i) >> 10u) == 13u;
        switch (s.roles[i])
        {
        case SpotRole::Shadow: return s.fixedFloor ? 0u : made && m_floorFights == 0u && s.floor % 4 == 0 ? 0u : 5u; // an attack that kills at once ends the game
        case SpotRole::Forward: return 1u;
        case SpotRole::Other: return !made ? 3u : area ? 2u : m_floorThings == 0u ? 1u : 4u;
        case SpotRole::Warp: return 9u;
        case SpotRole::Return: return 60u; // when everything has been tried many times
        default: return 1000u;
        }
    };
    int best = -1;
    unsigned bestValue = 1000u;
    for (size_t i = 0u; i < s.roles.size(); ++i)
        if (const unsigned value = rank(i) + 6u * m_tries[idOf(i)]; value < bestValue)
        {
            bestValue = value;
            best = static_cast<int>(i);
        }
    if (best < 0)
        return Action::None;
    m_spot = best;
    m_sinceUse = 0u;
    m_tried0 = idOf(static_cast<size_t>(best));
    ++m_tries[m_tried0];
    if (s.roles[static_cast<size_t>(best)] == SpotRole::Shadow)
        ++m_floorFights;
    else if ((m_tried0 >> 10u) != 13u)
        ++m_floorThings;
    m_leaving = !free;
    m_idle = m_sinceSpot = 0u;
    std::fprintf(stderr, "[bot] answer stage=%d floor=%d %d,%d tries spot %d (%x)\n", s.stage, s.floor, s.major, s.minor, m_spot, static_cast<unsigned>(m_tried0));
    return Action::UseSpot;
}

void Bot::checkpoint(bool success)
{
    m_saving = m_idle = 0u;
    if (success)
    {
        m_checkpointDue = false;
        m_lastSave = m_frames;
        m_saveAttempts = 0u;
    }
    else if (m_saveAttempts >= 3u)
    {
        m_stuck = m_picture = true;
        std::fprintf(stderr, "[bot] HELP The Answer checkpoint could not be saved\n");
    }
}

Action Bot::frame(const State &s)
{
    if (!m_on)
        return Action::None;
    if (m_answerMode && s.film)
    {
        m_buttons = m_sinceChange = 0u;
        if (m_stuck)
        {
            m_stuck = false;
            std::fprintf(stderr, "[bot] goes on with a film\n");
        }
        return Action::None;
    }
    if (!m_keys.empty()) // a key every 0.7 s, long enough for lists that open
    {
        const uint32_t at = m_keyFrame++;
        m_buttons = at < 4u ? m_keys.back() : 0u;
        if (at >= 20u)
        {
            m_keys.pop_back();
            m_keyFrame = 0u;
        }
        m_choiceFrame = 0u;
        return Action::None;
    }
    if (m_paused)
    {
        m_buttons = 0u;
        return Action::None;
    }
    ++m_frames;
    const bool storyStep = m_answerMode && (s.stage != m_last.stage || s.progress != m_last.progress ||
        (m_last.sequence == 3 && s.sequence != 3) || (m_last.fight && !s.fight && s.fixedFloor));
    const bool moved = s.sequence != m_last.sequence || s.day != m_last.day || s.time != m_last.time || s.major != m_last.major ||
                       s.minor != m_last.minor || s.field != m_last.field || s.dungeon != m_last.dungeon || s.floor != m_last.floor;
    if (moved)
        m_refused = 0u;
    if (moved || m_frames == 1u)
        std::fprintf(stderr, "[bot] t=%u day=%d time=%d %s %d,%d%s\n", m_frames / kSecond, s.day, s.time, nameOf(s.sequence), s.major, s.minor,
                     s.field ? "" : " (loading)");
    if (s.day != m_last.day || s.time != m_last.time)
        m_sinceDay = m_skips = m_slotFrames = 0u;
    else
        ++m_sinceDay;
    ++m_slotFrames;
    const bool news = moved || storyStep || s.talk != m_last.talk || s.fightSteps != m_last.fightSteps || s.fight != m_last.fight;
    const bool fightBegins = s.fight && !m_last.fight;
    if (storyStep)
    {
        m_checkpointDue = true;
        m_saveAttempts = 0u;
        m_nextSpot.clear();
        m_tries.clear();
    }
    if (news)
    {
        if (m_stuck)
            std::fprintf(stderr, "[bot] goes on\n");
        m_sinceChange = 0u;
        m_stuck = false;
    }
    else
        ++m_sinceChange;
    if (s.sequence == 5 && s.field && !m_last.field)
        m_shadowTries = 0; // a new floor, or back from a fight
    m_sameTalk = news ? 0u : m_sameTalk + 1u;
    m_last = s;

    // cross: 4 of 15 frames, twice a second
    m_buttons = m_frames % 15u < 4u ? kCross : 0u;
    // A question that comes back until one picks another answer ("Is there anything else?"): after a while in the same
    // place it moves the choice as well, now by one, now by two.
    // Not while the player can walk in between: there the later answers undid the first ones ("Remove from your party", and
    // Fuuka lets nobody go without a full party).
    m_samePlace = moved || (s.control && !s.talking) ? 0u : m_samePlace + 1u;
    if (m_samePlace == 0u)
    {
        m_questions.clear();
        m_asked.clear();
        m_answers = 3u;
    }
    if (s.choice == 0u)
        m_choice = m_leaveFrame = 0u;
    ++m_sinceUse;
    // Slowly, so that the choice is open and stands where it should before cross comes.
    // In a fight the lessons of Mitsuru want a certain command, and the choice may have ended up in the skills ("Dia" on
    // someone unhurt, for ever): 15 s without anybody moving, then out of the lists and another command from the wheel.
    // The party runs into "You can't escape!" for ever when the wheel stands there: what is said changes, but nobody moves.
    m_fightStill = s.fight && s.fightSteps == m_lastFightSteps ? m_fightStill + 1u : 0u;
    m_lastFightSteps = s.fightSteps;
    if (s.fight && (m_sameTalk > 15u * kSecond || m_fightStill > 20u * kSecond))
    {
        const uint32_t at = m_answerFrame++, downs = m_answer % 7u, cross = 60u + 12u * downs;
        m_buttons = at < 60u ? (at % 20u < 4u ? kCircle : 0u) : at < cross ? ((at - 60u) % 12u < 4u ? kDown : 0u) : (at - cross) % 25u < 4u ? kCross : 0u;
        if (at >= cross + 100u)
        {
            m_answerFrame = 0u;
            ++m_answer;
        }
    }
    else if (s.choice != 0u && !s.fight)
        m_buttons = choose(s);
    else if (m_samePlace > 75u * kSecond && !s.talking && s.sequence != 5 && !s.fight)
    {
        // One round: down once to six times (the way out is often the last answer), then cross.
        const uint32_t at = m_answerFrame++, cross = 20u + 12u * m_answer;
        const uint32_t button = m_answer % 3u == 0u ? kCircle : kCross; // circle now and then: out of menus and shops
        m_buttons = at >= cross ? (at < cross + 4u ? button : 0u) : at >= 20u && (at - 20u) % 12u < 4u ? kDown : 0u;
        if (at >= cross + 25u)
        {
            m_answerFrame = 0u;
            m_answer = m_answer % 6u + 1u;
        }
    }
    // A place is loaded, but the player cannot walk and nobody talks: a save, equipment or shop screen covers it. Circle
    // leads out, cross never may ("Overwrite?" stands on "No"). A cross in between, for screens that want one.
    m_noControl = (s.sequence == 2 || s.sequence == 5 || s.sequence == 7) && !s.fight && s.next == -1 &&
        !s.control && !s.talking && (!m_answerMode || s.choice == 0u) ? m_noControl + 1u : 0u;
    if (m_noControl > 8u * kSecond && m_saving == 0u)
        m_buttons = m_noControl % 450u >= 440u ? kCross : m_noControl % 45u < 4u ? kCircle : 0u;
    const bool free = (s.sequence == 2 || s.sequence == 5) && s.next == -1 && s.control && s.date && !s.talking;
    m_idle = free ? m_idle + 1u : 0u;
    if (free) // or it talks to the same person for ever (Aigis in the classroom, September 3)
        m_buttons = 0u;

    if (m_answerMode)
    {
        if (m_saving)
            return answerSave(s);
        m_sinceSpot = moved ? 0u : m_sinceSpot + 1u;
        if (fightBegins && m_sinceSpot < 15u * kSecond && m_tried0 != 0xFFFFFFFFu && m_tries[m_tried0] != 0u) // a Shadow came in between
            --m_tries[m_tried0];
        if (!m_stuck && m_sinceChange >= kStuck)
        {
            m_stuck = m_picture = true;
            std::fprintf(stderr, "[bot] HELP The Answer stalled stage=%d floor=%d %s %d,%d\n", s.stage, s.floor, nameOf(s.sequence), s.major, s.minor);
        }
        if (!s.field && !s.fight && !s.choice && !s.talking && s.sequence == 0 && m_frames % 60u < 4u)
            m_buttons = kStart; // confirm the name-entry screen during the prologue
        return answerField(s, free);
    }

    // Once per free evening in the dorm it saves at the desk of the lounge, so that a later day can be played from there.
    if (m_saving != 0u)
    {
        // Left and then cross, slowly, again and again: that takes "Save", the first file and "Yes" (the question whether
        // to overwrite stands on "No"), however long the screens take. Once the card has been written and is quiet, one
        // more cross closes the message.
        const uint32_t t = m_saving++;
        if (t == 1u)
            m_cardStart = m_cardLast = s.cardWrites, m_cardQuiet = 0u;
        m_cardQuiet = s.cardWrites == m_cardLast ? m_cardQuiet + 1u : 0u;
        m_cardLast = s.cardWrites;
        const bool written = s.cardWrites != m_cardStart;
        const uint32_t beat = t % 90u;
        m_buttons = 0u;
        if (!written && t > 3u * kSecond)
            m_buttons = beat < 4u ? kLeft : beat >= 25u && beat < 29u ? kCross : 0u;
        else if (written)
            m_buttons = !s.date && m_cardQuiet >= 120u && m_cardQuiet % 120u < 4u ? kCross : 0u;
        // closed: the room has been back on screen for two seconds. Skipping earlier crashes, no room is loaded then.
        m_back = written && s.date && s.field && !s.talking ? m_back + 1u : 0u;
        const bool done = m_back >= 2u * kSecond;
        if (done || t >= 90u * kSecond)
        {
            std::fprintf(stderr, done ? "[bot] saved day=%d time=%d place=%d,%d\n" : "[bot] HELP could not save day=%d time=%d place=%d,%d\n", s.day, s.time, s.major, s.minor);
            m_saving = m_idle = 0u;
            if (s.sequence != 2)
                return Action::None; // the clock in the hall of Tartarus: the mission goes on
            ++m_skips;
            return Action::SkipTime; // at once: cross would open the book again
        }
        m_idle = 0u;
        return Action::None;
    }
    if (!m_stuck && (m_sinceChange >= kStuck || m_sinceDay >= kSlot))
    {
        m_stuck = m_picture = true;
        std::fprintf(stderr, "[bot] HELP %s: day=%d time=%d %s %d,%d talking=%d skips=%u\n",
                     m_sinceChange >= kStuck ? "nothing changes" : "same part of the day for too long", s.day, s.time, nameOf(s.sequence), s.major,
                     s.minor, s.talking ? 1 : 0, m_skips);
        m_sinceDay = 0u;
    }
    // On a mission (the Dark Hour, or the places above 30 made for one evening) skipping would jump over the story:
    // there it tries the doors, things and people one after another, as a player would.
    const bool mission = s.sequence == 5 || s.time == 8 || s.major >= 30;
    // The hall of Tartarus has a clock to save at; what comes after it can then be tried again from there.
    const bool hall = s.sequence == 5 && s.major == 32 && s.minor == 2;
    if (m_frames == 1u && hall)
        m_savedHall = s.day; // loaded from there
    if (m_frames == 1u && s.major == 7 && s.minor == 2 && s.time == 6)
        m_savedDay = s.day;
    if (m_idle >= kFree && hall && s.day != m_savedHall && s.saveSpot >= 0)
    {
        m_idle = 0u;
        m_savedHall = s.day;
        m_saving = 1u;
        m_spot = s.saveSpot;
        m_leaving = false;
        return Action::UseSpot;
    }
    if (m_idle >= kFree && !mission && s.major == 7 && s.time == 6 && s.day != m_savedDay)
    {
        m_idle = 0u;
        if (s.minor != 2 || s.saveSpot < 0)
        {
            if (s.minor != 2)
            {
                m_goal = {7, 2};
                return Action::GoTo;
            }
            m_savedDay = s.day; // no book today
            return Action::None;
        }
        m_savedDay = s.day;
        m_saving = 1u;
        m_spot = s.saveSpot; // the visitors' book
        m_leaving = false;
        return Action::UseSpot;
    }
    // Some areas start by themselves, and standing in them starts them again and again ("You can't go down there!"):
    // after a while it leaves in the one frame between two of them. Never while a script runs: the script may be walking
    // the player somewhere and would wait for him forever.
    m_sinceSpot = moved ? 0u : m_sinceSpot + 1u;
    const bool caught = (mission || m_explore) && (s.sequence == 2 || s.sequence == 5) && s.control && s.next == -1 && m_sinceSpot >= 12u * kSecond;
    if (caught && !mission && s.spots > 0) // while exploring: away to anything else here
    {
        m_idle = m_sinceSpot = 0u;
        m_leaving = true;
        m_spot = m_nextSpot[s.major * 1000 + s.minor]++ % s.spots;
        std::fprintf(stderr, "[bot] caught at %d,%d: leaves to spot %d of %d\n", s.major, s.minor, m_spot, s.spots);
        return Action::UseSpot;
    }
    if ((m_idle >= kFree && mission) || (caught && mission))
    {
        m_idle = 0u;
        if (s.spots <= 0)
            return Action::None;
        m_sinceSpot = 0u;
        m_leaving = caught;
        int &next = m_nextSpot[s.major * 1000 + s.minor];
        if (s.shadows > 0 && m_shadowTries < 10) // some fights on every floor, and all of them where the story wants it
            m_spot = m_shadowTries++ % s.shadows;
        else
        {
            const int rest = s.spots - s.shadows;
            if (rest <= 0 || next >= rest)
                m_shadowTries = next = 0; // everything tried once: the Shadows again
            // Three people first, then the doors and things, then the other people: on August 6 nobody gets past the first tunnel
            // without a party, and a full party only shows its equipment.
            const int people = std::min(s.people, std::max(rest, 0)), things = rest - people, first = std::min(people, 3);
            m_spot = s.shadows + (next < first ? things + next : next < first + things ? next - first : next);
            m_spot = m_spot < s.spots ? m_spot : 0;
            ++next;
        }
        std::fprintf(stderr, "[bot] mission at day=%d time=%d in %d,%d: tries spot %d of %d (Shadows %d)\n", s.day, s.time, s.major, s.minor, m_spot, s.spots, s.shadows);
        return Action::UseSpot;
    }
    if (m_idle >= kFree && m_explore && !(s.major == 7 && s.minor == 1))
        if (const Action todo = explore(s); todo != Action::None)
            return todo;
    if (m_idle >= kFree)
    {
        m_idle = m_walks = m_uses = 0u;
        ++m_skips;
        std::fprintf(stderr, "[bot] free at day=%d time=%d in %d,%d: next part of the day (%u)\n", s.day, s.time, s.major, s.minor, m_skips);
        return Action::SkipTime;
    }
    return Action::None;
}
}
