// Host: link p3fes_adx_stream.cpp. Argument: DATA.CVM. Every sound of the story scenes (EVE_*.ADX) must be played by the
// voice bank itself: the way back to the guest's player froze the scene (E620_1, the track team). Sounds that loop are
// followed over their loop point, stopped with a fade and stopped at once.
#include "../p3fes_voices.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

namespace p3fes_native_bgm::detail { std::mutex ambienceMutex; VoiceBank voices; }
using namespace p3fes_native_bgm::detail;
int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    int bad = 0, sounds = 0, loops = 0;
    auto locator = CvmFileLocator::shared(argv[1]);
    if (!locator) return 2;
    for (int number = 0; number < 1000; ++number)
    {
        char name[24];
        std::snprintf(name, sizeof name, "EVE_%03d.ADX", number);
        uint64_t base, size;
        if (!locator->find(name, base, size)) continue;
        ++sounds;
        AdxStreamReader probe;
        if (!probe.openRange(argv[1], base, size)) { std::printf("%s does not open\n", name); ++bad; continue; }
        const bool loop = probe.sourceHasLoop();
        loops += loop;
        {
            std::unique_lock<std::mutex> lock(ambienceMutex);
            voices.enqueue(1, 1, 0, 0, name, 1.0f, 0);
        }
        auto &v = voices.slots[1];
        const auto state = [&] { std::unique_lock<std::mutex> lock(ambienceMutex); return v.pending || v.loading; };
        while (state()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const uint64_t length = probe.metadata().totalFrames;
        static int16_t out[2048];
        uint64_t frames = 0, loud = 0;
        const uint64_t want = loop ? length * 2 + 48000 : length + 4096;
        while (frames < want)
        {
            std::memset(out, 0, sizeof out);
            std::unique_lock<std::mutex> lock(ambienceMutex);
            if (!v.active()) break;
            v.mix(out, 1024);
            for (int16_t s : out) loud += s != 0;
            frames += 1024;
        }
        std::unique_lock<std::mutex> lock(ambienceMutex);
        bool ok = !v.gain.failed && loud > 1000 && v.active() == loop && (loop || frames <= length + 2048);
        if (loop)
        {
            v.stop(2400);
            for (int i = 0; i < 4; ++i) v.mix(out, 1024);
            ok = ok && !v.active();
        }
        if (!ok) { std::printf("%s FAILED: loop %d length %llu played %llu loud %llu failed %d\n", name, loop, (unsigned long long)length, (unsigned long long)frames, (unsigned long long)loud, v.gain.failed); ++bad; }
    }
    // Voice lines: from every archive the first, a middle and the last one, to their end
    int lines = 0;
    std::ifstream data(argv[1], std::ios::binary);
    for (int number = 0; number < 1000; ++number)
        for (int part = 0; part < 10; ++part)
        {
            char name[24];
            std::snprintf(name, sizeof name, "V%03d%03d.AFS", number, part);
            uint64_t base, size;
            if (!locator->find(name, base, size)) continue;
            uint32_t count = 0;
            data.seekg(base + 4);
            data.read(reinterpret_cast<char *>(&count), 4);
            for (const uint32_t id : {0u, count / 2u, count - 1u})
            {
                uint32_t entry[2];
                data.seekg(base + 8 + 8 * id);
                data.read(reinterpret_cast<char *>(entry), 8);
                AdxStreamReader probe;
                if (!probe.openRange(argv[1], base + entry[0], entry[1])) { std::printf("%s %u does not open\n", name, id); ++bad; continue; }
                const uint64_t length = probe.metadata().totalFrames;
                {
                    std::unique_lock<std::mutex> lock(ambienceMutex);
                    voices.enqueue(2, 1, 6, id, name, 1.0f, 0);
                }
                auto &v = voices.slots[2];
                const auto state = [&] { std::unique_lock<std::mutex> lock(ambienceMutex); return v.pending || v.loading; };
                while (state()) std::this_thread::sleep_for(std::chrono::microseconds(200));
                std::unique_lock<std::mutex> lock(ambienceMutex);
                static int16_t out[2048];
                uint64_t frames = 0;
                while (v.active() && frames < length + 8192) { v.mix(out, 1024); frames += 1024; }
                ++lines;
                if (v.gain.failed || v.active() || frames < length || frames > length + 2048)
                {
                    std::printf("%s %u FAILED: length %llu played %llu failed %d\n", name, id, (unsigned long long)length, (unsigned long long)frames, v.gain.failed);
                    ++bad;
                }
            }
        }
    std::printf("%d voice lines\n", lines);
    {
        std::unique_lock<std::mutex> lock(ambienceMutex);
        voices.quitting = true;
        voices.wake.notify_all();
    }
    voices.worker.join();
    std::printf("%s: %d sounds, %d of them loop\n", bad ? "FAILED" : "PASS", sounds, loops);
    return bad != 0;
}
