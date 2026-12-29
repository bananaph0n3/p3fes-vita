#include "p3fes_native_movie.h"
#include "p3fes_debug_warp.h"

#if defined(PLATFORM_VITA)
#include "p3fes_adx_stream.h"
#include "p3fes_disc_films.h"
#include "p3fes_movie_watchdog.h"
#include <raylib.h>
#include <vitaGL.h>
#include <psp2/avplayer.h>
#include <psp2/audioout.h>
#include <psp2/ctrl.h>
#include <psp2/gxm.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/sysmodule.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#define PL_MPEG_IMPLEMENTATION
#include "pl_mpeg_fast.h"

extern "C" void ps2x_vita_pause_game_audio(int paused);
std::recursive_mutex &ps2xVitaGlMutex();

namespace p3fes_native_movie
{
namespace
{
constexpr unsigned kBuffers = 5;
std::atomic<Status> g_status{Status::Idle};
std::atomic<bool> g_cancel{false}, g_audioRunning{false};
std::mutex g_requestMutex, g_decoderMutex;
std::mutex g_frameMutex;
std::unordered_map<void *, SceUID> g_frameBlocks;
unsigned g_frameAllocations = 0, g_frameFrees = 0;
Film g_film;
Film g_requested;
std::atomic<bool> g_soundRunning{false};
bool g_ownSound = false;         // an .mp4 of earlier versions, with its sound inside
std::atomic<bool> g_soundMayStart{false}; // with the first picture
std::atomic<uint64_t> g_soundFrames{0};
SceAvPlayerHandle g_player = 0;
std::thread g_audioThread;
std::array<GLuint, kBuffers> g_textures{};
std::array<SceGxmTexture *, kBuffers> g_descriptors{};
std::array<void *, kBuffers> g_ownedPixels{};
unsigned g_textureIndex = 0;
uint64_t g_started = 0, g_firstFrame = 0, g_draws = 0;
MovieWatchdog g_watchdog;
uint32_t g_previousButtons = 0;

void *allocate(void *, uint32_t alignment, uint32_t size)
{
    return size ? memalign(std::max(8u, alignment), size) : nullptr;
}
void deallocate(void *, void *memory) { std::free(memory); }

// AVPlayer's decoder needs physically contiguous frame memory. The host shim
// leaves a separate reserve for it instead of giving all PHYCONT to vitaGL.
void *allocateFrame(void *, uint32_t requestedAlignment, uint32_t size)
{
    constexpr uint32_t alignment = 1024u * 1024u;
    if (!size || size > 16u * alignment || requestedAlignment > alignment)
    {
        std::fprintf(stderr, "[native-movie] frame alloc rejected size=%u align=%u\n", size, requestedAlignment);
        return nullptr;
    }
    const uint32_t bytes = (size + alignment - 1u) & ~(alignment - 1u);
    const SceUID block = sceKernelAllocMemBlock("p3fes-video", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW, bytes, nullptr);
    if (block < 0)
    {
        std::fprintf(stderr, "[native-movie] frame alloc failed size=%u align=%u bytes=%u error=0x%08X\n",
                     size, requestedAlignment, bytes, static_cast<unsigned>(block));
        return nullptr;
    }
    void *memory = nullptr;
    int mapped = 0;
    if (sceKernelGetMemBlockBase(block, &memory) < 0 ||
        (mapped = sceGxmMapMemory(memory, bytes, SCE_GXM_MEMORY_ATTRIB_RW)) < 0)
    {
        std::fprintf(stderr, "[native-movie] frame map failed size=%u bytes=%u error=0x%08X\n",
                     size, bytes, static_cast<unsigned>(mapped));
        sceKernelFreeMemBlock(block);
        return nullptr;
    }
    std::fprintf(stderr, "[native-movie] frame alloc size=%u align=%u bytes=%u\n", size, requestedAlignment, bytes);
    { std::lock_guard lock(g_frameMutex); g_frameBlocks.emplace(memory, block); ++g_frameAllocations; }
    return memory;
}
void deallocateFrame(void *, void *memory)
{
    if (!memory)
        return;
    SceUID block;
    {
        std::lock_guard lock(g_frameMutex);
        const auto found = g_frameBlocks.find(memory);
        if (found == g_frameBlocks.end())
            return;
        block = found->second;
        g_frameBlocks.erase(found);
        ++g_frameFrees;
    }
    sceGxmUnmapMemory(memory);
    sceKernelFreeMemBlock(block);
}

// The sound of the disc's film. It begins with the first picture; both then run by clocks that agree within a few milliseconds
// over the longest film.
void discSoundLoop()
{
    p3fes_native_bgm::detail::AdxStreamReader reader;
    const std::string path = p3fes_disc_films::soundPath(g_film.name);
    if (path.empty() || !reader.openRange(path, 0u, 0u))
    {
        std::fprintf(stderr, "[native-movie] no sound for %s\n", g_film.name.c_str());
        return;
    }
    constexpr uint32_t kFrames = 1024u;
    static int16_t blocks[4][kFrames * 2u];
    const int port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, kFrames, 48000, SCE_AUDIO_OUT_MODE_STEREO);
    std::fprintf(stderr, "[native-movie] disc sound %s port=%d\n", path.c_str(), port);
    unsigned next = 0u;
    bool finished = false;
    while (g_audioRunning.load(std::memory_order_acquire) && !finished)
    {
        if (!g_soundMayStart.load(std::memory_order_acquire))
        {
            sceKernelDelayThread(1000);
            continue;
        }
        int16_t *const block = blocks[next++ % 4u];
        uint32_t got = 0u;
        if (!reader.readFrames(block, kFrames, got, finished))
            break;
        std::fill(block + got * 2u, block + kFrames * 2u, static_cast<int16_t>(0));
        g_soundFrames.fetch_add(got, std::memory_order_relaxed);
        if (port < 0 || sceAudioOutOutput(port, block) < 0)
            sceKernelDelayThread(kFrames * 1000000u / 48000u);
    }
    if (port >= 0)
    {
        sceAudioOutOutput(port, nullptr);
        sceAudioOutReleasePort(port);
    }
}

// ---- the picture of the disc's own film: MPEG-1, decoded on a thread of its own a few pictures ahead ----
constexpr double kPictures = 30000.0 / 1001.0;
SceAvPlayerFrameInfo g_frame{}; // from the console's player, waiting until it is due
bool g_held = false;
uint32_t pictureOf(const SceAvPlayerFrameInfo &frame) { return static_cast<uint32_t>(frame.timeStamp / 1000.0 * kPictures + 0.5); }
struct DiscPicture
{
    void *memory = nullptr;
    uint32_t number = 0u;
    bool bars = false; // a wide picture between black bars
};
constexpr unsigned kAhead = 4u;
std::array<DiscPicture, kAhead> g_pictures{};
std::atomic<uint32_t> g_decoded{0}, g_shown{0}; // pictures put into the ring, pictures taken out
std::atomic<bool> g_discRunning{false}, g_discDone{false};
std::atomic<uint32_t> g_wantedPicture{0};
std::thread g_discThread;
unsigned g_discWidth = 0u, g_discHeight = 0u;
uint32_t g_dropped = 0u;

void fillFromFile(plm_buffer_t *buffer, void *user)
{
    static uint8_t chunk[64 * 1024];
    if (buffer->discard_read_bytes) // not while it only looks ahead
        plm_buffer_discard_read_bytes(buffer);
    const size_t got = std::fread(chunk, 1u, sizeof chunk, static_cast<std::FILE *>(user));
    if (got)
        plm_buffer_write(buffer, chunk, got);
    else
        plm_buffer_signal_end(buffer);
}

// The opening is 448 lines high, but most of its shots are wide ones between two black bars of 40 lines. Such a shot is known by the
// edges: black above and picture below. Dark shots, where that cannot be seen, stay as the ones before them.
bool barsIn(const plm_plane_t &luma, bool before)
{
    if (g_discHeight != 448u)
        return false;
    const auto light = [&](unsigned from, unsigned to)
    {
        unsigned sum = 0u, count = 0u;
        for (unsigned y = from; y < to; y += 3u)
            for (unsigned x = 8u; x < g_discWidth - 8u; x += 8u, ++count)
                sum += luma.data[y * luma.width + x];
        return sum / std::max(count, 1u);
    };
    if (light(2u, 36u) > 20u || light(412u, 446u) > 20u)
        return false;
    return (light(44u, 56u) > 36u && light(392u, 404u) > 36u) || before;
}

void discPictureLoop(std::FILE *file)
{
    bool bars = false;
    sceKernelChangeThreadPriority(sceKernelGetThreadId(), 128);
    sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), 0x20000); // the game's core: the game waits for the film
    plm_buffer_t *const buffer = plm_buffer_create_with_capacity(512u * 1024u);
    plm_buffer_set_load_callback(buffer, fillFromFile, file);
    plm_video_t *const video = plm_video_create_with_buffer(buffer, TRUE);
    uint64_t busyUs = 0u, worstUs = 0u;
    uint32_t number = 0u;
    while (g_discRunning.load(std::memory_order_acquire))
    {
        const uint32_t filled = g_decoded.load(std::memory_order_relaxed);
        if (filled - g_shown.load(std::memory_order_acquire) >= kAhead - 1u) // one more may be on the screen
        {
            sceKernelDelayThread(2000);
            continue;
        }
        const uint64_t begun = sceKernelGetProcessTimeWide();
        plm_video_set_skip_b(video, g_wantedPicture.load(std::memory_order_relaxed) > number + 3u); // too slow: leaves pictures out that no other needs
        plm_frame_t *const frame = plm_video_decode(video);
        if (!frame)
            break;
        const uint32_t mine = number++;
        const uint64_t took = sceKernelGetProcessTimeWide() - begun;
        busyUs += took;
        worstUs = std::max(worstUs, took);
        if (plm_video_was_skipped(video) || !g_discWidth)
        {
            ++g_dropped;
            continue;
        }
        DiscPicture &picture = g_pictures[filled % kAhead];
        uint8_t *to = static_cast<uint8_t *>(picture.memory);
        const plm_plane_t *planes[3] = {&frame->y, &frame->cb, &frame->cr};
        for (unsigned p = 0u; p < 3u; ++p)
        {
            const unsigned width = p ? g_discWidth / 2u : g_discWidth, height = p ? g_discHeight / 2u : g_discHeight;
            for (unsigned y = 0u; y < height; ++y, to += width)
                std::memcpy(to, planes[p]->data + y * planes[p]->width, width);
        }
        picture.number = mine;
        picture.bars = bars = barsIn(frame->y, bars);
        g_decoded.store(filled + 1u, std::memory_order_release);
    }
    g_discDone.store(true, std::memory_order_release);
    if (number)
        std::fprintf(stderr, "[native-movie] disc picture: %u decoded, %.1f ms each, worst %.1f ms, %u left out\n", number, busyUs / 1000.0 / number, worstUs / 1000.0, g_dropped);
    plm_video_destroy(video);
    std::fclose(file);
}

