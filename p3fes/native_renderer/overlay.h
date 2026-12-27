#pragma once

#include <atomic>

namespace p3fes::native_renderer
{
// Drawn over the finished picture with raylib calls, in framebuffer pixels. Null: nothing to draw.
using Overlay = void (*)(int width, int height);
inline std::atomic<Overlay> g_overlay{nullptr};
inline std::atomic<Overlay> g_titleNote{nullptr}, g_configNote{nullptr}; // the words of ours on the title screen and in the settings
}
