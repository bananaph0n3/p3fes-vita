#pragma once
// Vita: the game's memory card also lies in the save data of the app (ux0:user/00/savedata/<title id>), where save managers and the
// Vita's own backups find it. Call before the game reads its card. See ps2_card_sync.h.
namespace ps2x_vita_saves
{
void start();
}