// The width and height stand in the first header.
bool openDiscPicture(const std::string &path)
{
    std::FILE *const file = std::fopen(path.c_str(), "rb");
    if (!file)
        return false;
    uint8_t head[12] = {};
    if (std::fread(head, 1u, sizeof head, file) != sizeof head || std::memcmp(head, "\0\0\1\xB3", 4u) != 0)
    {
        std::fclose(file);
        return false;
    }
    std::rewind(file);
    g_discWidth = head[4] << 4 | head[5] >> 4;
    g_discHeight = (head[5] & 15u) << 8 | head[6];
    bool good = g_discWidth >= 16u && g_discWidth <= 720u && g_discHeight >= 16u && g_discHeight <= 576u && g_discWidth % 16u == 0u && g_discHeight % 2u == 0u;
    for (DiscPicture &picture : g_pictures)
        good = good && (picture.memory = allocateFrame(nullptr, 256u, g_discWidth * g_discHeight * 3u / 2u)) != nullptr;
    if (!good)
    {
        std::fclose(file);
        return false;
    }
    g_decoded = 0u, g_shown = 0u, g_wantedPicture = 0u, g_dropped = 0u;
    g_discDone = false, g_discRunning = true;
    g_discThread = std::thread(discPictureLoop, file);
    std::fprintf(stderr, "[native-movie] the disc's own picture %s %ux%u\n", path.c_str(), g_discWidth, g_discHeight);
    return true;
}

