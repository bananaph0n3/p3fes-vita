#pragma once

class PS2Runtime;

namespace p3fes_native_adx_decode
{
    // Replaces ADX_DecodeSte4AsSte (0x53A9B8), the stereo ADPCM decoder of the guest's CRI audio library. Voices and
    // field ambience still stream through it; music has its own native player.
    //   P3FES_NATIVE_ADX_DECODE=0       leave the guest function alone
    //   P3FES_NATIVE_ADX_DECODE=verify  run the guest function, then compare everything it wrote with the native result
    bool install(PS2Runtime &runtime);
    void logCounters();
}
