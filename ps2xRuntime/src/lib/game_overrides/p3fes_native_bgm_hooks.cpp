#include "p3fes_voices.h"
#include <cstdlib>
#include "p3fes_native_bgm_hooks.h"

#include "p3fes_native_bgm.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_memory.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>

namespace p3fes_native_bgm_hooks
{
    namespace
    {
        constexpr uint32_t kBgmActive = 0x007E4430u;
        constexpr uint32_t kBgmFadeActive = 0x007E4434u;
        constexpr uint32_t kBgmCurrentId = 0x007E4438u;
        constexpr uint32_t kBgmQueued = 0x007E443Cu;
        constexpr uint32_t kBgmPreviousId = 0x007E4560u;
        constexpr uint32_t kBgmTransition = 0x007E4444u;
        constexpr uint32_t kBgmHandle = 0x007E4440u;
        constexpr uint32_t kBgmNameTable = 0x005D4014u;
        constexpr uint32_t kMaxBgmIds = 256u;

        constexpr uint32_t kPlayBgm = 0x001099D0u;
        constexpr uint32_t kStopBgm = 0x00108F70u;
        constexpr uint32_t kStopBgmFade = 0x00108FD0u;
        constexpr uint32_t kGetCurrentBgm = 0x00108E50u;
        constexpr uint32_t kGetBgmStatus = 0x001099A0u;

        // Shared ADX wrappers. Route by handle before changing either track.
        constexpr uint32_t kAdxStop = 0x0054D100u;
        constexpr uint32_t kAdxSetPause = 0x0054D118u;
        constexpr uint32_t kAdxGetPause = 0x0054D130u;
        constexpr uint32_t kAdxGetStatus = 0x0054D148u;
        constexpr uint32_t kAdxSetOutputVolume = 0x0054D1A8u;

        using GuestFunction = PS2Runtime::RecompiledFunction;

        std::unordered_map<uint32_t, GuestFunction> g_originals;
        uint64_t g_nativeStarts = 0u;
        uint64_t g_guestStartFallbacks = 0u;
        uint64_t g_nativeStops = 0u;
        uint64_t g_nativeFades = 0u;
        uint64_t g_nativeVolumeUpdates = 0u;
        uint64_t g_nativePauseUpdates = 0u;

        // All guest state changes happen on the EE worker. Backend playback
        // runs independently, but ownership changes are made only by hooks.
        bool g_nativeOwned = false;
        // Keep routing ADX calls for the BGM handle away from CRI after native
        // EOF or StopFade. Unsupported guest fallback explicitly clears it.
        bool g_nativeRoute = false;
        bool g_nativePaused = false;
        int16_t g_nativeId = -1;
        bool g_nativeVolumeKnown = false;
        float g_nativeVolume = 1.0f;

        bool readGuestU32(const uint8_t *rdram, uint32_t address, uint32_t &value)
        {
            if (!rdram || address > PS2_RAM_SIZE - sizeof(value))
                return false;
            std::memcpy(&value, rdram + address, sizeof(value));
            return true;
        }

        bool writeGuestU32(uint8_t *rdram, uint32_t address, uint32_t value)
        {
            if (!rdram || address > PS2_RAM_SIZE - sizeof(value))
                return false;
            std::memcpy(rdram + address, &value, sizeof(value));
            return true;
        }

        bool writeGuestS16(uint8_t *rdram, uint32_t address, int16_t value)
        {
            if (!rdram || address > PS2_RAM_SIZE - sizeof(value))
                return false;
            std::memcpy(rdram + address, &value, sizeof(value));
            return true;
        }

        int16_t readGuestS16(const uint8_t *rdram, uint32_t address, int16_t fallback)
        {
            int16_t value = fallback;
            if (!rdram || address > PS2_RAM_SIZE - sizeof(value))
                return fallback;
            std::memcpy(&value, rdram + address, sizeof(value));
            return value;
        }

        std::string readGuestString(const uint8_t *rdram, uint32_t address)
        {
            std::string value;
            if (!rdram || address >= PS2_RAM_SIZE)
                return value;
            for (uint32_t i = 0u; i < 128u && address + i < PS2_RAM_SIZE; ++i)
            {
                const char ch = static_cast<char>(rdram[address + i]);
                if (ch == '\0')
                    break;
                if (static_cast<unsigned char>(ch) < 0x20u || static_cast<unsigned char>(ch) > 0x7Eu)
                    return {};
                value.push_back(ch);
            }
            return value;
        }

