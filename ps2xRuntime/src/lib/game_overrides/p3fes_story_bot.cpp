#include "p3fes_story_bot.h"

#include <algorithm>
#include <cstdio>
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

void Bot::start(bool on, bool explore)
{
    *this = {};
    m_on = on;
    m_explore = explore;
    std::fprintf(stderr, "[bot] %s%s\n", on ? "starts" : "stops", explore ? ", tries everything" : "");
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

Action Bot::frame(const State &s)
{
    if (!m_on)
        return Action::None;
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
    const bool moved = s.sequence != m_last.sequence || s.day != m_last.day || s.time != m_last.time || s.major != m_last.major ||
                       s.minor != m_last.minor || s.field != m_last.field || s.dungeon != m_last.dungeon;
    if (moved || m_frames == 1u)
        std::fprintf(stderr, "[bot] t=%u day=%d time=%d %s %d,%d%s\n", m_frames / kSecond, s.day, s.time, nameOf(s.sequence), s.major, s.minor,
                     s.field ? "" : " (loading)");
    if (s.day != m_last.day || s.time != m_last.time)
        m_sinceDay = m_skips = m_slotFrames = 0u;
    else
        ++m_sinceDay;
    ++m_slotFrames;
    const bool news = moved || s.talk != m_last.talk || s.fightSteps != m_last.fightSteps || s.fight != m_last.fight;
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
        m_choice = 0u;
    // Slowly, so that the choice is open and stands where it should before cross comes.
    // In a fight the lessons of Mitsuru want a certain command, and the choice may have ended up in the skills ("Dia" on
    // someone unhurt, for ever): 15 s without anybody moving, then out of the lists and another command from the wheel.
    if (s.fight && m_sameTalk > 15u * kSecond)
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
    m_noControl = (s.sequence == 2 || s.sequence == 5 || s.sequence == 7) && !s.fight && s.next == -1 && !s.control && !s.talking ? m_noControl + 1u : 0u;
    if (m_noControl > 8u * kSecond && m_saving == 0u)
        m_buttons = m_noControl % 450u >= 440u ? kCross : m_noControl % 45u < 4u ? kCircle : 0u;
    const bool free = (s.sequence == 2 || s.sequence == 5) && s.next == -1 && s.control && s.date && !s.talking;
    m_idle = free ? m_idle + 1u : 0u;
    if (free) // or it talks to the same person for ever (Aigis in the classroom, September 3)
        m_buttons = 0u;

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
