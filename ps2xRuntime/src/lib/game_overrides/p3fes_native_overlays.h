#pragma once
#include "native_renderer/renderer.h"

class PS2Runtime;

namespace p3fes_native_overlays
{
    // The renderware bridge supplies the same device state and presenter as Im2D.
    using Submit = void (*)(uint8_t *, std::vector<p3fes::native_renderer::ScreenVertex> &&);
    bool install(PS2Runtime &runtime, bool (*ready)(), Submit submit);
    void logCounters();
}
