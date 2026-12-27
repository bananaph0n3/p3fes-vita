// Host test against the generated code. Build as p3fes_native_frames_test.cpp says.
#include "../p3fes_native_shadows.cpp"
#include "K_FldShadow_UpdateShadowMapTask_0x19c4b0.cpp"
#include "k_spipe_001997e0_0x1997e0.cpp"
#include "k_spipe_0019ab80_0x19ab80.cpp"
#include "k_spipe_0019a420_0x19a420.cpp"
#include "K_Assert_0x19d3f0.cpp"
#include "K_Field_Get_0x1b9120.cpp"
#include "K_FldFrame_CtlGetXGrid_0x1ad910.cpp"
#include "K_FldFrame_CtlGetZGrid_0x1ad920.cpp"
#include "K_Scene_001a0250_0x1a0250.cpp"
#include "MT_Scene_GetResListHead_0x3b5d50.cpp"
#include "MT_Scene_GetRes_0x3b5d10.cpp"
#include "RwCameraSetFarClipPlane_0x4c9db0.cpp"
#include "RwCameraSetNearClipPlane_0x4c9d70.cpp"
#include "RwCameraSetViewWindow_0x4c9f90.cpp"
#include "RwEngineGetMatrixTolerances_0x4c2cc0.cpp"
#include "RwFrameGetLTM_0x4cb2f0.cpp"
#include "RwMatrixInvert_0x4c32a0.cpp"
#include "RwMatrixOptimize_0x4c2d20.cpp"
#include "RwMatrixScale_0x4c33d0.cpp"
#include "RwMatrixTranslate_0x4c35d0.cpp"
#include "RwMatrixUpdate_0x4c2f10.cpp"
#include "RwV3dTransformPoints_0x4c6c20.cpp"
#include "k_sceneDraw_001a01c0_0x1a01c0.cpp"
#include "k_sceneDraw_001a02c0_0x1a02c0.cpp"
#include "k_sceneDraw_001a0a50_0x1a0a50.cpp"
#include "k_sceneDraw_001a0d80_0x1a0d80.cpp"
#include "kwlnGetAmbientLight_0x198560.cpp"
#include "kwlnGetDirectionalLight_0x198570.cpp"
#include "kwln_00198580_0x198580.cpp"
#include "librwcore_babintex_004c89a0_0x4c89a0.cpp"
#include "librwcore_baframe_004cb270_0x4cb270.cpp"
#include "librwcore_baframe_004cb750_0x4cb750.cpp"
#include "mdlGetColor_0x318b00.cpp"
#include "mdlGetMatrix_0x318b60.cpp"
#include "mdlSetColor_0x318ad0.cpp"
#include "resrcMngGetListHead_0x3b5430.cpp"
#include "resrcMngGetRes_0x3b54c0.cpp"
#include "vectorASMMultPoints_0x4e3f20.cpp"
#include "p3fes_guest_test.h"

using namespace p3fes_native_shadows;

constexpr uint32_t kFrom = 0x500000u, kTo = 0x50C000u, kSurface = 0x510000u, kSurfaceEnd = 0x515500u, kGrid = 0x869F60u, kSetter = 0x300000u;
bool g_nativeStates = true, g_nativeQuads = true;
uint32_t g_beginAnswer = 1u, g_wanted = 0u, g_kept3 = 0u;
Dice g_dice(9);

// Functions around see the camera, the characters and the surface as they are at that moment.
#define AROUND(SYMBOL, ADDRESS, WORDS, ANSWER) \
    void SYMBOL(uint8_t *ram, R5900Context *c, PS2Runtime *) { note(c, ADDRESS, WORDS, 0); noteMemory(ram, kFrom, kTo); noteMemory(ram, kTestGp - 0x6C00u, kTestGp - 0x6B00u); noteMemory(ram, kTestGp - 0x4BA0u, kTestGp - 0x4B90u); back(c, ANSWER); }
