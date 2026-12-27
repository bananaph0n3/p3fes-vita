// The skill requests (p3fes_debug_skills.h) on a made-up fight.
// g++ -std=c++17 -O1 -Isrc/lib/game_overrides tests/debug_skills_test.cpp
#include "p3fes_debug_skills.h"
#include <cstdlib>
#include <vector>

using namespace p3fes_debug_skills;

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

int main()
{
    std::vector<uint8_t> memory(0x02000000u);
    uint8_t *m = memory.data();
    const uint32_t gp = 0x007D2CF0u, battle = 0x100000u, skills = 0x200000u, enemies = 0x300000u;
    const uint32_t action[3] = {0x400000u, 0x401000u, 0x402000u}; // two of the party, one enemy
    put32(m, gp - kBattleGp, battle);
    put32(m, gp - kSkillTableGp, skills);
    put32(m, gp - kUnitTableGp, enemies);
    put32(m, battle + 0x14Cu, action[0]);
    const uint32_t ids[3] = {1u, 2u, 5u}, hp[3] = {90u, 40u, 300u};
    for (int i = 0; i < 3; ++i)
    {
        const uint32_t unit = 0x500000u + 0x1000u * i, data = 0x600000u + 0x1000u * i;
        put32(m, action[i] + 0x30u, unit);
        put32(m, action[i] + 0x4A8u, i < 2 ? action[i + 1] : 0u);
        *at(m, unit + 0xA2u) = i == 2;
        put16(m, unit + 0xA4u, static_cast<uint16_t>(ids[i]));
        put32(m, unit + 0xA2Cu, data);
        put16(m, data + 8u, static_cast<uint16_t>(hp[i]));
    }
    put16(m, skills + 10u * 0x2Cu + 4u, 3u);
    put16(m, skills + 20u * 0x2Cu + 4u, 7u);
    put16(m, enemies + 5u * 0x3Eu + 0xEu, 10u);
    put16(m, enemies + 5u * 0x3Eu + 0x10u, 20u);

    // the game's candidates: the other side, or the actor's side for skill 20 (a heal); skill 30 is for all, 40 for nobody
    auto candidates = [&](uint32_t a, uint32_t skill, uint32_t &scope) {
        const bool enemy = isEnemy(m, unitOf(m, a));
        std::vector<uint32_t> out;
        for (int i = 0; i < 3; ++i)
            if (skill != 40u && ((i == 2) != enemy) == (skill != 20u))
                out.push_back(action[i]);
        for (size_t i = 0; i < out.size(); ++i)
            put32(m, a + 0x88u + 4u * i, out[i]);
        put16(m, a + 0xC0u, static_cast<uint16_t>(out.size()));
        scope = skill == 30u;
        return true;
    };

    State s;
    // nothing asked: the choice stays
    put16(m, action[2] + 0x6Cu, 1u);
    ready(s, m, gp, action[2], candidates);
    CHECK(get16(m, action[2] + 0x6Cu) == 1u);

    // a request for another enemy is not for this one
    s.foe = {10u, 9u};
    ready(s, m, gp, action[2], candidates);
    CHECK(get16(m, action[2] + 0x6Cu) == 1u && s.foe.skill == 10u);

    // one target out of the other side, free while it runs
    s.foe = {10u, 5u};
    ready(s, m, gp, action[2], candidates);
    CHECK(get16(m, action[2] + 0x6Cu) == 2u && get16(m, action[2] + 0x6Eu) == 10u);
    CHECK(get16(m, action[2] + 0x6Au) == 1u && get32(m, action[2] + 0x38u) == action[0]);
    CHECK(get16(m, skills + 10u * 0x2Cu + 4u) == 0u && s.foe.skill == 0u);
    put16(m, action[2] + 0x0Cu, 12u);
    frame(s, m, gp, 1000.0);
    put16(m, action[2] + 0x0Cu, kStateSkill);
    frame(s, m, gp, 1100.0);
    CHECK(s.running[0].action == action[2] && get16(m, skills + 10u * 0x2Cu + 4u) == 0u);
    put16(m, action[2] + 0x0Cu, 25u);
    frame(s, m, gp, 2600.0);
    CHECK(s.running[0].action == 0u && get16(m, skills + 10u * 0x2Cu + 4u) == 3u);

    // a heal goes to the one of its own side with the least HP
    s.my = {20u, 0u};
    ready(s, m, gp, action[0], candidates);
    CHECK(get16(m, action[0] + 0x6Au) == 1u && get32(m, action[0] + 0x38u) == action[1]);

    // for all: every candidate
    s.foe = {30u, 0u};
    ready(s, m, gp, action[2], candidates);
    CHECK(get16(m, action[2] + 0x6Au) == 2u && get32(m, action[2] + 0x3Cu) == action[1]);
    CHECK(get16(m, skills + 20u * 0x2Cu + 4u) == 7u); // the request before has its cost back

    // no candidate: the action stays and the request waits
    put16(m, action[2] + 0x6Cu, 1u);
    s.foe = {40u, 0u};
    ready(s, m, gp, action[2], candidates);
    CHECK(get16(m, action[2] + 0x6Cu) == 1u && s.foe.skill == 40u);
    s.foe = {};

    // foeturn: party actions wait until an enemy acts
    s.foeTurn = true;
    ready(s, m, gp, action[2], candidates); // an enemy first: still on
    CHECK(s.foeTurn);
    ready(s, m, gp, action[0], candidates);
    CHECK(get16(m, action[0] + 0x6Cu) == kCommandWait && get16(m, action[0] + 0x6Au) == 0u);
    ready(s, m, gp, action[2], candidates);
    CHECK(!s.foeTurn);

    list(m, gp);

    // the fight ends in the middle of a skill
    s.my = {10u, 0u};
    ready(s, m, gp, action[0], candidates);
    put16(m, action[0] + 0x0Cu, kStateSkill);
    frame(s, m, gp, 5000.0);
    put32(m, gp - kBattleGp, 0u);
    frame(s, m, gp, 5100.0);
    CHECK(s.running[0].action == 0u && get16(m, skills + 10u * 0x2Cu + 4u) == 3u);
    std::puts("PASS");
}
