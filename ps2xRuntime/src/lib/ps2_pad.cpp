#include <algorithm>
#include <atomic>
#include <cmath>
#include "runtime/ps2_pad.h"
#include "ps2_host_backend.h"
#include <cstring>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <vector>

std::atomic<Ps2PadFilter> g_ps2PadFilter{nullptr};

extern uint64_t g_path3TraceVsync; // the current vsync count (ps2_memory.cpp)

namespace
{
    constexpr uint8_t kPadAnalogMarker = 0x73;
    constexpr uint8_t kPadStickCenter = 0x80;

    constexpr uint16_t PAD_LEFT = 0x0080u;
    constexpr uint16_t PAD_DOWN = 0x0040u;
    constexpr uint16_t PAD_RIGHT = 0x0020u;
    constexpr uint16_t PAD_UP = 0x0010u;
    constexpr uint16_t PAD_START = 0x0008u;
    constexpr uint16_t PAD_R3 = 0x0004u;
    constexpr uint16_t PAD_L3 = 0x0002u;
    constexpr uint16_t PAD_SELECT = 0x0001u;
    constexpr uint16_t PAD_SQUARE = 0x8000u;
    constexpr uint16_t PAD_CROSS = 0x4000u;
    constexpr uint16_t PAD_CIRCLE = 0x2000u;
    constexpr uint16_t PAD_TRIANGLE = 0x1000u;
    constexpr uint16_t PAD_R1 = 0x0800u;
    constexpr uint16_t PAD_L1 = 0x0400u;
    constexpr uint16_t PAD_R2 = 0x0200u;
    constexpr uint16_t PAD_L2 = 0x0100u;
}


namespace
{
    // Debug/test aid: PS2X_PAD_SCRIPT="sec:BUTTON[:dur],..." presses buttons at
    // fixed times (seconds since the first pad read), e.g. "30:LEFT,31:CROSS:0.5".
    struct ScriptedPress
    {
        double start = 0.0;
        double duration = 0.25;
        uint32_t mask = 0u; // PAD_* bits; bits 16-19 push the left stick up/down/left/right
    };

    uint32_t scriptButtonMask(const std::string &name)
    {
        static const struct { const char *n; uint32_t m; } kNames[] = {
            {"LSUP", 0x10000u}, {"LSDOWN", 0x20000u}, {"LSLEFT", 0x40000u}, {"LSRIGHT", 0x80000u},
            {"LEFT", 0x0080u}, {"DOWN", 0x0040u}, {"RIGHT", 0x0020u}, {"UP", 0x0010u},
            {"START", 0x0008u}, {"R3", 0x0004u}, {"L3", 0x0002u}, {"SELECT", 0x0001u},
            {"SQUARE", 0x8000u}, {"CROSS", 0x4000u}, {"CIRCLE", 0x2000u}, {"TRIANGLE", 0x1000u},
            {"R1", 0x0800u}, {"L1", 0x0400u}, {"R2", 0x0200u}, {"L2", 0x0100u}};
        for (const auto &entry : kNames)
            if (name == entry.n)
                return entry.m;
        return 0u;
    }

    const std::vector<ScriptedPress> &padScript()
    {
        static const std::vector<ScriptedPress> script = []()
        {
            std::vector<ScriptedPress> out;
            const char *env = std::getenv("PS2X_PAD_SCRIPT");
            if (!env || !*env)
                return out;
            std::string all(env);
            size_t pos = 0u;
            while (pos <= all.size())
            {
                const size_t comma = all.find(',', pos);
                const std::string item = all.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
                const size_t c1 = item.find(':');
                if (c1 != std::string::npos)
                {
                    ScriptedPress press;
                    press.start = std::atof(item.substr(0, c1).c_str());
                    const size_t c2 = item.find(':', c1 + 1u);
                    press.mask = scriptButtonMask(item.substr(c1 + 1u, c2 == std::string::npos ? std::string::npos : c2 - c1 - 1u));
                    if (c2 != std::string::npos)
                        press.duration = std::atof(item.substr(c2 + 1u).c_str());
                    if (press.mask != 0u)
                        out.push_back(press);
                }
                if (comma == std::string::npos)
                    break;
                pos = comma + 1u;
            }
            std::fprintf(stderr, "[pad-script] %zu scripted presses loaded\n", out.size());
            return out;
        }();
        return script;
    }