        std::string bgmSourceName(const uint8_t *rdram, int16_t id)
        {
            if (id < 0 || static_cast<uint32_t>(id) >= kMaxBgmIds)
                return {};

            const uint32_t row = kBgmNameTable + static_cast<uint32_t>(id) * 12u;
            uint32_t nameAddress = 0u;
            if (!readGuestU32(rdram, row, nameAddress))
                return {};
            return readGuestString(rdram, nameAddress);
        }

        std::string nativePathForName(const std::string &sourceName, bool fromCvm)
        {
            const size_t slash = sourceName.find_last_of("/\\");
            std::string stem = sourceName.substr(slash == std::string::npos ? 0u : slash + 1u);
            if (const size_t dot = stem.find_last_of('.'); dot != std::string::npos)
                stem.resize(dot);

            for (char &ch : stem)
            {
                if (ch >= 'a' && ch <= 'z')
                    ch = static_cast<char>(ch - ('a' - 'A'));
                else if (!((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-'))
                    ch = '_';
            }

            if (stem.empty())
                return {};
            // Preferred source: the ADX inside the game's own BGM.CVM, decoded natively. A prepared WAV is the fallback.
#if defined(PLATFORM_VITA)
            if (fromCvm)
                return "ux0:data/p3fes/BGM.CVM|" + stem + ".ADX";
            return "ux0:data/p3fes/native_bgm/" + stem + ".wav";
#else
            if (fromCvm)
                return "BGM.CVM|" + stem + ".ADX";
            return "native_bgm/" + stem + ".wav";
#endif
        }

        void setNativeGuestState(uint8_t *rdram, int16_t id)
        {
            uint32_t wasActive = 0u;
            readGuestU32(rdram, kBgmActive, wasActive);
            const int16_t previous = wasActive ? readGuestS16(rdram, kBgmCurrentId, -1) : -1;

            writeGuestU32(rdram, kBgmFadeActive, 0u);
            writeGuestU32(rdram, kBgmActive, 1u);
            writeGuestS16(rdram, kBgmQueued, 1);
            writeGuestS16(rdram, kBgmPreviousId, previous);
            writeGuestS16(rdram, kBgmCurrentId, id);
            writeGuestS16(rdram, kBgmTransition, 0);
        }

        void clearNativeGuestState(uint8_t *rdram)
        {
            writeGuestU32(rdram, kBgmActive, 0u);
            writeGuestS16(rdram, kBgmQueued, 0);
            writeGuestS16(rdram, kBgmCurrentId, -1);
        }

        // If a track reaches EOF naturally, release native ownership and keep
        // the guest-facing state consistent with the status callers.
        bool nativeIsPlaying(uint8_t *rdram)
        {
            if (!g_nativeOwned)
                return false;
            if (p3fes_native_bgm::playing())
                return true;

            g_nativeOwned = false;
            g_nativePaused = false;
            g_nativeId = -1;
            clearNativeGuestState(rdram);
            return false;
        }

        GuestFunction originalFor(uint32_t address)
        {
            const auto found = g_originals.find(address);
            return found == g_originals.end() ? nullptr : found->second;
        }

        void callOriginal(uint32_t address, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (GuestFunction original = originalFor(address))
                original(rdram, ctx, runtime);
        }

        void returnToCaller(R5900Context *ctx)
        {
            ctx->pc = GPR_U32(ctx, 31);
        }

        namespace audio = p3fes_native_bgm::detail;
        constexpr uint32_t kEnvHandle = 0x7E4910, kFileStart = 0x54D0A0;
        bool envInstalled = false;
        struct EnvRoute
        {
            uint32_t handle = 0, address = 0;
            std::string name;
            bool stopped = false, loop = true, paused = false, ended = false;
        } env;

        float envGain(int32_t value)
        {
            return std::clamp(std::pow(10.f, value / 2000.f), 0.f, 1.f);
        }

        void envLog(const char *event, uint32_t pc)
        {
            std::fprintf(stderr, "[native-bgm] ambience %s %s handle=%08x call=%06x\n",
                         event, env.name.c_str(), env.handle, pc);
        }

        // Only the EE worker calls originals. Never enter guest code with the
        // mixer locked. Restart at the beginning on a late fallback.
        void replayEnv(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const auto route = env;
            env = {};
            auto invoke = [&](uint32_t pc, uint32_t arg) {
                auto saved = *ctx;
                ctx->pc = pc;
                SET_GPR_U32(ctx, 4, route.handle);
                SET_GPR_U32(ctx, 5, arg);
                callOriginal(pc, ram, ctx, runtime);
                *ctx = saved;
            };
            uint32_t name = route.address;
            // 1025C0 can pass a shared path buffer. Never restart another
            // sound if that buffer was reused. 532E10 copies the name before returning.
            if (readGuestString(ram, name) == route.name)
                invoke(kFileStart, name);
            else if (readGuestString(ram, kEnvHandle + 6) == route.name)
                invoke(kFileStart, kEnvHandle + 6);
            else
            {
                // Reserve scratch below the caller frame, outside the slot.
                const uint32_t sp = GPR_U32(ctx, 29);
                if (sp < 0x200 || sp > PS2_RAM_SIZE)
                    return;
                name = sp - 0x100;
                std::memcpy(ram + name, route.name.c_str(), route.name.size()+1);
                SET_GPR_U32(ctx, 29, name);
                invoke(kFileStart, name);
                SET_GPR_U32(ctx, 29, sp);
            }
            invoke(0x54D208, route.loop);
            if (route.paused)
                invoke(kAdxSetPause, 1);
        }

        constexpr uint32_t kPartition = 0x53B868, kAfsStart = 0x54D0B8, kMemoryStart = 0x54D0E8;
        bool voicesEnabled = false;
        std::array<std::string, 256> partitions;
        uint64_t guestVoices = 0;

        void partitionHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const auto id = GPR_U32(ctx, 4);
            if (voicesEnabled && ctx->pc == kPartition && id < partitions.size())
            {
                auto path = readGuestString(ram, GPR_U32(ctx, 5));
                for (char &ch : path)
                    if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
                auto name = path.substr(path.find_last_of(":/\\") + 1);
                if (name.size() >= 2 && name.substr(name.size()-2) == ";1") name.resize(name.size()-2);
                // The voice archives of DATA.CVM: three for the fights, one for each story scene. All 12,196 lines of the
                // 366 archives are ADX of the same kind (4-bit, mono, at most 17.3 s). Rebinding a partition to any other
                // archive invalidates the old mapping.
                const bool known = path.rfind("VOL:", 0) == 0 && name.size() == 11 && name[0] == 'V' &&
                                   name.compare(7, 4, ".AFS") == 0 && name.find_first_not_of("0123456789", 1) == 7;
                static std::array<bool, 256> printed{};
                if (!printed[id] || (known && partitions[id] != name))
                {
                    std::fprintf(stderr, "[native-voice] partition=%u path=%s\n", id, path.c_str());
                    printed[id] = true;
                }
                partitions[id] = known ? name : "";
            }
            callOriginal(kPartition, ram, ctx, runtime);
        }

        bool dispatchVoice(uint32_t pc, uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!voicesEnabled || !ctx || pc != ctx->pc) return false;
            const uint32_t h = GPR_U32(ctx, 4), arg = GPR_U32(ctx, 5), id = GPR_U32(ctx, 6);
            if (!h || h > PS2_RAM_SIZE - 0xc0) return false;
            unsigned index = 0;
            for (; index < 4; ++index)
            {
                uint32_t handle = 0;
                if (readGuestU32(ram, 0x7e4440 + (index + 2) * 0x134, handle) && handle == h) break;
            }
            if (index == 4) return false;
            auto field = [&](uint32_t offset) {
                uint32_t value = 0;
                readGuestU32(ram, h + offset, value);
                return value;
            };
            auto fade = [&](uint32_t offset) {
                return uint32_t(std::min(field(offset), 65535u) * uint64_t(48000) / std::max(1u, field(0xb8)));
            };
            // A file of its own on a voice slot, VOL:BOKO.ADX for one. Slot 4 plays the ambience from BGM.CVM.
            std::string single;
            if (pc == kFileStart && index != 2)
            {
                const auto path = readGuestString(ram, arg);
                if (path.size() > 8 && path.size() < 32 && path.rfind("VOL:", 0) == 0 && path.compare(path.size() - 4, 4, ".ADX") == 0 &&
                    path.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_", 4) == path.size() - 4)
                    single = path.substr(4);
            }
            if (pc == 0x54D0D0 || (pc == kFileStart && index != 2 && single.empty()))
                std::fprintf(stderr, "[native-voice] slot=%u guest mode=%x path=%s\n", index+2, pc,
                             pc == kFileStart ? readGuestString(ram, arg).c_str() : "-");
            auto &v = audio::voices.slots[index];
            std::unique_lock<std::mutex> lock(audio::ambienceMutex);
            if (v.handle != h || pc == 0x54D060 || (pc >= kFileStart && pc <= 0x54D0E8))
            {
                v.stop(0);
                v.handle = 0;
            }
            if (pc == kAfsStart || pc == kMemoryStart || !single.empty())
            {
                uint32_t ahx = 0;
                readGuestU32(ram, 0x7e4300 + (index + 2) * 0x28, ahx);
                const bool memory = pc == kMemoryStart;
                std::vector<uint8_t> copy;
                if (memory && arg && arg < PS2_RAM_SIZE)
                    copy = audio::copyMemoryLine(ram + arg, PS2_RAM_SIZE - arg, id);
                const bool invalid = memory ? copy.empty() : !single.empty() ? false :
                    (arg >= partitions.size() || partitions[arg].empty() || id > 65535);
                if (!field(0x50) || ahx || invalid || !audio::ensureAmbienceOutput() ||
                    !audio::voices.enqueue(index, h, arg, single.empty() ? id : 0u,
                                           memory ? "memory" : !single.empty() ? single : partitions[arg],
                                           envGain(int32_t(field(0xbc))), fade(0xac), std::move(copy)))
                {
                    if (memory)
                        std::fprintf(stderr, "[native-voice] slot=%u guest memory=%x index=%u header=%08x ahx=%u\n",
                                     index+2, arg, id, arg <= PS2_RAM_SIZE-4 ? unsigned(ram[arg]) | unsigned(ram[arg+1])<<8 |
                                     unsigned(ram[arg+2])<<16 | unsigned(ram[arg+3])<<24 : 0, ahx);
                    ++guestVoices;
                    return false;
                }
                if (index == 2)
                {
                    audio::ambience.stop();
                    env = {};
                }
                if (single.empty())
                {
                    writeGuestU32(ram, h + 0x30, memory ? 3 : 1);
                    writeGuestU32(ram, h + (memory ? 0x48 : 0x38), arg);
                    writeGuestU32(ram, h + (memory ? 0x4c : 0x3c), id);
                }
                else
                    writeGuestU32(ram, h + 0x30, 0);
                returnToCaller(ctx);
                return true;
            }
            if (!v.handle) return false;
            bool fallback = v.gain.failed;
            if (!fallback)
            {
                switch (pc)
                {
                case kAdxGetStatus: SET_GPR_S32(ctx, 2, v.active() ? 1 : 3); break;
                case kAdxStop: v.stop(fade(0xa8)); break;
                case kAdxSetPause: v.gain.paused = arg != 0; break;
                case kAdxGetPause: SET_GPR_U32(ctx, 2, v.gain.paused); break;
                case kAdxSetOutputVolume:
                    writeGuestU32(ram, h + 0xbc, arg);
                    v.gain.setVolume(v.level(envGain(int32_t(arg))), fade(0xb0));
                    break;
                case 0x54D208: v.gain.loop = arg != 0; break; // non-looping ADX
                case 0x54D438: v.gain.remaining = v.gain.gainFrames = 0; break;
                default: fallback = true;
                }
            }
            if (!fallback)
            {
                returnToCaller(ctx);
                return true;
            }
            // A failed asynchronous open is replayed on the EE thread at the
            // next handle call (normally SetLpFlg or the status poll).
            const bool restart = v.gain.failed || v.active();
            const auto part = v.partition, line = v.id;
            const bool loop = v.gain.loop, paused = v.gain.paused;
            v.stop(0);
            v.handle = 0;
            lock.unlock();
            if (restart)
            {
                ++guestVoices;
                auto invoke = [&](uint32_t entry, uint32_t a1) {
                    auto saved = *ctx;
                    ctx->pc = entry;
                    SET_GPR_U32(ctx, 5, a1);
                    SET_GPR_U32(ctx, 6, line);
                    callOriginal(entry, ram, ctx, runtime);
                    *ctx = saved;
                };
                if (v.name.size() > 4 && v.name.compare(v.name.size() - 4, 4, ".ADX") == 0)
                {
                    // The path buffer may hold another name by now: pass a copy below the caller's frame, as replayEnv does.
                    const uint32_t sp = GPR_U32(ctx, 29);
                    if (sp >= 0x200 && sp <= PS2_RAM_SIZE)
                    {
                        const std::string path = "VOL:" + v.name;
                        std::memcpy(ram + sp - 0x100, path.c_str(), path.size() + 1);
                        SET_GPR_U32(ctx, 29, sp - 0x100);
                        invoke(kFileStart, sp - 0x100);
                        SET_GPR_U32(ctx, 29, sp);
                    }
                }
                else
                    invoke(v.name == "memory" ? kMemoryStart : kAfsStart, part);
                if (pc != 0x54D208) invoke(0x54D208, loop);
                if (paused) invoke(kAdxSetPause, 1);
            }
            return false;
        }

        bool dispatchEnv(uint32_t pc, uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (dispatchVoice(pc, ram, ctx, runtime)) return true;
            if (!ctx || !envInstalled)
                return false;
            uint32_t handle = 0;
            if (!readGuestU32(ram, kEnvHandle, handle))
                return false;
            if (env.handle && env.handle != handle)
            {
                std::lock_guard<std::mutex> lock(audio::ambienceMutex);
                if (!env.stopped)
                {
                    audio::ambience.stop();
                    envLog("stop", pc);
                }
                env = {};
            }
            if (!handle || handle > PS2_RAM_SIZE - 0xC0 || handle != GPR_U32(ctx, 4))
                return false;
            const uint32_t arg = GPR_U32(ctx, 5);
            auto field = [&](uint32_t offset) {
                uint32_t value = 0;
                readGuestU32(ram, handle + offset, value);
                return value;
            };
            auto duration = [&](uint32_t offset) {
                return uint32_t(std::min(field(offset), 65535u) * uint64_t(48000) /
                                std::max(1u, field(0xB8)));
            };
            auto &track = audio::ambience;
            if (pc == 0x54D060 || (pc >= kFileStart && pc <= 0x54D0E8))
            {
                if (env.handle)
                {
                    std::lock_guard<std::mutex> lock(audio::ambienceMutex);
                    track.stop();
                    if (!env.stopped && !env.ended)
                        envLog("stop", pc);
                    env = {};
                }
                if (pc != kFileStart)
                    return false;
                const auto name = readGuestString(ram, arg);
                auto leaf = name.substr(name.rfind("BGM:", 0) == 0 ? 4 : 0);
                if (name.size() >= 128 || arg + name.size() >= PS2_RAM_SIZE ||
                    leaf.rfind("ENV_", 0) || leaf.size() < 9 ||
                    leaf.substr(leaf.size()-4) != ".ADX" ||
                    leaf.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_", 4) != leaf.size()-4)
                    return false;
                env = {handle, arg, name};
#if defined(PLATFORM_VITA)
                const char *path = "ux0:data/p3fes/BGM.CVM";
#else
                const char *path = "BGM.CVM";
#endif
                auto source = std::make_unique<audio::AdxStreamReader>();
                if (field(0x50) && source->open(path, leaf))
                {
                    std::lock_guard<std::mutex> lock(audio::ambienceMutex);
                    if (audio::ensureAmbienceOutput())
                    {
                        track.start(std::move(source), envGain(int32_t(field(0xBC))), duration(0xAC));
                        envLog("start", pc);
                        returnToCaller(ctx);
                        return true;
                    }
                }
                envLog("fallback", pc);
                env = {};
                return false;
            }
            if (!env.handle)
                return false;
            std::unique_lock<std::mutex> lock(audio::ambienceMutex);
            if (env.stopped && pc != kAdxGetStatus)
                return false;
            bool supported = env.stopped || !track.failed;
            if (!env.stopped && !env.ended && supported && !track.reader)
            {
                env.ended = true;
                envLog("stop", pc);
            }
            if (supported)
            {
                switch (pc)
                {
                case kAdxGetStatus:
                {
                    const int status = track.reader ? 1 : 3;
                    SET_GPR_S32(ctx, 2, status);
                    break;
                }
                case kAdxStop:
                    track.stop(duration(0xA8));
                    env.stopped = true;
                    if (!env.ended)
                        envLog("stop", pc);
                    break;
                case kAdxSetPause: track.paused = env.paused = arg != 0; break;
                case kAdxGetPause: SET_GPR_U32(ctx, 2, env.paused); break;
                case kAdxSetOutputVolume:
                    writeGuestU32(ram, handle + 0xBC, arg);
                    track.setVolume(envGain(int32_t(arg)), duration(0xB0));
                    break;
                case 0x54D208: track.loop = env.loop = arg != 0; break;
                case 0x54D438:
                    track.remaining = track.gainFrames = 0;
                    break;
                default: supported = false;
                }
            }
            if (!supported)
            {
                track.stop();
                lock.unlock();
                envLog("fallback", pc);
                if (env.ended)
                    env = {};
                else
                    replayEnv(ram, ctx, runtime);
                return false;
            }
            returnToCaller(ctx);
            return true;
        }

        template<uint32_t pc>
        void envHook(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!dispatchEnv(pc, ram, ctx, runtime))
                callOriginal(pc, ram, ctx, runtime);
        }

        void playBgmHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!ctx)
                return;

            const int16_t id = static_cast<int16_t>(GPR_U32(ctx, 4));
            const std::string sourceName = bgmSourceName(rdram, id);
            std::fprintf(stderr, "[native-bgm] request id=%d source=%s ra=%08X\n",
                         static_cast<int>(id), sourceName.empty() ? "<unknown>" : sourceName.c_str(),
                         GPR_U32(ctx, 31));

            uint32_t guestActive = 0u;
            readGuestU32(rdram, kBgmActive, guestActive);
            const int16_t guestId = readGuestS16(rdram, kBgmCurrentId, -1);

            // A guest-owned track stays guest-owned until its own Stop call.
            // This avoids abruptly switching audio backends during transitions.
            if (!g_nativeOwned && guestActive != 0u)
            {
                ++g_guestStartFallbacks;
                callOriginal(kPlayBgm, rdram, ctx, runtime);
                return;
            }

            if (g_nativeOwned && guestActive != 0u && guestId == id && nativeIsPlaying(rdram))
            {
                returnToCaller(ctx);
                return;
            }

            std::string path = nativePathForName(sourceName, true);
            if (!path.empty())
            {
                if (g_nativeVolumeKnown)
                    p3fes_native_bgm::setVolume(g_nativeVolume);
            }
            bool nativeStarted = !path.empty() && p3fes_native_bgm::start(path);
            if (!nativeStarted && !path.empty())
            {
                path = nativePathForName(sourceName, false);
                nativeStarted = p3fes_native_bgm::start(path);
            }
            if (nativeStarted)
            {
                g_nativeOwned = true;
                g_nativeRoute = true;
                g_nativePaused = false;
                g_nativeId = id;
                setNativeGuestState(rdram, id);
                ++g_nativeStarts;
                std::fprintf(stderr, "[native-bgm] started id=%d path=%s volume=%.5f\n",
                             static_cast<int>(id), path.c_str(), g_nativeVolume);
                returnToCaller(ctx);
                return;
            }

            std::fprintf(stderr, "[native-bgm] unavailable id=%d path=%s; using guest audio\n",
                         static_cast<int>(id), path.empty() ? "<invalid>" : path.c_str());
            if (g_nativeRoute)
            {
                // A failed replacement must not leave the old native stream
                // playing underneath the guest fallback.
                p3fes_native_bgm::stop();
                g_nativeOwned = false;
                g_nativeRoute = false;
                g_nativePaused = false;
                g_nativeId = -1;
                clearNativeGuestState(rdram);
            }
            ++g_guestStartFallbacks;
            callOriginal(kPlayBgm, rdram, ctx, runtime);
        }