void closeDiscPicture()
{
    g_discRunning.store(false, std::memory_order_release);
    if (g_discThread.joinable())
        g_discThread.join();
    g_discWidth = g_discHeight = 0u;
    g_pictures = {}; // the memory goes back with the other frames'
}

// ---- a film inside of the file with the HD cutscenes ----
SceUID g_packFile = -1;
uint64_t g_packAt = 0u, g_packSize = 0u;
int packOpen(void *, const char *)
{
    g_packFile = sceIoOpen(p3fes_disc_films::pack().path.c_str(), SCE_O_RDONLY, 0);
    return g_packFile < 0 ? -1 : 0;
}
int packClose(void *)
{
    if (g_packFile >= 0)
        sceIoClose(g_packFile);
    g_packFile = -1;
    return 0;
}
int packRead(void *, uint8_t *to, uint64_t position, uint32_t size)
{
    if (position >= g_packSize)
        return 0;
    size = static_cast<uint32_t>(std::min<uint64_t>(size, g_packSize - position));
    return sceIoPread(g_packFile, to, size, static_cast<SceOff>(g_packAt + position));
}
uint64_t packLength(void *) { return g_packSize; }

// ---- the subtitles ----
GLuint g_lineTexture = 0;
int g_line = -1; // which one the texture holds
unsigned g_lineWidth = 0u, g_lineHeight = 0u;
void drawSubtitle(uint32_t picture)
{
    const auto &lines = g_film.subtitles.lines;
    int now = -1;
    for (size_t i = 0u; i < lines.size(); ++i)
        if (picture >= lines[i].from && picture < lines[i].to)
        {
            now = static_cast<int>(i);
            break;
        }
    if (now < 0)
        return;
    const auto &line = lines[now];
    if (now != g_line)
    {
        if (!g_lineTexture)
            glGenTextures(1, &g_lineTexture);
        const std::vector<uint8_t> rgba = p3fes_disc_films::pixels(g_film.subtitles, line);
        glBindTexture(GL_TEXTURE_2D, g_lineTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, line.width, line.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        g_line = now, g_lineWidth = line.width, g_lineHeight = line.height;
    }
    // The place it has in the disc's picture, with that picture as large as it fits.
    const float filmHeight = static_cast<float>(g_film.height ? g_film.height : 368u), scale = std::min(960.0f / 640.0f, 544.0f / filmHeight);
    const float w = line.width * scale, h = line.height * scale;
    const float x = 480.0f + (static_cast<float>(line.x) - 320.0f) * scale, y = std::min(272.0f + (static_cast<float>(line.y) - filmHeight * 0.5f) * scale, 536.0f - h);
    glBindTexture(GL_TEXTURE_2D, g_lineTexture);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBegin(GL_TRIANGLE_STRIP);
    glTexCoord2f(0, 0); glVertex2f(x, y);
    glTexCoord2f(1, 0); glVertex2f(x + w, y);
    glTexCoord2f(0, 1); glVertex2f(x, y + h);
    glTexCoord2f(1, 1); glVertex2f(x + w, y + h);
    glEnd();
    glDisable(GL_BLEND);
}

void audioLoop()
{
    int port = -1, configuredFrames = 0, configuredRate = 0, configuredChannels = 0;
    bool attemptedPort = false;
    uint64_t deadline = 0, blocks = 0;
    while (g_audioRunning.load(std::memory_order_acquire))
    {
        SceAvPlayerFrameInfo frame{};
        bool got = false;
        {
            std::lock_guard lock(g_decoderMutex);
            got = sceAvPlayerIsActive(g_player) && sceAvPlayerGetAudioData(g_player, &frame);
        }
        if (!got || !frame.pData)
        {
            sceKernelDelayThread(1000);
            continue;
        }
        const auto &audio = frame.details.audio;
        if ((audio.channelCount != 1 && audio.channelCount != 2) ||
            !audio.sampleRate || !audio.size || audio.size % (2u * audio.channelCount))
            continue;
        const unsigned frames = audio.size / (2u * audio.channelCount);
        if (!frames || frames > 16384u || audio.sampleRate > 48000u)
            continue;
        const unsigned outputFrames = (frames + 63u) & ~63u;
        // The port keeps reading a buffer after sceAudioOutOutput returns, so a padded copy must
        // outlive this iteration: rotate between a few that persist.
        static std::vector<int16_t> paddedBuffers[4];
        static unsigned paddedNext = 0u;
        std::vector<int16_t> &padded = paddedBuffers[paddedNext];
        const void *pcm = frame.pData;
        if (outputFrames != frames)
        {
            paddedNext = (paddedNext + 1u) % 4u;
            padded.assign(outputFrames * audio.channelCount, 0);
            std::memcpy(padded.data(), frame.pData, audio.size);
            pcm = padded.data();
        }
        if (!attemptedPort)
        {
            attemptedPort = true;
            port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, outputFrames, audio.sampleRate,
                                      audio.channelCount == 1 ? SCE_AUDIO_OUT_MODE_MONO : SCE_AUDIO_OUT_MODE_STEREO);
            std::fprintf(stderr, "[native-movie] audio port=%d rate=%u channels=%u samples=%u\n",
                         port, audio.sampleRate, audio.channelCount, frames);
        }
        ++blocks;
        if (port >= 0)
        {
            if (configuredFrames != static_cast<int>(outputFrames) || configuredRate != static_cast<int>(audio.sampleRate) ||
                configuredChannels != audio.channelCount)
            {
                sceAudioOutSetConfig(port, outputFrames, audio.sampleRate,
                                     audio.channelCount == 1 ? SCE_AUDIO_OUT_MODE_MONO : SCE_AUDIO_OUT_MODE_STEREO);
                configuredFrames = outputFrames; configuredRate = audio.sampleRate; configuredChannels = audio.channelCount;
            }
            if (sceAudioOutOutput(port, pcm) >= 0)
                continue;
        }
        // Keep draining at the original sample rate even without an audio port.
        const uint64_t now = sceKernelGetProcessTimeWide();
        if (!deadline || now > deadline + 100000u)
            deadline = now;
        deadline += static_cast<uint64_t>(frames) * 1000000u / audio.sampleRate;
        if (deadline > now)
            sceKernelDelayThread(static_cast<unsigned>(deadline - now));
    }
    if (port >= 0)
    {
        sceAudioOutOutput(port, nullptr);
        sceAudioOutReleasePort(port);
    }
    std::fprintf(stderr, "[native-movie] audio blocks=%llu\n", static_cast<unsigned long long>(blocks));
}

