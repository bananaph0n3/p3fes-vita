#include "../p3fes_answer_metrics.h"
#include "../p3fes_story_bot.h"

#include <cassert>
#include <cstring>

using namespace p3fes_story_bot;

namespace
{
Action play(Bot &bot, const State &s, unsigned frames = 130u)
{
    for (unsigned i = 0; i < frames; ++i)
    {
        const auto action = bot.frame(s);
        if (action != Action::None)
            return action;
    }
    return Action::None;
}

State walkable()
{
    State s;
    s.sequence = 2;
    s.major = 39;
    s.minor = 3;
    s.field = s.control = s.date = true;
    s.stage = 4;
    return s;
}

void checkpoints()
{
    Bot bot;
    bot.start(true, false, true);
    State s = walkable();
    s.saveReady = true;
    s.roles = {SpotRole::Forward, SpotRole::Save};
    s.saveSpot = 1;
    assert(play(bot, s) == Action::UseSpot && bot.spot() == 1);
    s.saveMenu = true;
    s.control = s.date = false;
    assert(play(bot, s, 25) == Action::None);
    ++s.cardWrites;
    assert(play(bot, s, 100) == Action::None);
    s.saveMenu = false;
    s.control = s.date = true;
    assert(play(bot, s) == Action::Saved);
    bot.checkpoint(true);
    assert(play(bot, s) == Action::UseSpot && bot.spot() == 0);
    ++s.stage; // another script checkpoint with the same calendar date
    s.saveSpot = -1;
    assert(play(bot, s) == Action::OpenSave);
    s.saveMenu = true;
    s.control = s.date = false;
    assert(play(bot, s, 40) == Action::None);
    s.saveMenu = false;
    s.control = s.date = true;
    assert(play(bot, s) == Action::RetrySave); // the menu left with no card write
    bot.checkpoint(false);
    assert(play(bot, s) == Action::OpenSave);
}

void dungeon()
{
    Bot bot;
    State s = walkable();
    assert(play(bot, s) == Action::None);
    bot.start(true, false, true);
    s.sequence = 5;
    s.dungeon = true;
    s.floor = 2;
    s.roles = {SpotRole::Return, SpotRole::Shadow, SpotRole::Forward};
    assert(play(bot, s) == Action::UseSpot && bot.spot() == 2);
    s.fixedFloor = true;
    ++s.floor;
    assert(play(bot, s) == Action::UseSpot && bot.spot() == 1);
    s.roles = {SpotRole::Ignore};
    s.film = true;
    for (unsigned i = 0; i < 30u * 100u; ++i)
    {
        assert(bot.frame(s) == Action::None);
        assert(bot.buttons() == 0u && !bot.stuck());
    }
    s.film = false;
    s.spotActive = true;
    assert(play(bot, s, 800) == Action::None);
    s.spotActive = false;
    for (unsigned i = 0; i < 30u * 61u; ++i)
        assert(bot.frame(s) == Action::None);
    assert(bot.stuck() && bot.wantsPicture() && !bot.wantsPicture());
    bot.start(true);
    s = walkable();
    s.major = 6;
    assert(play(bot, s) == Action::SkipTime);
}

void floors()
{
    Bot bot;
    bot.start(true, false, true);
    State s = walkable();
    s.sequence = 5;
    s.dungeon = true;
    s.floor = 4;
    const auto set = [&](std::vector<uint32_t> ids) {
        s.ids = ids;
        s.roles.clear();
        for (const uint32_t id : ids)
            s.roles.push_back((id >> 10u) == 1u ? SpotRole::Shadow : SpotRole::Other);
    };
    set({0x464u, 0x465u, 0x2BFFu, 0x3400u, 0x3401u});
    assert(play(bot, s) == Action::UseSpot && bot.spot() == 0); // one fight
    s.fight = true;
    s.control = false;
    play(bot, s, 200);
    s.fight = false;
    s.control = true;
    set({0x465u, 0x2BFFu, 0x3400u, 0x3401u});
    assert(play(bot, s) == Action::UseSpot && bot.spot() == 1); // one thing
    assert(play(bot, s) == Action::UseSpot && bot.spot() == 2);
    s.choice = 77u; // the way out asks
    s.control = false;
    bool down = false, cross = false;
    for (unsigned i = 0; i < 60u && !cross; ++i)
    {
        bot.frame(s);
        s.choice = down ? 78u : 77u; // the number changes with the line that is lit
        down = down || bot.buttons() == kDown;
        cross = bot.buttons() == kCross;
        assert(!cross || down);
    }
    assert(cross);
    s.choice = 0u;
    s.control = true;
    assert(play(bot, s) == Action::UseSpot && bot.spot() == 3); // the stairs
}

void statistics()
{
    FrameStats stats;
    stats.reset(10000u, 100u);
    assert(!stats.sample(11000u, 130u));
    assert(!stats.sample(12000u, 155u));
    assert(!stats.sample(13000u, 180u));
    assert(stats.sample(14000u, 205u));
    assert(!stats.sample(15000u, 230u));
    assert(stats.missed(15000u, 230u) == 20u);
    assert(stats.mean(15000u, 230u) == 26.0 && stats.worst(15000u, 230u) == 25.0);
    assert(!stats.sample(16000u, 260u));
    assert(!stats.sample(17000u, 260u));
    assert(!stats.sample(18000u, 260u));
    assert(stats.sample(19000u, 260u));
    assert(stats.worst(19000u, 260u) == 0.0);
}

void scenePictures()
{
    AnswerScenePicture picture;
    assert(!picture.due(1000u, true, 8, 1));
    assert(!picture.due(3999u, true, 8, 1));
    assert(picture.due(4000u, true, 8, 1));
    assert(!picture.due(7000u, true, 8, 1));
    assert(!picture.due(7100u, true, 8, 2));
    assert(!picture.due(7200u, false, 8, 2));
    assert(!picture.due(12000u, false, 8, 2));
    assert(!picture.due(12100u, true, 8, 2));
    assert(picture.due(15100u, true, 8, 2));
}

void helpWait()
{
    for (const auto reason : {AnswerHelp::BootTitle, AnswerHelp::ReturnedToTitle, AnswerHelp::Stalled, AnswerHelp::NoFrames})
    {
        AnswerHelpWait wait;
        assert(!wait.expired(1000u, reason, false, false));
        assert(!wait.expired(300999u, reason, false, false));
        assert(wait.expired(301000u, reason, false, false));
    }
    AnswerHelpWait wait;
    assert(!wait.expired(1000u, AnswerHelp::Stalled, false, false));
    assert(!wait.expired(300000u, AnswerHelp::Stalled, true, false));
    assert(!wait.expired(599999u, AnswerHelp::Stalled, false, false));
    assert(!wait.expired(900000u, AnswerHelp::Stalled, false, true));
    assert(!wait.expired(900050u, AnswerHelp::Stalled, false, false));
    assert(!wait.expired(1200000u, AnswerHelp::None, false, false));
    assert(!wait.expired(1200050u, AnswerHelp::Stalled, false, false));
    assert(wait.expired(1500050u, AnswerHelp::Stalled, false, false));
}

void cardEntry()
{
    uint8_t page[528]{};
    const char slot[] = "BASLUS-21621SaveG0";
    std::memcpy(page + 0x40, slot, sizeof(slot));
    assert(!answerSaveEntry(page));
    page[0] = 0x20;
    page[1] = 0x80;
    page[5] = 8;
    assert(!answerSaveEntry(page)); // directory exists but contains no verified file
    page[0] = 0x10;
    assert(answerSaveEntry(page));
    page[1] = 0;
    assert(!answerSaveEntry(page)); // deleted file
}
}