        void stopBgmHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!ctx)
                return;
            if (g_nativeRoute)
            {
                if (g_nativeOwned)
                    p3fes_native_bgm::stop();
                g_nativeOwned = false;
                g_nativePaused = false;
                g_nativeId = -1;
                clearNativeGuestState(rdram);
                ++g_nativeStops;
                returnToCaller(ctx);
                return;
            }
            callOriginal(kStopBgm, rdram, ctx, runtime);
        }

        void stopBgmFadeHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!ctx)
                return;
            if (g_nativeRoute)
            {
                // Current mapping assumes the guest fade value is in 60 Hz
                // update ticks; generated callers use values such as 10, 30,
                // 60 and 90. The guest-side +0xA8 consumer/frequency still
                // needs confirmation. Preserve the visible stop state now
                // while the native stream fades asynchronously.
                const int32_t ticks = static_cast<int16_t>(GPR_U32(ctx, 4));
                const float seconds = std::max(0.0f, static_cast<float>(ticks) / 60.0f);
                if (g_nativeOwned)
                    p3fes_native_bgm::fadeOut(seconds);
                clearNativeGuestState(rdram);
                ++g_nativeFades;
                returnToCaller(ctx);
                return;
            }
            callOriginal(kStopBgmFade, rdram, ctx, runtime);
        }

        void getCurrentBgmHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!ctx)
                return;
            if (g_nativeRoute)
            {
                const bool playing = nativeIsPlaying(rdram);
                uint32_t active = 0u;
                readGuestU32(rdram, kBgmActive, active);
                SET_GPR_S32(ctx, 2, playing && active ? g_nativeId : -1);
                returnToCaller(ctx);
                return;
            }
            callOriginal(kGetCurrentBgm, rdram, ctx, runtime);
        }

        void getBgmStatusHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!ctx)
                return;
            if (g_nativeRoute)
            {
                const bool playing = nativeIsPlaying(rdram);
                uint32_t active = 0u;
                readGuestU32(rdram, kBgmActive, active);
                SET_GPR_S32(ctx, 2, playing && active ? g_nativeId : -1);
                returnToCaller(ctx);
                return;
            }
            callOriginal(kGetBgmStatus, rdram, ctx, runtime);
        }

        bool isNativeBgmHandle(const uint8_t *rdram, const R5900Context *ctx)
        {
            uint32_t handle = 0u;
            return g_nativeRoute && ctx && readGuestU32(rdram, kBgmHandle, handle) &&
                   handle != 0u && GPR_U32(ctx, 4) == handle;
        }

        void adxStopHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (dispatchEnv(kAdxStop, rdram, ctx, runtime))
                return;
            if (!ctx)
                return;
            if (isNativeBgmHandle(rdram, ctx))
            {
                if (g_nativeOwned)
                    p3fes_native_bgm::stop();
                g_nativeOwned = false;
                g_nativePaused = false;
                g_nativeId = -1;
                clearNativeGuestState(rdram);
                ++g_nativeStops;
                returnToCaller(ctx);
                return;
            }
            callOriginal(kAdxStop, rdram, ctx, runtime);
        }

        void adxSetPauseHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (dispatchEnv(kAdxSetPause, rdram, ctx, runtime))
                return;
            if (!ctx)
                return;
            if (isNativeBgmHandle(rdram, ctx))
            {
                g_nativePaused = GPR_U32(ctx, 5) != 0u;
                if (g_nativeOwned)
                    p3fes_native_bgm::pause(g_nativePaused);
                ++g_nativePauseUpdates;
                returnToCaller(ctx);
                return;
            }
            callOriginal(kAdxSetPause, rdram, ctx, runtime);
        }

        void adxGetPauseHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (dispatchEnv(kAdxGetPause, rdram, ctx, runtime))
                return;
            if (!ctx)
                return;
            if (isNativeBgmHandle(rdram, ctx))
            {
                SET_GPR_S32(ctx, 2, g_nativePaused ? 1 : 0);
                returnToCaller(ctx);
                return;
            }
            callOriginal(kAdxGetPause, rdram, ctx, runtime);
        }

        void adxGetStatusHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (dispatchEnv(kAdxGetStatus, rdram, ctx, runtime))
                return;
            if (!ctx)
                return;
            if (isNativeBgmHandle(rdram, ctx))
            {
                // ACSSND status 3 is the terminal/stopped state checked by
                // H_Snd_00109180; 1 is the active state.
                SET_GPR_S32(ctx, 2, nativeIsPlaying(rdram) ? 1 : 3);
                returnToCaller(ctx);
                return;
            }
            callOriginal(kAdxGetStatus, rdram, ctx, runtime);
        }

        void adxSetOutputVolumeHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (dispatchEnv(kAdxSetOutputVolume, rdram, ctx, runtime))
                return;
            if (!ctx)
                return;
            uint32_t bgmHandle = 0u;
            const bool isBgmHandle = readGuestU32(rdram, kBgmHandle, bgmHandle) &&
                                     bgmHandle != 0u && GPR_U32(ctx, 4) == bgmHandle;
            if (isBgmHandle)
            {
                // ACSSND output volume is in hundredths of a decibel (mB).
                const float millibels = static_cast<float>(GPR_S32(ctx, 5));
                const float linear = std::clamp(std::pow(10.0f, millibels / 2000.0f), 0.0f, 1.0f);
                g_nativeVolume = linear;
                g_nativeVolumeKnown = true;
                if (g_nativeRoute)
                {
                    p3fes_native_bgm::setVolume(linear);
                // ACSSND_SetOutVol stores the requested mB in handle+0xBC
                // before submitting its driver command. Preserve that public
                // context state without sending another IOP audio command.
                const uint32_t handle = GPR_U32(ctx, 4);
                if (handle <= PS2_RAM_SIZE - 0xC0u)
                    writeGuestU32(rdram, handle + 0xBCu, GPR_U32(ctx, 5));
                    ++g_nativeVolumeUpdates;
                    returnToCaller(ctx);
                    return;
                }
            }
            callOriginal(kAdxSetOutputVolume, rdram, ctx, runtime);
        }

        struct HookSpec
        {
            uint32_t address;
            GuestFunction wrapper;
        };

        // Simple fade parameter setters/getters (54D220..54D2F8) operate
        // directly on handle fields. Leave those in the guest. Requests for
        // driver objects or per-track controls require a real guest stream.
        constexpr HookSpec kHooks[] = {
            {0x54D060, &envHook<0x54D060>},
            {0x54D0A0, &envHook<0x54D0A0>},
            {0x54D0B8, &envHook<0x54D0B8>},
            {0x54D0D0, &envHook<0x54D0D0>},
            {0x54D0E8, &envHook<0x54D0E8>},
            {0x54D1D8, &envHook<0x54D1D8>},
            {0x54D208, &envHook<0x54D208>},
            {0x54D328, &envHook<0x54D328>},
            {0x54D340, &envHook<0x54D340>},
            {0x54D378, &envHook<0x54D378>},
            {0x54D390, &envHook<0x54D390>},
            {0x54D3A8, &envHook<0x54D3A8>},
            {0x54D3C0, &envHook<0x54D3C0>},
            {0x54D3D8, &envHook<0x54D3D8>},
            {0x54D3F0, &envHook<0x54D3F0>},
            {0x54D408, &envHook<0x54D408>},
            {0x54D420, &envHook<0x54D420>},
            {0x54D438, &envHook<0x54D438>},

            {kPlayBgm, &playBgmHook},
            {kStopBgm, &stopBgmHook},
            {kStopBgmFade, &stopBgmFadeHook},
            {kGetCurrentBgm, &getCurrentBgmHook},
            {kGetBgmStatus, &getBgmStatusHook},
            {kAdxStop, &adxStopHook},
            {kAdxSetPause, &adxSetPauseHook},
            {kAdxGetPause, &adxGetPauseHook},
            {kAdxGetStatus, &adxGetStatusHook},
            {kAdxSetOutputVolume, &adxSetOutputVolumeHook},
        };
    }

    bool install(PS2Runtime &runtime)
    {
        bool allInstalled = true;
        for (const HookSpec &spec : kHooks)
        {
            GuestFunction current = runtime.lookupFunction(spec.address);
            if (!current)
            {
                allInstalled = false;
                continue;
            }

            if (current == spec.wrapper)
            {
                if (g_originals.find(spec.address) == g_originals.end())
                    allInstalled = false;
                continue;
            }

            g_originals[spec.address] = current;
            if (!runtime.replaceFunction(spec.address, spec.wrapper))
                allInstalled = false;
        }
        const char *enabled = std::getenv("P3FES_NATIVE_AMBIENCE");
        envInstalled = allInstalled && (!enabled || *enabled != '0');
        const char *voices = std::getenv("P3FES_NATIVE_VOICES");
        voicesEnabled = allInstalled && (!voices || *voices != '0');
        if (voicesEnabled)
        {
            auto original = runtime.lookupFunction(kPartition);
            if (original && original != partitionHook)
            {
                g_originals[kPartition] = original;
                voicesEnabled = runtime.replaceFunction(kPartition, partitionHook);
            }
            else voicesEnabled = original == partitionHook;
        }
        return allInstalled;
    }

    Counters counters()
    {
        return {
            g_nativeStarts,
            g_guestStartFallbacks,
            g_nativeStops,
            g_nativeFades,
            g_nativeVolumeUpdates,
            g_nativePauseUpdates,
        };
    }

    void resetCounters()
    {
        g_nativeStarts = 0u;
        g_guestStartFallbacks = 0u;
        g_nativeStops = 0u;
        g_nativeFades = 0u;
        g_nativeVolumeUpdates = 0u;
        g_nativePauseUpdates = 0u;
    }

    void logCounters()
    {
        if (voicesEnabled)
        {
            std::unique_lock<std::mutex> lock(audio::ambienceMutex);
            const auto started = audio::voices.started, ended = audio::voices.ended, failed = audio::voices.failed;
            lock.unlock();
            std::fprintf(stderr, "[native-voice] native=%llu guest=%llu ended=%llu failed=%llu\n",
                         (unsigned long long)started, (unsigned long long)guestVoices,
                         (unsigned long long)ended, (unsigned long long)failed);
        }
        const Counters value = counters();
        std::fprintf(stderr,
                     "[native-bgm] starts=%llu guest-fallbacks=%llu stops=%llu fades=%llu volume=%llu pause=%llu owner=%u id=%d paused=%u\n",
                     static_cast<unsigned long long>(value.nativeStarts),
                     static_cast<unsigned long long>(value.guestStartFallbacks),
                     static_cast<unsigned long long>(value.nativeStops),
                     static_cast<unsigned long long>(value.nativeFades),
                     static_cast<unsigned long long>(value.nativeVolumeUpdates),
                     static_cast<unsigned long long>(value.nativePauseUpdates),
                     g_nativeOwned ? 1u : 0u, static_cast<int>(g_nativeId),
                     g_nativePaused ? 1u : 0u);
    }
}
