#pragma once

#include "movie_surface.h"
#include <psp2/display.h>

namespace vita_movie
{
inline int present(const uint8_t *rgba, unsigned width, unsigned height)
{
    static Surface slots[3];
    static unsigned index = 0;
    auto &surface = slots[index];
    SceDisplayFrameBuf frame{};
    frame.size = sizeof(frame);
    frame.base = surface.prepare(rgba, width, height);
    if (!frame.base)
        return -1;
    frame.pitch = surface.pitch;
    frame.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
    frame.width = surface.width;
    frame.height = surface.height;
    const int result = sceDisplaySetFrameBuf(&frame, SCE_DISPLAY_SETBUF_NEXTFRAME);
    if (result >= 0)
        index = (index + 1u) % 3u;
    return result;
}
}