void closePlayer(Status result)
{
    g_audioRunning.store(false, std::memory_order_release);
    if (g_audioThread.joinable())
        g_audioThread.join();
    std::lock_guard glLock(ps2xVitaGlMutex());
    glFinish();
    // Restore vitaGL-owned storage before it deletes the texture descriptors;
    // AVPlayer owns the borrowed NV12 frames and frees them in Close.
    for (unsigned i = 0; i < kBuffers; ++i)
        if (g_descriptors[i] && g_ownedPixels[i])
            sceGxmTextureInitLinear(g_descriptors[i], g_ownedPixels[i], SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, 8, 8, 0);
    glDeleteTextures(kBuffers, g_textures.data());
    g_textures = {}; g_descriptors = {}; g_ownedPixels = {};
    if (g_lineTexture)
        glDeleteTextures(1, &g_lineTexture);
    g_lineTexture = 0, g_line = -1;
    if (g_discThread.joinable())
        closeDiscPicture();
    if (g_player)
    {
        sceAvPlayerStop(g_player);
        sceAvPlayerClose(g_player);
        g_player = 0;
    }
    // Some AVPlayer implementations omit texture deallocation on early stop.
    // Close has ended all decoder access, and glFinish above ended GPU access.
    // Only allocations not already returned through the callback remain here.
    std::vector<void *> remaining;
    {
        std::lock_guard lock(g_frameMutex);
        for (const auto &[memory, block] : g_frameBlocks)
            remaining.push_back(memory);
    }
    for (void *memory : remaining)
        deallocateFrame(nullptr, memory);
    if (!remaining.empty())
        std::fprintf(stderr, "[native-movie] reclaimed frame allocations=%u\n", static_cast<unsigned>(remaining.size()));
    {
        std::lock_guard lock(g_frameMutex);
        std::fprintf(stderr, "[native-movie] frame memory allocated=%u freed=%u outstanding=%u\n",
                     g_frameAllocations, g_frameFrees, static_cast<unsigned>(g_frameBlocks.size()));
    }
    ps2x_vita_pause_game_audio(0);
    const double elapsed = (sceKernelGetProcessTimeWide() - g_started) / 1000000.0;
    std::fprintf(stderr, "[native-movie] closed status=%d seconds=%.3f draws=%llu\n", static_cast<int>(result), elapsed,
                 static_cast<unsigned long long>(g_draws));
    g_status.store(result, std::memory_order_release);
}

