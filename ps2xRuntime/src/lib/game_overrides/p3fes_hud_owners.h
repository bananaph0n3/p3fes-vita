#pragma once

#include <cstdint>
#include <string_view>

// Where the 2-D parts of the game belong on a 16:9 screen, by the part of the game that draws them. Every element of the HUD
// has a task of its own (kwlnTaskUpdate 0x193EC0), and the task has a name. The place used to be guessed from the picture:
// from the pieces that touch each other or share a depth. A fade, a message or a puff of haze next to an element then
// changed the guess, and the element jumped to where a 4:3 screen ends.
namespace p3fes_hud
{
constexpr uint32_t ownerHash(std::string_view name)
{
    uint32_t hash = 2166136261u;
    for (const char c : name)
        hash = (hash ^ static_cast<uint8_t>(c)) * 16777619u;
    return hash;
}

// Fixed places. Everything else keeps the rules of the present layer, but only among the draws of its own group.
// Wide: in the middle, seen beyond the 4:3 edges too. Cover: a draw that spans the whole picture is stretched, any
// other stays in the middle.
enum class Place : uint8_t { Rules, Left, Right, Stretch, Wide, Cover };
// Groups: draws whose rules look at each other. Any other task is a group of its own (its hash).
constexpr uint32_t kMessage = 1u, kMap = 2u, kFight = 3u, kCalendar = 4u;

struct Owner { uint32_t hash; Place place; uint32_t group; };
constexpr Owner kOwners[] = {
    {ownerHash("H_DayPartsDraw"), Place::Right, 0u},         // date, time of day and moon
    {ownerHash("GojituDayPartsDraw"), Place::Right, 0u},     // the same in The Answer
    {ownerHash("NOW LOADING"), Place::Right, 0u},            // the turning square while a place loads
    {ownerHash("h_area_panel_draw_proc"), Place::Left, 0u},  // name of the place
    {ownerHash("h_party_pnl_sub_draw"), Place::Right, 0u},   // party portraits in Tartarus
    {ownerHash("h_party_panel_draw_proc"), Place::Right, 0u},
    {ownerHash("field filter"), Place::Stretch, 0u},         // colour over the picture
    {ownerHash("effect_back"), Place::Stretch, 0u},          // placed by the camera, which is widened
    {ownerHash("effect_front"), Place::Stretch, 0u},
    {ownerHash("effect_2d"), Place::Stretch, 0u},
    {ownerHash("effect_3d"), Place::Stretch, 0u},
    {ownerHash("battle_draw_3d_front"), Place::Stretch, 0u},
    // the face in the box at the top left, and the cut-ins that fill the screen. Counted like other pictures, a cut-in
    // turned the fight into a menu for as long as it showed, and the panels moved to where a 4:3 screen ends.
    {ownerHash("H_CutInDraw"), Place::Cover, 0u},
    {ownerHash("DrawMsgMng"), Place::Rules, kMessage},       // message boxes and choices
    {ownerHash("drawBustupProc"), Place::Rules, kMessage},   // the speaker beside them
    {ownerHash("2D Draw Begin"), Place::Rules, kMap},        // the map in Tartarus: frame, rooms, signs
    {ownerHash("y_boxfill proc"), Place::Rules, kMap},
    {ownerHash("y_smap draw proc"), Place::Rules, kMap},
    {ownerHash("y_smap mask draw "), Place::Rules, kMap},
    {ownerHash("smap_symbol_dirp"), Place::Rules, kMap},
    {ownerHash("y_tmx_disp_proc"), Place::Rules, kMap},
    {ownerHash("h_DayChgDraw"), Place::Rules, kCalendar},    // the days that slide by when a new one begins
    {ownerHash("h_TimeChgDraw"), Place::Wide, 0u},           // "After School", which slides through the picture
    {ownerHash("battle panel draw"), Place::Rules, kFight},  // command wheel, names, bars, help line
};

constexpr Owner find(uint32_t hash)
{
    for (const Owner &owner : kOwners)
        if (owner.hash == hash)
            return owner.group ? owner : Owner{hash, owner.place, hash};
    return {hash, Place::Rules, hash};
}
}