    // Buttons pressed by a live request of the test tools (ps2PadPress): one press at a time, and cross again and again
    std::atomic<uint32_t> g_botPad{0u}; // what the story bot holds
    std::atomic<uint32_t> g_livePress{0u};
    std::atomic<int64_t> g_livePressUntil{0}, g_autoCrossUntil{0};
    int64_t pressClock()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    uint32_t livePressedMask()
    {
        if (const uint32_t bot = g_botPad.load(std::memory_order_relaxed))
            return bot;
        const int64_t until = g_livePressUntil.load(std::memory_order_relaxed), cross = g_autoCrossUntil.load(std::memory_order_relaxed);
        if (until == 0 && cross == 0)
            return 0u;
        const int64_t now = pressClock();
        return (now < until ? g_livePress.load(std::memory_order_relaxed) : 0u) | (now < cross && now % 1200 < 200 ? 0x4000u : 0u);
    }

    uint32_t scriptedPressedMask()
    {
        if (const uint32_t live = livePressedMask())
            return live;
        const auto &script = padScript();
        if (script.empty())
            return 0u;
        // PS2X_PAD_SCRIPT_CLOCK=fields: times count emulated time (vsyncs / 59.94) instead of wall time, so a
        // script hits the same game moment however fast the host runs.
        static const bool fieldClock = [] { const char *v = std::getenv("PS2X_PAD_SCRIPT_CLOCK"); return v && std::string(v) == "fields"; }();
        static const auto t0 = std::chrono::steady_clock::now();
        const double now = fieldClock ? static_cast<double>(g_path3TraceVsync) * 1001.0 / 60000.0
                                      : std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        uint32_t mask = 0u;
        for (const ScriptedPress &press : script)
        {
            if (now >= press.start && now < press.start + press.duration)
                mask |= press.mask;
        }
        return mask;
    }
}

namespace
{
    // First connected gamepad (some systems expose a virtual device at index 0).
    int activeGamepad()
    {
        for (int i = 0; i < 4; ++i)
            if (IsGamepadAvailable(i))
                return i;
        return -1;
    }

    float stickDeadzone()
    {
        static const float value = []()
        {
            const char *env = std::getenv("PS2X_PAD_DEADZONE");
            // The Vita's sticks do not return to an exact centre after being moved (they can rest a
            // good 20 % off), which kept the camera turning and the character drifting with 0.15.
#if defined(PLATFORM_VITA)
            constexpr float kDefault = 0.28f;
#else
            constexpr float kDefault = 0.15f;
#endif
            const float v = env ? static_cast<float>(std::atof(env)) : kDefault;
            return (v >= 0.0f && v < 0.9f) ? v : kDefault;
        }();
        return value;
    }

    // Converts one stick. The dead zone applies to the tilt, not to each axis: cutting the axes apart weakened the
    // diagonals, and a stick that reaches a little less in one of them made the character walk there. Full tilt counts
    // from kFullTilt on, because worn sticks do not reach the edge in every direction. Full tilt then goes past the
    // circle an axis can hold, as a PS2 stick does: P3FES (K_VPad_UpdateTask 0x1E05B0) zeroes an axis within 48 of the
    // centre and runs only if the rest is at least 125 long, so a plain circle walks 10 to 22 degrees off each axis.
    void stickBytes(float x, float y, uint8_t &outX, uint8_t &outY)
    {
        constexpr float kFullTilt = 0.85f;
        constexpr float kReach = 140.0f;
        const float dz = stickDeadzone();
        const float tilt = std::sqrt(x * x + y * y);
        outX = outY = kPadStickCenter;
        if (tilt <= dz)
            return;
        const float full = dz < kFullTilt ? kFullTilt : 1.0f;
        const float strength = std::min((tilt - dz) / std::max(full - dz, 0.01f), 1.0f) * kReach / tilt;
        const auto byte = [strength](float axis) {
            return static_cast<uint8_t>(128 + std::lround(std::clamp(axis * strength, -127.0f, 127.0f)));
        };
        outX = byte(x);
        outY = byte(y);
    }
}

