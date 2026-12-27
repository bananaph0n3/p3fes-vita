#pragma once
// Live requests that show battle skills (foeskill, myskill, foeskills, foeturn): see p3fes_debug_warp.cpp.
// Header only, on guest memory alone, so that tests/debug_skills_test.cpp runs it on the host.
//
// The battle (btlCreate 0x27CED0 / btlDestroy 0x27D020) is at gp-0x4904, its actions are a list from +0x14C (next at
// +0x4A8). Action: +0x0C state, +0x30 unit, +0x38.. targets, +0x6A their count, +0x6C command, +0x6E skill,
// +0x88.. candidates with their count at +0xC0. Unit: +0xA2 side (1 = enemy), +0xA4 id.
// The AI, the player and auto battle all leave their choice in +0x6C/+0x6E and the targets, and state Ready (0x28DBF0)
// reads them: there a request puts its own choice in their place.

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace p3fes_debug_skills
{
    constexpr uint32_t kBattleGp = 0x4904u;     // gp - this: the battle, 0 outside one
    constexpr uint32_t kSkillTableGp = 0x48F8u; // gp - this: 0x2C bytes a skill (BATTLE/SKILL.TBL, second block)
    constexpr uint32_t kUnitTableGp = 0x48E0u;  // gp - this: 0x3E bytes an enemy (BATTLE/UNIT.TBL), 8 skills at +0xE
    constexpr uint32_t kSkills = 464u;          // ids with a battle record; higher ones are passive
    constexpr uint32_t kEnemies = 336u;
    constexpr uint16_t kCommandSkill = 2u, kCommandWait = 7u; // jump table 0x7B7BD0 in state Ready
    constexpr uint16_t kStateSkill = 16u, kStatePacket = 30u;
    constexpr uint32_t kActions = 32u; // more than a fight has

    struct Request
    {
        uint32_t skill = 0u; // 0 = none (so skill 0, Slash Attack, cannot be asked for)
        uint32_t unit = 0u;  // 0 = whoever acts next
    };

    struct Running
    {
        uint32_t action = 0u, skill = 0u;
        double start = 0.0;
    };

    struct State
    {
        Request foe, my;
        bool foeTurn = false;
        uint32_t waited = 0u;     // party actions foeturn has turned into waiting
        uint32_t noTargetFor = 0u;
        uint32_t free = 0u;       // the skill whose cost is set to nothing for now
        uint32_t freeAction = 0u;
        uint16_t freeCost = 0u;
        Running running[4];
    };

    inline uint8_t *at(uint8_t *rdram, uint32_t address) { return rdram + (address & 0x01FFFFFFu); }
    inline uint32_t get32(uint8_t *rdram, uint32_t address)
    {
        uint32_t v;
        std::memcpy(&v, at(rdram, address), 4);
        return v;
    }
    inline uint16_t get16(uint8_t *rdram, uint32_t address)
    {
        uint16_t v;
        std::memcpy(&v, at(rdram, address), 2);
        return v;
    }
    inline void put32(uint8_t *rdram, uint32_t address, uint32_t v) { std::memcpy(at(rdram, address), &v, 4); }
    inline void put16(uint8_t *rdram, uint32_t address, uint16_t v) { std::memcpy(at(rdram, address), &v, 2); }

    inline uint32_t unitOf(uint8_t *rdram, uint32_t action) { return get32(rdram, action + 0x30u); }
    inline bool isEnemy(uint8_t *rdram, uint32_t unit) { return *at(rdram, unit + 0xA2u) == 1u; }
    inline uint32_t idOf(uint8_t *rdram, uint32_t unit) { return get16(rdram, unit + 0xA4u); }

    // Gives the skill its cost back.
    inline void restoreCost(State &s, uint8_t *rdram, uint32_t gp)
    {
        if (s.free == 0u)
            return;
        const uint32_t table = get32(rdram, gp - kSkillTableGp);
        if (table != 0u)
            put16(rdram, table + s.free * 0x2Cu + 4u, s.freeCost);
        s.free = 0u;
    }

    // The one target of a skill that takes one: on the actor's own side the one with the least HP, else the first.
    inline uint32_t pickTarget(uint8_t *rdram, uint32_t action, uint32_t count)
    {
        const uint32_t self = unitOf(rdram, action);
        uint32_t best = get32(rdram, action + 0x88u);
        uint32_t bestHp = 0x10000u;
        for (uint32_t i = 0u; i < count; ++i)
        {
            const uint32_t other = get32(rdram, action + 0x88u + 4u * i);
            const uint32_t unit = unitOf(rdram, other);
            if (isEnemy(rdram, unit) != isEnemy(rdram, self))
                return best;
            const uint32_t data = get32(rdram, unit + 0xA2Cu);
            const uint32_t hp = data != 0u ? get16(rdram, data + 8u) : 0xFFFFu;
            if (hp < bestHp)
            {
                best = other;
                bestHp = hp;
            }
        }
        return best;
    }

    // State Ready of an action, before the game reads the choice. `candidates(action, skill, scope)` runs the game's
    // btlEffect_002bff60: it fills action+0x88 and sets scope to the skill's (0 = one target, else all of them).
    template <typename Candidates>
    void ready(State &s, uint8_t *rdram, uint32_t gp, uint32_t action, Candidates candidates)
    {
        const uint32_t unit = unitOf(rdram, action);
        if (unit == 0u)
            return;
        const bool enemy = isEnemy(rdram, unit);
        const uint32_t id = idOf(rdram, unit);
        Request &request = enemy ? s.foe : s.my;
        if (enemy && s.foeTurn && s.waited != 0u)
            s.foeTurn = false;
        const uint32_t table = get32(rdram, gp - kSkillTableGp);
        if (request.skill != 0u && request.skill < kSkills && table != 0u && (request.unit == 0u || request.unit == id))
        {
            uint32_t scope = 0u;
            const bool ran = candidates(action, request.skill, scope);
            uint32_t count = ran ? get16(rdram, action + 0xC0u) : 0u;
            if (count == 0u || count > 12u)
            {
                if (s.noTargetFor != request.skill)
                    std::fprintf(stderr, "[p3fes-skills] no target for skill=%u unit=%u, the action stays\n", request.skill, id);
                s.noTargetFor = request.skill;
                return;
            }
            const uint32_t one = scope == 0u ? pickTarget(rdram, action, count) : 0u;
            if (one != 0u)
            {
                put32(rdram, action + 0x38u, one);
                count = 1u;
            }
            else
                for (uint32_t i = 0u; i < count; ++i)
                    put32(rdram, action + 0x38u + 4u * i, get32(rdram, action + 0x88u + 4u * i));
            put16(rdram, action + 0x6Au, static_cast<uint16_t>(count));
            put16(rdram, action + 0x6Cu, kCommandSkill);
            put16(rdram, action + 0x6Eu, static_cast<uint16_t>(request.skill));
            put16(rdram, action + 0x70u, 0u);
            restoreCost(s, rdram, gp);
            s.free = request.skill;
            s.freeAction = action;
            s.freeCost = get16(rdram, table + request.skill * 0x2Cu + 4u);
            put16(rdram, table + request.skill * 0x2Cu + 4u, 0u);
            std::fprintf(stderr, "[p3fes-skills] forced skill=%u by=%s unit=%u targets=%u\n", request.skill,
                         enemy ? "enemy" : "party", id, count);
            request = Request{};
            s.noTargetFor = 0u;
            return;
        }
        if (!enemy && s.foeTurn)
        {
            put16(rdram, action + 0x6Au, 0u);
            put16(rdram, action + 0x6Cu, kCommandWait);
            put16(rdram, action + 0x6Eu, 0u);
            ++s.waited;
        }
    }

    // Once a game frame: one line when a skill starts (state Skill, or Packet for the few that go there) and one when
    // its action has left that state.
    inline void frame(State &s, uint8_t *rdram, uint32_t gp, double nowMs)
    {
        const uint32_t battle = get32(rdram, gp - kBattleGp);
        uint32_t live[4] = {};
        bool freeHeld = false;
        uint32_t action = battle != 0u ? get32(rdram, battle + 0x14Cu) : 0u;
        for (uint32_t n = 0u; action != 0u && n < kActions; ++n, action = get32(rdram, action + 0x4A8u))
        {
            const uint16_t state = get16(rdram, action + 0x0Cu);
            const bool skill = state == kStateSkill || (state == kStatePacket && get16(rdram, action + 0x6Cu) == kCommandSkill);
            // from the choice until the effect is over, the skill stays free
            if (action == s.freeAction && (skill || state == 12u || state == 13u || state == 14u))
                freeHeld = true;
            if (!skill || unitOf(rdram, action) == 0u)
                continue;
            uint32_t slot = 0u;
            while (slot < 4u && s.running[slot].action != action)
                ++slot;
            if (slot == 4u)
            {
                for (slot = 0u; slot < 4u && s.running[slot].action != 0u;)
                    ++slot;
                if (slot == 4u)
                    continue;
                s.running[slot] = {action, get16(rdram, action + 0x6Eu), nowMs};
                const uint32_t unit = unitOf(rdram, action);
                std::fprintf(stderr, "[p3fes-skills] start skill=%u by=%s unit=%u\n", s.running[slot].skill,
                             isEnemy(rdram, unit) ? "enemy" : "party", idOf(rdram, unit));
            }
            live[slot] = action;
        }
        for (uint32_t slot = 0u; slot < 4u; ++slot)
            if (s.running[slot].action != 0u && live[slot] != s.running[slot].action)
            {
                std::fprintf(stderr, "[p3fes-skills] end skill=%u after %.0f\n", s.running[slot].skill,
                             nowMs - s.running[slot].start);
                s.running[slot] = Running{};
            }
        if (!freeHeld)
            restoreCost(s, rdram, gp);
        if (battle == 0u)
        {
            s.foeTurn = false;
            s.freeAction = 0u;
        }
    }

    // One line for each enemy of the fight: its id and the skills the enemy table gives it.
    inline void list(uint8_t *rdram, uint32_t gp)
    {
        const uint32_t battle = get32(rdram, gp - kBattleGp);
        const uint32_t table = get32(rdram, gp - kUnitTableGp);
        uint32_t action = battle != 0u && table != 0u ? get32(rdram, battle + 0x14Cu) : 0u;
        uint32_t found = 0u;
        for (uint32_t n = 0u; action != 0u && n < kActions; ++n, action = get32(rdram, action + 0x4A8u))
        {
            const uint32_t unit = unitOf(rdram, action);
            if (unit == 0u || !isEnemy(rdram, unit) || idOf(rdram, unit) >= kEnemies)
                continue;
            char skills[80] = {};
            int length = 0;
            for (uint32_t i = 0u; i < 8u; ++i)
                if (const uint16_t skill = get16(rdram, table + idOf(rdram, unit) * 0x3Eu + 0xEu + 2u * i))
                    length += std::snprintf(skills + length, sizeof(skills) - length, "%s%u", length ? "," : "", skill);
            std::fprintf(stderr, "[p3fes-skills] enemy=%u skills=%s\n", idOf(rdram, unit), skills);
            ++found;
        }
        if (found == 0u)
            std::fprintf(stderr, "[p3fes-skills] no enemy: not in a fight\n");
    }
}