AROUND(MatrixOrthoNormalize_0x4c2330, 0x4c2330u, 2, 0u)
AROUND(librwcore_bamatrix_004c2fb0_0x4c2fb0, 0x4c2fb0u, 2, 0u)
AROUND(RwCameraClear_0x4c9e90, 0x4c9e90u, 3, 1u)
AROUND(RwCameraBeginUpdate_0x4c9d10, 0x4c9d10u, 1, g_beginAnswer)
AROUND(RwCameraEndUpdate_0x4c9d00, 0x4c9d00u, 1, 1u)
AROUND(mdlManager_00317a20_0x317a20, 0x317a20u, 1, 0u)
void librwcore_basync_004cf4c0_0x4cf4c0(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    note(c, 0x4cf4c0u, 1, 0);
    const uint32_t root = getRegU32(c, 4);
    noteMemory(ram, kFrom, kTo);
    ram[root + 3u] &= 0xFAu;
    std::memcpy(ram + root + 0x50u, ram + root + 0x10u, 64u);
    back(c, 0u);
}
// Triangles for the surface: some are given to the callback, which the guest code gets from the collision functions
void feed(uint8_t *ram, uint32_t who, uint32_t want)
{
    const uint32_t data = kSurface + kCount;
    if (!g_quiet)
        g_log.push_back(who);
    noteMemory(ram, kSurface + 0x5470u, kSurfaceEnd);
    set32(ram, data, at32(ram, data) + 3u * want);
    set32(ram, kSurface + kFull, want % 3u);
}
void RpClumpForAllAtomics_0x4916d0(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    note(c, 0x4916d0u, 2, 0);
    if (!g_quiet)
        g_log.push_back(at32(ram, getRegU32(c, 6))), g_log.push_back(at32(ram, getRegU32(c, 6) + 4u));
    feed(ram, 0x11u, g_wanted);
    back(c, 0u);
}
void RpCollisionWorldForAllIntersections_0x464020(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    note(c, 0x464020u, 4, 0);
    feed(ram, 0x12u, g_wanted);
    back(c, 0u);
}
void RwIm3DTransform_0x4f1ed0(uint8_t *ram, R5900Context *c, PS2Runtime *) { note(c, 0x4f1ed0u, 4, 0); noteMemory(ram, kSurface, kSurfaceEnd); back(c, g_beginAnswer); }
void RwIm3DRenderPrimitive_0x4f2150(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, 0x4f2150u, 1, 0); back(c, 1u); }
void RwIm3DEnd_0x4f1f80(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, 0x4f1f80u, 0, 0); back(c, 1u); }
void RpSkyRenderStateSet_0x4d7f60(uint8_t *, R5900Context *c, PS2Runtime *) { note(c, 2u, 2, 0); back(c, 1u); }
void setState(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    note(c, 1u, 2, 0);
    if (getRegU32(c, 4) == 1u)
        set32(ram, kTestGp - 0x4F30u, getRegU32(c, 5) ? 0x10u : 0u);
    back(c, 1u);
}
void quad(uint8_t *ram, R5900Context *c, PS2Runtime *)
{
    CHECK(getRegU32(c, 4) == 4u && getRegU32(c, 6) == 4u);
    if (!g_quiet)
    {
        g_log.push_back(3u);
        for (uint32_t i = 0; i < 4u; ++i) // place in a texture is not set by the guest, there is none
            for (uint32_t o : {0u, 4u, 8u, 32u, 36u, 40u, 44u})
                g_log.push_back(at32(ram, getRegU32(c, 5) + 64u * i + o));
    }
    back(c, 1u);
}
bool quadNow(uint8_t *, const p3fes_native_ui::Im2DVertexF (&v)[4])
{
    if (!g_nativeQuads)
        return false;
    if (!g_quiet)
    {
        g_log.push_back(3u);
        for (const auto &p : v)
            for (float f : {p.x, p.y, p.z, p.r, p.g, p.b, p.a})
                g_log.push_back(ps2FloatBits(f));
    }
    return true;
}
// Only for cases that do not happen here
void librwcore_babinmtx_004c1c50_0x4c1c50(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); }
void librwcore_babinmtx_004c1d10_0x4c1d10(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); }
void MatrixInvertGeneric_0x4c2860(uint8_t *, R5900Context *, PS2Runtime *) { std::abort(); }
void PS2Runtime::SignalException(R5900Context *, PS2Exception) { std::abort(); }
namespace p3fes_native_frame_cuts
{
bool setStateNow(uint8_t *, uint32_t state, uint32_t value)
{
    if (state == 1u || !g_nativeStates)
        return false;
    if (!g_quiet)
        g_log.insert(g_log.end(), {1u, state, value});
    return true;
}
bool setTextureNow(uint8_t *ram, uint32_t raster)
{
    if (!g_nativeStates)
        return false;
    if (!g_quiet)
        g_log.insert(g_log.end(), {1u, 1u, raster});
    set32(ram, kTestGp - 0x4F30u, raster ? 0x10u : 0u);
    return true;
}
bool setSkyStateNow(uint8_t *, uint32_t state, uint32_t value)
{
    if (g_nativeStates && !g_quiet)
        g_log.insert(g_log.end(), {2u, state, value});
    return g_nativeStates;
}
}