namespace
{
    // Buttons (PAD_* bits, set = pressed) and sticks (RX, RY, LX, LY) of the host controller and keyboard now.
    uint16_t hostPressedMask(uint8_t sticks[4])
    {
        uint16_t pressed = 0u;
        const int gamepad = activeGamepad();

        if (gamepad >= 0)
        {
            static const struct { int button; uint16_t mask; } kButtons[] = {
                {GAMEPAD_BUTTON_LEFT_FACE_UP, PAD_UP},
                {GAMEPAD_BUTTON_LEFT_FACE_DOWN, PAD_DOWN},
                {GAMEPAD_BUTTON_LEFT_FACE_LEFT, PAD_LEFT},
                {GAMEPAD_BUTTON_LEFT_FACE_RIGHT, PAD_RIGHT},
                {GAMEPAD_BUTTON_RIGHT_FACE_DOWN, PAD_CROSS},
                {GAMEPAD_BUTTON_RIGHT_FACE_RIGHT, PAD_CIRCLE},
                {GAMEPAD_BUTTON_RIGHT_FACE_LEFT, PAD_SQUARE},
                {GAMEPAD_BUTTON_RIGHT_FACE_UP, PAD_TRIANGLE},
                {GAMEPAD_BUTTON_LEFT_TRIGGER_1, PAD_L1},
                {GAMEPAD_BUTTON_RIGHT_TRIGGER_1, PAD_R1},
                {GAMEPAD_BUTTON_LEFT_TRIGGER_2, PAD_L2},
                {GAMEPAD_BUTTON_RIGHT_TRIGGER_2, PAD_R2},
                {GAMEPAD_BUTTON_MIDDLE_RIGHT, PAD_START},
                {GAMEPAD_BUTTON_MIDDLE_LEFT, PAD_SELECT},
                {GAMEPAD_BUTTON_LEFT_THUMB, PAD_L3},
                {GAMEPAD_BUTTON_RIGHT_THUMB, PAD_R3},
            };
            for (const auto &entry : kButtons)
                if (IsGamepadButtonDown(gamepad, entry.button))
                    pressed |= entry.mask;

            // Analog triggers also count as L2/R2 on backends that only report the axis.
            if (GetGamepadAxisMovement(gamepad, GAMEPAD_AXIS_LEFT_TRIGGER) > 0.3f)
                pressed |= PAD_L2;
            if (GetGamepadAxisMovement(gamepad, GAMEPAD_AXIS_RIGHT_TRIGGER) > 0.3f)
                pressed |= PAD_R2;

            stickBytes(GetGamepadAxisMovement(gamepad, GAMEPAD_AXIS_LEFT_X),
                       GetGamepadAxisMovement(gamepad, GAMEPAD_AXIS_LEFT_Y), sticks[2], sticks[3]);
            stickBytes(GetGamepadAxisMovement(gamepad, GAMEPAD_AXIS_RIGHT_X),
                       GetGamepadAxisMovement(gamepad, GAMEPAD_AXIS_RIGHT_Y), sticks[0], sticks[1]);
        }

        // Keyboard always works, also alongside a controller.
        static const struct { int key; uint16_t mask; } kKeys[] = {
            {KEY_UP, PAD_UP}, {KEY_W, PAD_UP},
            {KEY_DOWN, PAD_DOWN}, {KEY_S, PAD_DOWN},
            {KEY_LEFT, PAD_LEFT}, {KEY_A, PAD_LEFT},
            {KEY_RIGHT, PAD_RIGHT}, {KEY_D, PAD_RIGHT},
            {KEY_X, PAD_CROSS}, {KEY_SPACE, PAD_CROSS}, {KEY_K, PAD_CROSS},
            {KEY_C, PAD_CIRCLE}, {KEY_ESCAPE, PAD_CIRCLE}, {KEY_L, PAD_CIRCLE},
            {KEY_Z, PAD_SQUARE}, {KEY_KP_0, PAD_SQUARE}, {KEY_J, PAD_SQUARE},
            {KEY_V, PAD_TRIANGLE}, {KEY_KP_1, PAD_TRIANGLE}, {KEY_I, PAD_TRIANGLE},
            {KEY_Q, PAD_L1}, {KEY_E, PAD_R1},
            {KEY_LEFT_SHIFT, PAD_L2}, {KEY_RIGHT_SHIFT, PAD_R2},
            {KEY_ENTER, PAD_START}, {KEY_TAB, PAD_SELECT},
            {KEY_ONE, PAD_L3}, {KEY_THREE, PAD_R3},
        };
        for (const auto &entry : kKeys)
            if (IsKeyDown(entry.key))
                pressed |= entry.mask;

        return pressed;
    }

