#pragma once

#include <cstdint>
#include <string>

// Test menu inside the game: L1 + R1 + SELECT opens and closes it, anywhere. It only builds the request lines of
// p3fes_debug_warp (see its header) and hands them over; that module applies them on the game thread.
// A new page or entry is a line in the tables of p3fes_test_menu.cpp.
namespace p3fes_test_menu
{
    struct GameState
    {
        bool scene = false;    // a place or a Tartarus floor is loaded and nothing else is pending
        bool fight = false;
        bool tartarus = false;
        bool hp = false, sp = false, foeHp = false, skin = false, measure = false, pace = true, fps = false, speedups = false, hd = false; // what the toggles show
        int day = 0, time = 0;
        uint32_t personas = 0u; // used slots of the stock
    };

    // Lists the user picks from, one entry a line: "<major>,<minor>", a tab, the time
    // of day of a scene (0 to 9, or -), a tab, a name. Made from the user's disc
    // by work/tools/claude-scripts/scene_list.py. Without the files the menu offers the numbers alone.
    enum List { SceneList, PlaceList, ListCount };
    void setList(List list, const std::string &lines);
    void readLists(const std::string &folder); // scenes.txt and places.txt

    bool allowed(); // the player wants it (settings of the game, line TEST MENU). Without that the buttons do nothing.
    void allow(bool on); // also kept for the next start

    void enable(); // takes the pad over and draws once the menu is open. Costs one pointer test per pad read before that

    // Game thread, once per game frame. True: `lines` is a request to apply now.
    bool update(const GameState &state, std::string &lines);

    // The pad, PAD_* bits as in ps2_pad.cpp. True: the game must not see any of it. `nowMs` only serves the key repeat.
    bool input(uint16_t pressed, uint64_t nowMs);

    void showFps(bool on);
    void setNotice(const std::string &text); // a short line at the top, empty: none
    void draw(int width, int height); // drawing thread, with a pixel projection set
}
