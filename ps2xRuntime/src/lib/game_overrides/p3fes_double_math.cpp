#include "p3fes_double_math.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <cmath>
#include <cstring>

namespace p3fes_double_math
{
namespace
{
template <double (*Function)(double)>
void hook(uint8_t *, R5900Context *ctx, PS2Runtime *)
{
    const uint64_t in = GPR_U64(ctx, 4);
    double value;
    std::memcpy(&value, &in, 8u);
    value = Function(value);
    uint64_t out;
    std::memcpy(&out, &value, 8u);
    SET_GPR_U64(ctx, 2, out);
    ctx->pc = getRegU32(ctx, 31);
}
double absolute(double v) { return std::fabs(v); }
double down(double v) { return std::floor(v); }
double cosine(double v) { return std::cos(v); }
double sine(double v) { return std::sin(v); }
}

bool install(PS2Runtime &runtime)
{
    bool all = true;
    const auto bind = [&](uint32_t address, PS2Runtime::RecompiledFunction function) {
        all = runtime.hasFunction(address) && runtime.replaceFunction(address, function) && all;
    };
    bind(0x52E118u, &hook<&absolute>);
    bind(0x52E148u, &hook<&down>);
    bind(0x52E038u, &hook<&cosine>);
    bind(0x52E328u, &hook<&sine>);
    return all;
}
}