    std::atomic<uint16_t> g_latchedButtons{0u};
}

// Live requests `press` and `auto` (p3fes_debug_warp.cpp): a button by its script name for some milliseconds, or cross every
// 1.2 seconds for some seconds. False: no such button.
bool ps2PadPress(const char *name, int milliseconds)
{
    const uint32_t mask = scriptButtonMask(name);
    if (mask == 0u)
        return false;
    g_livePress.store(mask, std::memory_order_relaxed);
    g_livePressUntil.store(pressClock() + milliseconds, std::memory_order_relaxed);
    return true;
}
void ps2PadBot(uint32_t buttons) // what the story bot holds now (p3fes_story_bot::Button)
{
    static constexpr const char *kNames[] = {"CROSS", "DOWN", "LEFT", "CIRCLE", "UP", "RIGHT", "TRIANGLE", "SQUARE", "START"};
    uint32_t mask = 0u;
    for (uint32_t i = 0u; buttons >> i != 0u && i < std::size(kNames); ++i)
        mask |= buttons >> i & 1u ? scriptButtonMask(kNames[i]) : 0u;
    g_botPad.store(mask, std::memory_order_relaxed);
}
void ps2PadAutoCross(int seconds)
{
    g_autoCrossUntil.store(seconds > 0 ? pressClock() + 1000 * static_cast<int64_t>(seconds) : 0, std::memory_order_relaxed);
}

// Called once per host frame on the window thread (ps2_runtime.cpp): remembers every button seen down until the game's
// next pad read, so a tap shorter than the game's polling interval (when emulation runs slow) is not lost.
void ps2PadLatchHostInput()
{
    uint8_t sticks[4] = {kPadStickCenter, kPadStickCenter, kPadStickCenter, kPadStickCenter};
    const uint16_t pressed = hostPressedMask(sticks);
    if (pressed != 0u)
        g_latchedButtons.fetch_or(pressed, std::memory_order_relaxed);
}

bool PSPadBackend::readState(int /*port*/, int /*slot*/, uint8_t *data, size_t size)
{
    if (!data || size < 32)
        return false;

    std::memset(data, 0, 32);
    data[0] = 0x01;
    data[1] = kPadAnalogMarker;
    data[2] = 0xFF;
    data[3] = 0xFF;
    data[4] = data[5] = data[6] = data[7] = kPadStickCenter;

    uint8_t sticks[4] = {kPadStickCenter, kPadStickCenter, kPadStickCenter, kPadStickCenter};
    uint16_t pressed = hostPressedMask(sticks);
    // Presses seen by the window loop since the last read count once even if already released.
    pressed |= g_latchedButtons.exchange(0u, std::memory_order_relaxed);
    data[4] = sticks[0];
    data[5] = sticks[1];
    data[6] = sticks[2];
    data[7] = sticks[3];

    const uint32_t scripted = scriptedPressedMask();
    pressed |= static_cast<uint16_t>(scripted);
    if (scripted & 0x10000u) data[7] = 0x00u;
    if (scripted & 0x20000u) data[7] = 0xFFu;
    if (scripted & 0x40000u) data[6] = 0x00u;
    if (scripted & 0x80000u) data[6] = 0xFFu;
    if (const Ps2PadFilter filter = g_ps2PadFilter.load(std::memory_order_acquire); filter && filter(pressed))
    {
        pressed = 0u;
        data[4] = data[5] = data[6] = data[7] = kPadStickCenter;
    }
    const uint16_t btns = static_cast<uint16_t>(~pressed);

    data[2] = static_cast<uint8_t>(btns & 0xFF);
    data[3] = static_cast<uint8_t>(btns >> 8);

    // DualShock 2 pressure bytes (right, left, up, down, triangle, circle,
    // cross, square, L1, R1, L2, R2): digital inputs report full pressure.
    static constexpr uint16_t kPressureOrder[12] = {PAD_RIGHT, PAD_LEFT, PAD_UP, PAD_DOWN,
                                                   PAD_TRIANGLE, PAD_CIRCLE, PAD_CROSS, PAD_SQUARE,
                                                   PAD_L1, PAD_R1, PAD_L2, PAD_R2};
    for (int i = 0; i < 12; ++i)
        data[8 + i] = (pressed & kPressureOrder[i]) ? 0xFFu : 0x00u;
    return true;
}