int main()
{
    assert(answerTitleButton(8, 0, false) == kStart);
    assert(answerTitleButton(17, 0, false) == kDown && answerTitleButton(17, 1, false) == kCross);
    assert(answerTitleButton(17, 0, true) == kDown && answerTitleButton(17, 1, true) == kCross);
    assert(answerTitleButton(9, 0, false) == kDown && answerTitleButton(9, 1, false) == kCross);
    assert(answerTitleButton(9, 1, true) == kUp && answerTitleButton(9, 0, true) == kCross);
    assert(answerTitleButton(11, 0, true) == kCross && answerTitleButton(11, 0, false) == 0u);
    assert(answerTitleButton(18, 0, true) == 0u);
    assert(answerHitRole(7, -1, 75, 0) == SpotRole::Save);
    assert(answerHitRole(39, -1, 6, 0) == SpotRole::Forward);
    assert(answerHitRole(39, -1, 6, 1) == SpotRole::Ignore);
    assert(answerHitRole(39, -1, 29, 7) == SpotRole::Ignore);
    assert(answerHitRole(39, -1, 26, 7) == SpotRole::Return);
    assert(answerHitRole(39, -1, 27, 7) == SpotRole::Forward);
    assert(answerHitRole(41, 3, 0, 0) == SpotRole::Forward);
    assert(answerHitRole(41, 3, 1, 0) == SpotRole::Return);
    assert(answerHitRole(43, -1, 7, 2) == SpotRole::Forward && answerHitRole(43, -1, 6, 2) == SpotRole::Return);
    assert(answerHitRole(71, -1, 13, 0) == SpotRole::Forward && answerHitRole(71, -1, 12, 0) == SpotRole::Warp);
    assert(answerScriptRole("fix_downstair_8") == SpotRole::Forward);
    assert(answerScriptRole("save_point") == SpotRole::Save);
    assert(answerScriptRole("return_to_warphall") == SpotRole::Return);
    assert(answerScriptRole("debug_hit") == SpotRole::Ignore);
    checkpoints();
    dungeon();
    floors();
    statistics();
    scenePictures();
    helpWait();
    cardEntry();
}
