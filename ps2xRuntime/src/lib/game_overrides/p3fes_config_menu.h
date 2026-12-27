#pragma once

#include "p3fes_menu_words.h"

class PS2Runtime;

// One more line in the game's own settings, on the title screen and in the menu during play: TEST MENU, ON or OFF. It is off
// until the player turns it on and confirms.
namespace p3fes_config_menu
{
bool install(PS2Runtime &runtime);
// Drawing thread, in an overlay: a word with its corner at x, y of a picture of 960 x 544
void draw(const p3fes_menu_words::Word &word, float x, float y, int height, unsigned char red, unsigned char green, unsigned char blue, unsigned char alpha);
}