int main()
{
    alignas(64) static uint8_t storage[sizeof(PS2Runtime)];
    PS2Runtime &runtime = *reinterpret_cast<PS2Runtime *>(storage);
    g_code = {
        {0x19C4B0u, &K_FldShadow_UpdateShadowMapTask_0x19c4b0}, {0x1997E0u, &k_spipe_001997e0_0x1997e0}, {0x19AB80u, &k_spipe_0019ab80_0x19ab80},
        {0x19A420u, &k_spipe_0019a420_0x19a420}, {0x19D3F0u, &K_Assert_0x19d3f0}, {0x1B9120u, &K_Field_Get_0x1b9120},
        {0x1AD910u, &K_FldFrame_CtlGetXGrid_0x1ad910}, {0x1AD920u, &K_FldFrame_CtlGetZGrid_0x1ad920}, {0x1A0250u, &K_Scene_001a0250_0x1a0250},
        {0x3B5D50u, &MT_Scene_GetResListHead_0x3b5d50}, {0x3B5D10u, &MT_Scene_GetRes_0x3b5d10}, {0x4C9DB0u, &RwCameraSetFarClipPlane_0x4c9db0},
        {0x4C9D70u, &RwCameraSetNearClipPlane_0x4c9d70}, {0x4C9F90u, &RwCameraSetViewWindow_0x4c9f90}, {0x4C2CC0u, &RwEngineGetMatrixTolerances_0x4c2cc0},
        {0x4CB2F0u, &RwFrameGetLTM_0x4cb2f0}, {0x4C32A0u, &RwMatrixInvert_0x4c32a0}, {0x4C2D20u, &RwMatrixOptimize_0x4c2d20}, {0x4C33D0u, &RwMatrixScale_0x4c33d0},
        {0x4C35D0u, &RwMatrixTranslate_0x4c35d0}, {0x4C2F10u, &RwMatrixUpdate_0x4c2f10}, {0x4C6C20u, &RwV3dTransformPoints_0x4c6c20},
        {0x1A01C0u, &k_sceneDraw_001a01c0_0x1a01c0}, {0x1A02C0u, &k_sceneDraw_001a02c0_0x1a02c0}, {0x1A0A50u, &k_sceneDraw_001a0a50_0x1a0a50},
        {0x1A0D80u, &k_sceneDraw_001a0d80_0x1a0d80}, {0x198560u, &kwlnGetAmbientLight_0x198560}, {0x198570u, &kwlnGetDirectionalLight_0x198570},
        {0x198580u, &kwln_00198580_0x198580}, {0x4C89A0u, &librwcore_babintex_004c89a0_0x4c89a0}, {0x4CB270u, &librwcore_baframe_004cb270_0x4cb270},
        {0x4CB750u, &librwcore_baframe_004cb750_0x4cb750}, {0x318B00u, &mdlGetColor_0x318b00}, {0x318B60u, &mdlGetMatrix_0x318b60}, {0x318AD0u, &mdlSetColor_0x318ad0},
        {0x3B5430u, &resrcMngGetListHead_0x3b5430}, {0x3B54C0u, &resrcMngGetRes_0x3b54c0}, {0x4E3F20u, &vectorASMMultPoints_0x4e3f20},
    };
    for (const auto &[address, code] : g_code)
        slot(address) = code;
    slot(0x4C2330u) = &MatrixOrthoNormalize_0x4c2330;
    slot(0x4C2FB0u) = &librwcore_bamatrix_004c2fb0_0x4c2fb0;
    slot(0x4C9E90u) = &RwCameraClear_0x4c9e90;
    slot(0x4C9D10u) = &RwCameraBeginUpdate_0x4c9d10;
    slot(0x4C9D00u) = &RwCameraEndUpdate_0x4c9d00;
    slot(0x317A20u) = &mdlManager_00317a20_0x317a20;
    slot(0x4CF4C0u) = &librwcore_basync_004cf4c0_0x4cf4c0;
    slot(0x4916D0u) = &RpClumpForAllAtomics_0x4916d0;
    slot(0x464020u) = &RpCollisionWorldForAllIntersections_0x464020;
    slot(0x4F1ED0u) = &RwIm3DTransform_0x4f1ed0;
    slot(0x4F2150u) = &RwIm3DRenderPrimitive_0x4f2150;
    slot(0x4F1F80u) = &RwIm3DEnd_0x4f1f80;
    slot(0x4D7F60u) = &RpSkyRenderStateSet_0x4d7f60;
    slot(0x4EDBA0u) = &quad;
    slot(kSetter) = &setState;
    CHECK(install(runtime));
    p3fes_native_ui::g_sinks.im2dQuad = &quadNow;
    const auto natives = [&](bool on) {
        slot(kMap) = on ? &mapHook : g_map;
        slot(kStrip) = on ? &stripHook : g_strip;
        slot(kReceiver) = on ? &receiverHook : g_receiver;
        slot(kTriangle) = on ? &triangleHook : g_triangle;
    };
    Dice &dice = g_dice;
    std::vector<uint8_t> a(PS2_RAM_SIZE + 64u), b;
    uint8_t *ram = a.data();
    constexpr uint32_t gp = kTestGp, root = 0x500000u, lists = 0x500100u, lights = 0x500200u, task = 0x500300u;
    uint32_t next = 0u, people = 0u;
    bool plain = false;
    const auto rare = [&](uint32_t n) { return !plain && dice.pick(n) == 0u; };
    const auto take = [&](uint32_t size) { const uint32_t r = next; next += (size + 15u) & ~15u; CHECK(next < kTo); return r; };
    const auto matrix = [&](uint32_t at, float size) {
        for (uint32_t i = 0; i < 12u; ++i)
            if (i % 4u != 3u)
                setReal(ram, at + 4u * i, dice.between(-1.0f, 1.0f));
        for (uint32_t i = 0; i < 3u; ++i)
            setReal(ram, at + 0x30u + 4u * i, dice.between(-size, size));
        set32(ram, at + 0xCu, dice.any() & ~0x20003u | 3u);
    };
    const auto frame = [&] {
        const uint32_t f = take(0xB0u);
        matrix(f + 0x10u, 300.0f);
        matrix(f + 0x50u, 300.0f);
        set32(ram, f, dice.any() & 0x00FFFFFFu);
        ram[f + 3u] = static_cast<uint8_t>(rare(3) ? dice.pick(16) & ~1u : 0u);
        set32(ram, f + 0xA0u, f);
        return f;
    };
    const auto base = [&] {
        next = 0x500400u;
        for (uint32_t i = kFrom; i < kTo; i += 4u)
            set32(ram, i, dice.any());
        set32(ram, gp - 0x57B0u, root);
        const uint32_t places[]{0x15u, 0x1Cu, 0x1Du, 0x1Eu, 0x26u, 0x27u, 0x29u, 0x30u, 0x33u, 0x3Au, 0x47u, 0x4Eu, 0x4Fu, 5u};
        set32(ram, root, plain ? 0x15u : places[dice.pick(14)]);
        set32(ram, root + 4u, plain ? 0u : dice.pick(2));
        set32(ram, root + 8u, lists);
        for (uint32_t i = 0; i < 0x16u; ++i)
            set32(ram, lists + 4u * i, 0u);
        set32(ram, 0x960090u, kSetter);
        set32(ram, 0x9600A0u, 0x4EDBA0u);
        setReal(ram, 0x960088u, dice.between(1.0f, 100.0f));
        setReal(ram, 0x96008Cu, dice.between(60000.0f, 16000000.0f));
        set32(ram, 0x96012Cu, 0x96012Cu);
        set32(ram, 0x960130u, 0x96012Cu);
        set32(ram, gp - 0x43E0u, 0x100u);
        set32(ram, 0x96017Cu, 0x4E3F20u);
        set32(ram, gp - 0x4418u, 0x120u);
        for (uint32_t i = 0; i < 6u; ++i)
            setReal(ram, 0x960190u + 4u * i, 0.01f);
        set32(ram, 0x960194u, 0x20000u);
        setReal(ram, gp - 0x7F40u, dice.between(1.0f, 3.0f));
        setReal(ram, gp - 0x7DCCu, 0.05f);
        setReal(ram, gp - 0x7BA0u, 1.2f);
        set32(ram, gp - 0x6BACu, dice.any());
        set32(ram, gp - 0x6B04u, 1u);
        set32(ram, gp - 0x4B98u, 0u);
        set32(ram, gp - 0x4C1Cu, plain ? 1u : dice.pick(2));
        for (uint32_t i = 0; i < 3u; ++i)
            set32(ram, gp - 0x4C48u + 4u * i, lights + 0x40u * i);
        for (uint32_t i = 0; i < 4u; ++i)
            set32(ram, 0x678960u + 4u * i, dice.any());
        set32(ram, gp - 0x4F30u, 0u);
    };
    const auto link = [&](uint32_t kind, uint32_t thing) { // in front of its list
        set32(ram, thing + 0xF8u, at32(ram, lists + 4u * kind));
        set32(ram, lists + 4u * kind, thing);
    };
    const auto pictures = [&] {
        base();
        const uint32_t work = take(16u);
        set32(ram, task + 0x3Cu, work);
        set32(ram, work, rare(20) ? dice.pick(4) : 1u);
        for (uint32_t kind : {4u, 5u})
            if (!rare(10))
            {
                const uint32_t light = take(0x200u);
                matrix(light + 0x120u, 1.0f);
                link(kind, light);
            }
        for (uint32_t kind : {1u, 3u})
            for (uint32_t n = plain ? (kind == 1u ? 4u : 0u) : dice.pick(4); n != 0u; --n)
            {
                const uint32_t unit = take(0x200u), holder = take(0x40u), info = take(0x48u), camera = take(0x94u), model = take(0x430u);
                link(kind, unit);
                set32(ram, unit + 0x28u, (dice.any() & 0x7FFFFFFDu) | (rare(8) ? 0u : 2u) | (dice.pick(2) ? 0x80000000u : 0u));
                matrix(unit + 0x150u, 1.0f);
                set32(ram, unit + (kind == 1u ? 0x1E4u : 0x1F0u), rare(30) ? 0u : holder);
                if (at32(ram, unit + 0x1E4u) == 0u || at32(ram, unit + 0x1F0u) == 0u)
                    ram[unit + 0x28u] &= 0xFDu; // the guest code would read from nowhere
                set32(ram, holder + 0x3Cu, info);
                putHalf(ram, info + 0xAu, rare(10) ? 2u : 1u);
                set32(ram, info, rare(10) ? 0u : 1u + dice.pick(9));
                setReal(ram, info + 0x18u, dice.between(5.0f, 200.0f));
                set32(ram, info + 0x44u, camera);
                set32(ram, camera + 4u, frame());
                set32(ram, camera + 0x14u, dice.pick(4));
                set32(ram, unit + 0x128u, model);
                matrix(model, 500.0f);
                putHalf(ram, model + 0xD4u, dice.pick(3));
                putHalf(ram, model + 0xD6u, dice.pick(10));
                people = unit;
            }
        for (uint32_t kind : {4u, 5u}) // without this light only characters with their own can be done
            if (at32(ram, lists + 4u * kind) == 0u)
                for (uint32_t unit = at32(ram, lists + (kind == 4u ? 4u : 12u)); unit != 0u; unit = at32(ram, unit + 0xF8u))
                    ram[unit + 0x2Bu] |= 0x80u;
    };
    uint32_t camera = 0u, sphere = 0u, order = 0u;
    const auto surface = [&] {
        base();
        for (uint32_t i = kSurface; i < kSurfaceEnd; i += 4u)
            set32(ram, i, dice.any());
        camera = take(0x94u);
        set32(ram, camera + 4u, frame());
        setReal(ram, camera + 0x68u, dice.between(20.0f, 400.0f));
        sphere = take(16u);
        const auto room = [&](uint32_t kind) {
            const uint32_t thing = take(0x200u), field = take(0x118u);
            putHalf(ram, thing, kind << 10u | dice.pick(6));
            set32(ram, thing + 0x160u, field);
            set32(ram, field + 0x10u, dice.pick(2) ? 0u : 0x600000u + field);
            set32(ram, field + 0x14u, dice.pick(4));
            link(kind, thing);
            return thing;
        };
        room(12u);
        const uint32_t ground = room(1u);
        putHalf(ram, ground, 0x400u);
        const uint32_t control = take(0x40u), grid = take(0x40u);
        set32(ram, ground + 0x1E0u, control);
        set32(ram, control + 0x3Cu, grid);
        const uint32_t x = 1u + dice.pick(14), z = 1u + dice.pick(14);
        set32(ram, grid + 0x2Cu, x);
        set32(ram, grid + 0x30u, z);
        for (uint32_t kind : {9u, 10u})
            for (uint32_t n = 0; n < 4u; ++n)
                room(kind);
        const uint32_t cell = kGrid + (z << 8u) + (x << 4u);
        for (uint32_t o : {0x4Cu, 0x5Cu, 0x3Cu, 0x14Cu, 0u - 0xB4u})
            putHalf(ram, cell + o, dice.pick(5) ? (9u + dice.pick(2)) << 10u | dice.pick(6) : dice.pick(0x6000u));
        order = take(12u);
        set32(ram, order, sphere);
        set32(ram, order + 4u, kSurface);
        const uint32_t atomic = take(8u);
        set32(ram, order + 8u, atomic);
        set32(ram, atomic + 4u, frame());
    };
    const auto hitSome = [&] { // a triangle near the picture's middle
        const uint32_t hit = take(0x28u);
        const uint32_t f = at32(ram, at32(ram, order + 8u) + 4u);
        // simple matrices so that some of them fall into the picture
        for (uint32_t at : {f + 0x50u, kSurface + kToPicture})
            for (uint32_t i = 0; i < 16u; ++i)
                if (i != 3u)
                    setReal(ram, at + 4u * i, i % 5u == 0u ? 1.0f : dice.between(-0.2f, 0.2f));
        for (uint32_t i = 0; i < 3u; ++i)
        {
            setReal(ram, hit + 4u * i, dice.between(-1.0f, 1.0f));
            setReal(ram, kSurface + kLight + 4u * i, dice.between(-1.0f, 1.0f));
            const uint32_t corner = take(12u);
            for (uint32_t k = 0; k < 3u; ++k)
                setReal(ram, corner + 4u * k, rare(40) ? 1.0f : dice.between(-1.4f, 1.9f));
            if (rare(60))
                set32(ram, corner + 4u * dice.pick(3), dice.any());
            set32(ram, hit + 0x1Cu + 4u * i, corner);
        }
        if (plain)
            for (uint32_t i = 0; i < 3u; ++i)
                setReal(ram, hit + 4u * i, -real(ram, kSurface + kLight + 4u * i));
        set32(ram, kSurface + kCount, rare(20) ? 0x256u + dice.pick(3) : 3u * dice.pick(190));
        set32(ram, kSurface + kFade, rare(12) ? 1u : 0u);
        return hit;
    };
    base();
    b = a;
    constexpr uint32_t used[][2]{{kFrom, kTo}, {kSurface, kSurfaceEnd}, {gp - 0x8000u, gp}, {0x960000u, 0x960200u}, {0x678960u, 0x678970u}, {0x869000u, 0x86C000u},
                                 {kStackTop - 0x1000u, kStackTop}};
    unsigned long long logged = 0u;
    unsigned kinds[4]{};
    for (g_round = 0; g_round < 24000; ++g_round)
    {
        const uint32_t kind = dice.pick(4);
        ++kinds[kind];
        R5900Context start{};
        if (kind == 0u)
        {
            pictures();
            start = dice.context(kMap, {task});
        }
        else if (kind == 1u)
        {
            surface();
            g_wanted = dice.pick(4);
            start = dice.context(kReceiver, {camera, dice.pick(9) ? 0x520000u : 0u, rare(8) ? 2u : dice.pick(4) ? 1u : 0u, sphere, dice.pick(2), kSurface});
            start.f[12] = dice.between(-1.2f, 1.2f);
            start.f[13] = dice.between(1.0f, 100.0f);
        }
        else if (kind == 2u)
        {
            surface();
            start = dice.context(kTriangle, {0u, hitSome(), order});
            if (rare(20))
                ram[at32(ram, at32(ram, order + 8u) + 4u) + 3u] |= 1u;
        }
        else
        {
            base();
            start = dice.context(kStrip, {0x678960u + 4u * dice.pick(3), 0x678960u + 4u * dice.pick(4)});
            set32(ram, gp - 0x4F30u, rare(5) ? 0x10u : 0u);
        }
        g_waits = dice.pick(3) == 0u;
        g_beginAnswer = dice.pick(10) != 0u;
        g_count = dice.pick(17);
        const uint32_t count = g_count;
        for (const auto &u : used)
            std::memcpy(b.data() + u[0], ram + u[0], u[1] - u[0]);
        R5900Context x = start, y = start;
        g_nativeStates = false;
        natives(false);
        runToEnd(ram, x, &runtime, slot(start.pc));
        const auto log = g_log;
        logged += log.size();
        g_nativeStates = dice.pick(3) != 0u;
        g_nativeQuads = dice.pick(3) != 0u;
        g_count = count;
        natives(true);
        setEnabled(dice.pick(40) != 0u);
        runToEnd(b.data(), y, &runtime, slot(start.pc));
        CHECK(sameLog(log, g_log));
        CHECK(sameSaved(x, y));
        if (kind != 1u)
            CHECK(getRegU32(&x, 2) == getRegU32(&y, 2));
        const uint32_t sp = getRegU32(&start, 29);
        for (const auto &u : used)
            CHECK(sameMemory(a, b, u[0], u[1], sp));
        if (g_round % 1000 == 999)
            CHECK(sameMemory(a, b, 0u, PS2_RAM_SIZE, sp));
    }
    logCounters();
    std::printf("rounds: pictures %u, surfaces %u, triangles %u, strips %u; words written down %llu, waits %u\n", kinds[0], kinds[1], kinds[2], kinds[3], logged, g_waited);
    setEnabled(true);
    g_waits = false;
    g_quiet = plain = g_nativeStates = g_nativeQuads = true;
    g_beginAnswer = g_wanted = 1u;
    for (uint32_t kind = 0u; kind < 3u; ++kind)
    {
        R5900Context start{};
        if (kind == 0u)
        {
            pictures();
            start = dice.context(kMap, {task});
        }
        else
        {
            surface();
            start = kind == 1u ? dice.context(kReceiver, {camera, 0x520000u, 1u, sphere, 0u, kSurface}) : dice.context(kTriangle, {0u, hitSome(), order});
            start.f[12] = 1.0f;
        }
        double took[2];
        for (int on = 0; on < 2; ++on)
        {
            natives(on);
            const auto t = std::chrono::steady_clock::now();
            for (int i = 0; i < 20000; ++i)
            {
                R5900Context c = start;
                if (kind == 2u)
                    set32(ram, kSurface + kCount, 30u);
                slot(start.pc)(ram, &c, &runtime);
            }
            took[on] = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t).count() / 20000.0;
        }
        std::printf("%s: guest code %.2f us, native %.2f us (functions around it answer at once)\n", kind == 0u ? "pictures of four characters" : kind == 1u ? "one surface" : "one triangle", took[0], took[1]);
    }
    std::printf("PASS\n");
}