void playerEvent(void *, int32_t event, int32_t source, void *)
{
    std::fprintf(stderr, "[native-movie] event=0x%X source=%d\n", static_cast<unsigned>(event), source);
}

bool openPlayer()
{
    using namespace p3fes_disc_films;
    { std::lock_guard lock(g_requestMutex); g_film = g_requested; }
    const std::string own = picturePath(g_film.name);
    g_ownSound = own.empty() && soundPath(g_film.name).empty(); // nothing from a disc: request() has seen that the film of 1.0.0 is there
    const PackEntry *const hd = g_ownSound ? nullptr : matchingPicture(g_film.name, soundPath(g_film.name)); // these have no sound of their own
    if (hd)
        g_film.height = hd->height;
    g_textureIndex = 0; g_firstFrame = 0; g_draws = 0; g_line = -1; g_held = false;
    g_soundMayStart = false, g_soundFrames = 0u;
    {
        std::lock_guard glLock(ps2xVitaGlMutex());
        glGenTextures(kBuffers, g_textures.data());
        for (unsigned i = 0; i < kBuffers; ++i)
        {
            glBindTexture(GL_TEXTURE_2D, g_textures[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            g_descriptors[i] = vglGetGxmTexture(GL_TEXTURE_2D);
            g_ownedPixels[i] = vglGetTexDataPointer(GL_TEXTURE_2D);
            if (!g_descriptors[i] || !g_ownedPixels[i])
                return false;
        }
    }
    if (hd || g_ownSound)
    {
        const int loaded = sceSysmoduleIsLoaded(SCE_SYSMODULE_AVPLAYER);
        if (loaded < 0 && sceSysmoduleLoadModule(SCE_SYSMODULE_AVPLAYER) < 0)
            return false;
        SceAvPlayerInitData init{};
        init.memoryReplacement.allocate = allocate;
        init.memoryReplacement.deallocate = deallocate;
        init.memoryReplacement.allocateTexture = allocateFrame;
        init.memoryReplacement.deallocateTexture = deallocateFrame;
        if (hd)
        {
            g_packAt = hd->offset, g_packSize = hd->size;
            init.fileReplacement.open = packOpen;
            init.fileReplacement.close = packClose;
            init.fileReplacement.readOffset = packRead;
            init.fileReplacement.size = packLength;
        }
        init.eventReplacement.eventCallback = playerEvent;
        init.basePriority = 0xA0;
        init.numOutputVideoFrameBuffers = kBuffers;
        init.autoStart = SCE_TRUE;
        g_player = sceAvPlayerInit(&init);
        if (!g_player || (static_cast<uint32_t>(g_player) & 0xFFFF0000u) == 0x806A0000u)
        {
            g_player = 0;
            return false;
        }
        const std::string path = hd ? g_film.name + ".mp4" : g_film.old;
        const int added = sceAvPlayerAddSource(g_player, path.c_str());
        std::fprintf(stderr, "[native-movie] source=%s%s add=0x%08X\n", hd ? "HD cutscenes: " : "", path.c_str(), added);
        if (added < 0)
            return false;
    }
    else if (!own.empty() && !openDiscPicture(own))
        return false;
    // Neither: the sound and the subtitles on a black screen.
    if (!hd && !own.empty())
        g_film.height = g_discHeight;
    g_started = sceKernelGetProcessTimeWide();
    g_watchdog.start(g_started);
    SceCtrlData pad{};
    sceCtrlPeekBufferPositiveExt2(0, &pad, 1);
    g_previousButtons = pad.buttons;
    ps2x_vita_pause_game_audio(1);
    g_soundRunning.store(true, std::memory_order_release);
    g_audioRunning.store(true, std::memory_order_release);
    g_audioThread = std::thread([] {
        g_ownSound ? audioLoop() : discSoundLoop();
        g_soundRunning.store(false, std::memory_order_release);
    });
    g_status.store(Status::Playing, std::memory_order_release);
    return true;
}

// One picture on the screen. `memory` null: black.
void drawPicture(const void *memory, unsigned width, unsigned height, SceGxmTextureFormat format, uint32_t number, bool bars = false)
{
    BeginDrawing();
    ClearBackground(BLACK);
    glEnable(GL_TEXTURE_2D); glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST);
    glDisable(GL_ALPHA_TEST); glDisable(GL_CULL_FACE); glDisable(GL_FOG);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glMatrixMode(GL_PROJECTION); glLoadIdentity(); glOrthof(0, 960, 544, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW); glLoadIdentity();
    if (memory)
    {
        g_textureIndex = (g_textureIndex + 1u) % kBuffers;
        sceGxmTextureInitLinear(g_descriptors[g_textureIndex], memory, format, width, height, 0);
        sceGxmTextureSetMinFilter(g_descriptors[g_textureIndex], SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetMagFilter(g_descriptors[g_textureIndex], SCE_GXM_TEXTURE_FILTER_LINEAR);
        glBindTexture(GL_TEXTURE_2D, g_textures[g_textureIndex]);
        // The whole picture, as large as it fits. (The opening mixes shots with and without black bars; its HD file has each shot
        // laid out for the screen already.)
        const float scale = bars ? 960.0f / width : std::min(960.0f / width, 544.0f / height);
        const float w = width * scale, h = height * scale, x = (960 - w) * 0.5f, y = (544 - h) * 0.5f;
        glBegin(GL_TRIANGLE_STRIP);
        glTexCoord2f(0, 0); glVertex2f(x, y);
        glTexCoord2f(1, 0); glVertex2f(x + w, y);
        glTexCoord2f(0, 1); glVertex2f(x, y + h);
        glTexCoord2f(1, 1); glVertex2f(x + w, y + h);
        glEnd();
    }
    drawSubtitle(number);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glDisable(GL_TEXTURE_2D);
    EndDrawing();
    p3fes_debug_warp::answerPicturePresented();
    ++g_draws;
    const uint64_t now = sceKernelGetProcessTimeWide();
    g_watchdog.onFrame(now);
    if (!g_firstFrame)
    {
        g_firstFrame = now;
        g_soundMayStart.store(true, std::memory_order_release);
        std::fprintf(stderr, "[native-movie] first frame %ux%u after %.0f ms, %u subtitles\n", width, height, (now - g_started) / 1000.0,
                     static_cast<unsigned>(g_film.subtitles.lines.size()));
    }
}
}

bool request(Film film)
{
    if (g_status.load(std::memory_order_acquire) == Status::Pending ||
        g_status.load(std::memory_order_acquire) == Status::Playing)
        return false;
    using namespace p3fes_disc_films;
    if (soundPath(film.name).empty() && picturePath(film.name).empty())
    {
        std::FILE *const file = film.old.empty() ? nullptr : std::fopen(film.old.c_str(), "rb");
        if (!file)
            return false;
        std::fclose(file);
    }
    { std::lock_guard lock(g_requestMutex); g_requested = std::move(film); }
    g_cancel.store(false, std::memory_order_release);
    g_status.store(Status::Pending, std::memory_order_release);
    return true;
}
Status status() { return g_status.load(std::memory_order_acquire); }
void cancel() { g_cancel.store(true, std::memory_order_release); }
void reset() { if (status() == Status::Finished || status() == Status::Failed) g_status.store(Status::Idle); }

bool renderHostFrame()
{
    if (status() == Status::Pending && !openPlayer())
    {
        closePlayer(Status::Failed);
        return true;
    }
    if (status() != Status::Playing)
        return false;
    SceCtrlData pad{};
    sceCtrlPeekBufferPositiveExt2(0, &pad, 1);
    const uint32_t pressed = pad.buttons & ~g_previousButtons;
    g_previousButtons = pad.buttons;
    if (g_cancel.load(std::memory_order_acquire) ||
        (pressed & (SCE_CTRL_START | SCE_CTRL_CROSS | SCE_CTRL_CIRCLE)))
    {
        std::fprintf(stderr, "[native-movie] skipped cancel=%u buttons=0x%X\n",
                     g_cancel.load(std::memory_order_relaxed) ? 1u : 0u, pressed);
        closePlayer(Status::Finished);
        return true;
    }
    const uint64_t now = sceKernelGetProcessTimeWide();
    // Optional harness aid for repeated renderer checks. Disabled in normal
    // playback and full boot benchmarks; it exercises the ordinary skip/EOF
    // handoff without waiting through the same opening on every iteration.
    static const double testSkipSeconds = [] {
        const char *value = std::getenv("P3FES_MOVIE_TEST_SKIP_SECONDS");
        return value ? std::clamp(std::atof(value), 0.0, 60.0) : 0.0;
    }();
    // The story bot on the console: the opening before the title goes at once, films of the story after five seconds (long enough to
    // see in the log how they start).
    static const bool bot = std::getenv("P3FES_BOT_SESSION") != nullptr;
    static const bool answer = std::getenv("P3FES_ANSWER_BOT") != nullptr;
    static bool botOpening = bot && !answer;
    const double skipSeconds = answer ? 0.0 : botOpening ? 1.0 : bot ? 5.0 : testSkipSeconds;
    if (g_firstFrame && skipSeconds > 0.0 &&
        now - g_firstFrame >= static_cast<uint64_t>(skipSeconds * 1000000.0))
    {
        botOpening = false;
        std::fprintf(stderr, "[native-movie] test harness skip\n");
        closePlayer(Status::Finished);
        return true;
    }
    const auto wait = [&]
    {
        if (g_watchdog.expired(now))
        {
            std::fprintf(stderr, "[native-movie] timed out waiting for video after %llu draws\n",
                         static_cast<unsigned long long>(g_draws));
            closePlayer(Status::Failed);
        }
        else
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return true;
    };
    const uint32_t due = g_firstFrame ? static_cast<uint32_t>((now - g_firstFrame) / 1000000.0 * kPictures) : 0u;

    if (!g_player && g_discWidth) // the disc's own picture
    {
        g_wantedPicture.store(due, std::memory_order_relaxed);
        const bool done = g_discDone.load(std::memory_order_acquire); // before the count: the last picture is there by then
        const uint32_t decoded = g_decoded.load(std::memory_order_acquire);
        uint32_t shown = g_shown.load(std::memory_order_relaxed);
        if (shown == decoded)
        {
            if (!done)
                return wait();
            closePlayer(g_draws ? Status::Finished : Status::Failed);
            return true;
        }
        while (decoded - shown > 1u && g_pictures[(shown + 1u) % kAhead].number <= due) // late: straight to the newest that is due
            ++shown;
        const DiscPicture &picture = g_pictures[shown % kAhead];
        if (g_firstFrame && picture.number > due)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return true;
        }
        drawPicture(picture.memory, g_discWidth, g_discHeight, SCE_GXM_TEXTURE_FORMAT_YUV420P3_CSC0, picture.number, picture.bars);
        g_shown.store(shown + 1u, std::memory_order_release);
        return true;
    }

    if (!g_player) // only the sound
    {
        static uint32_t last = 0u;
        if (g_firstFrame && !g_soundRunning.load(std::memory_order_acquire))
        {
            closePlayer(Status::Finished);
            return true;
        }
        if (g_firstFrame && due == last)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return true;
        }
        last = due;
        drawPicture(nullptr, 0u, 0u, SCE_GXM_TEXTURE_FORMAT_YUV420P3_CSC0, due);
        return true;
    }

    // The HD file has no sound, and the console's player keeps time by the sound: without one it hands out its pictures as fast as they
    // are asked for (the opening ran in 52 s instead of 89). So each picture waits here until it is due.
    if (!g_held)
    {
        bool active, got = false;
        {
            std::lock_guard lock(g_decoderMutex);
            active = sceAvPlayerIsActive(g_player);
            for (unsigned i = 0u; active && i < 4u; ++i) // late: straight to one that is due
            {
                SceAvPlayerFrameInfo next{};
                if (!sceAvPlayerGetVideoData(g_player, &next))
                    break;
                g_frame = next;
                got = true;
                if (pictureOf(next) + 2u > due || !g_firstFrame)
                    break;
            }
        }
        if (!got)
        {
            if (!active && g_firstFrame)
            {
                closePlayer(Status::Finished);
                return true;
            }
            return wait();
        }
        if (!g_frame.pData)
            return wait();
        g_held = true;
    }
    const SceAvPlayerFrameInfo &frame = g_frame;
    if (!g_ownSound && g_firstFrame && pictureOf(frame) > due)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return true;
    }
    g_held = false;
    const unsigned width = frame.details.video.width, height = frame.details.video.height;
    if (!width || !height || width > 1920 || height > 1088 || (width & 1u) || (height & 1u))
    {
        closePlayer(Status::Failed);
        return true;
    }
    drawPicture(frame.pData, width, height, SCE_GXM_TEXTURE_FORMAT_YVU420P2_CSC1, pictureOf(frame));
    return true;
}
void shutdownHost()
{
    if (g_player || g_audioThread.joinable()) closePlayer(Status::Finished);
}
}
#else
namespace p3fes_native_movie
{
bool request(Film) { return false; }
Status status() { return Status::Idle; }
void cancel() {}
void reset() {}
bool renderHostFrame() { return false; }
void shutdownHost() {}
}
#endif
