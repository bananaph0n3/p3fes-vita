#pragma once

#include <cstdint>

struct R5900Context;
class PS2Runtime;

namespace p3fes_native_unswizzle
{
    // Native replacements for RenderWare PS2 raster unlock unswizzlers. Both return true after performing all guest
    // writes and setting ctx->pc = ra, or return false before any write when inputs are unusual (null pointers, bad
    // alignment, out-of-RAM ranges, overlap with raster/stack, unexpected size/stride).
    //
    // SkyRasterUnlock_8to32 (0x4DDAA0..0x4DDD30):
    //   - Dead stack frame [sp - 0x1090, sp): saves $s0..$s4 at frame+0x00..0x40 (0x4DDAA4..0x4DDAB4), restores them
    //     (0x4DDD08..0x4DDD18) and sp += 0x1090 (0x4DDD20). Uses frame+0x50..+0x8F for output block and
    //     frame+0x90..+0x108F for a 4-row staging buffer (0x400 bytes/row).
    //   - Reads RwRaster ($a0): +0x04 pixels (0x4DDB08, 0x4DDC7C..0x4DDCD0), +0x0C width (0x4DDAE4, 0x4DDB0C,
    //     0x4DDCE0), +0x10 height (0x4DDAB8, 0x4DDCF0), +0x18 stride (0x4DDB00, 0x4DDC6C..0x4DDCC4).
    //   - If height <= 0 (0x4DDABC), writes nothing. Otherwise loops y = 0, 4, ... < height (0x4DDCF4..0x4DDCF8),
    //     stages rows [y..y+3] in 16-byte lq/sq chunks up to width (0x4DDAF0..0x4DDB44), permutes each 4x16-byte
    //     stripe using parity (y & 4) (0x4DDB58..0x4DDC58), and writes 32 bytes to row y and 32 bytes to row y+2
    //     at column 2 * t6 (0x4DDC88, 0x4DDCA4, 0x4DDCC0, 0x4DDCDC).
    //   - Leaves $v0, callee-saved registers, and $sp unchanged; sets ctx->pc = $ra (0x4DDD1C). Guest clobbers
    //     caller-saved registers and lo/hi/lo1/hi1; native leaves them unchanged.
    bool unlock8to32(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);

    // SkyRasterUnlock_4to16 (0x4DDD30..0x4DE0A0):
    //   - Dead stack frame [sp - 0x890, sp): saves $s0..$s4 at frame+0x00..0x40 (0x4DDD34..0x4DDD44), restores $s4
    //     (0x4DDDDC), $s3..$s0 (0x4DE084..0x4DE090), and sp += 0x890 (0x4DE098). Uses frame+0x50..+0x8F for output
    //     block and frame+0x90..+0x88F for a 4-row staging buffer (0x200 bytes/row).
    //   - Reads RwRaster ($a0): +0x04 pixels (0x4DDDA0, 0x4DDFF4..0x4DE044), +0x0C width (0x4DDD74, 0x4DDD94,
    //     0x4DE058), +0x10 height (0x4DDD48, 0x4DE068), +0x18 stride (0x4DDD9C, 0x4DDFE4..0x4DE03C).
    //   - If height <= 0 (0x4DDD50), writes nothing. Otherwise loops y = 0, 4, ... < height (0x4DE06C..0x4DE070),
    //     stages rows [y..y+3] in 16-byte lq/sq chunks up to width >> 1 (0x4DDD84..0x4DDDE8), permutes each
    //     4x32-nibble stripe using parity (y & 4) (0x4DDDF0..0x4DDFDC), and writes 32 bytes to row y and 32 bytes to
    //     row y+2 at column a3 (0x4DE000, 0x4DE01C, 0x4DE038, 0x4DE050). Requires even width so staged byte count
    //     matches the bytes read in the permutation loop (odd width % 32 == 1 reads uninitialized stack).
    //   - Leaves $v0, callee-saved registers, and $sp unchanged; sets ctx->pc = $ra (0x4DE094). Guest clobbers
    //     caller-saved registers and lo/hi/lo1/hi1; native leaves them unchanged.
    bool unlock4to16(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
}
