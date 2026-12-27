#pragma once
#include "p3fes_ambience.h"
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <thread>
#if defined(PLATFORM_VITA)
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#endif

namespace p3fes_native_bgm::detail
{
    // Only the loader touches this cursor. AFS offsets are little endian,
    // relative to the archive, and file IDs index the table directly.
    class VoiceArchives
    {
        struct Entry { uint32_t offset, size; };
        struct Archive
        {
            uint64_t base = 0, size = 0;
            std::vector<Entry> entries;
        };
        std::map<std::string, Archive> archives;
        std::unique_ptr<FILE, decltype(&std::fclose)> file{nullptr, std::fclose};
        std::string path;

    public:
        explicit VoiceArchives(std::string cvm) : path(std::move(cvm)) {}

        // The same sound on a file of its own, for a reader that goes on reading in the sound thread. After open().
        bool openStream(AdxStreamReader &reader, const std::string &name, uint32_t id)
        {
            uint64_t base = 0, size = 0;
            if (const auto a = archives.find(name); a != archives.end() && id < a->second.entries.size())
            {
                base = a->second.base + a->second.entries[id].offset;
                size = a->second.entries[id].size;
            }
            else
            {
                auto locator = CvmFileLocator::shared(path);
                if (!locator || !locator->find(name, base, size))
                    return false;
            }
            return size && base + size <= 0x7fffffff && reader.openRange(path, base, size);
        }

        bool open(AdxStreamReader &reader, const std::string &name, uint32_t id, bool resample = true)
        {
            // A single sound of the volume, such as BOKO.ADX of the all-out attack.
            if (name.size() > 4 && name.compare(name.size() - 4, 4, ".ADX") == 0)
            {
                uint64_t base = 0, size = 0;
                auto locator = CvmFileLocator::shared(path);
                if (!locator || !locator->find(name, base, size) || base + size > 0x7fffffff) return false;
                if (!file) file.reset(std::fopen(path.c_str(), "rb"));
                return file && reader.openBorrowed(file.get(), base, size, resample);
            }
            // each story scene has an archive of its own: do not keep the tables of all of them
            if (archives.size() > 8 && archives.find(name) == archives.end())
                archives.clear();
            auto &a = archives[name];
            if (a.entries.empty())
            {
                auto locator = CvmFileLocator::shared(path);
                if (!locator || !locator->find(name, a.base, a.size) || a.size < 8 || a.base + a.size > 0x7fffffff)
                    return false;
                if (!file) file.reset(std::fopen(path.c_str(), "rb"));
                uint32_t h[2];
                if (!file || std::fseek(file.get(), long(a.base), SEEK_SET) ||
                    std::fread(h, sizeof h, 1, file.get()) != 1 || h[0] != 0x00534641 || !h[1] ||
                    h[1] > 65536 || 8 + h[1] * sizeof(Entry) > a.size)
                    return false;
                std::vector<Entry> table(h[1]);
                if (std::fread(table.data(), sizeof(Entry), table.size(), file.get()) != table.size())
                    return false;
                a.entries.swap(table);
            }
            if (id >= a.entries.size()) return false;
            auto e = a.entries[id];
            return e.offset >= 8 + a.entries.size() * sizeof(Entry) && uint64_t(e.offset) + e.size <= a.size &&
                   reader.openBorrowed(file.get(), a.base + e.offset, e.size, resample);
        }
    };

    // adxt_StartMemIdx (54B520) reads a big-endian count and relative
    // offsets. The third argument is an index, not a byte count.
    inline std::vector<uint8_t> copyMemoryLine(const uint8_t *bank, size_t available, uint32_t id)
    {
        auto be = [](const uint8_t *p) {
            return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
        };
        if (!bank || available < 8) return {};
        const uint32_t count = be(bank + 4);
        if (id >= count || count > (available - 8) / 8) return {};
        const auto offset = be(bank + 8 + 8*id);
        if (offset < 8 + count*8 || offset > available || available - offset < 64) return {};
        const auto *data = bank + offset;
        if (data[0] != 0x80 || data[1] || data[4] != 3 || data[5] != 18 ||
            data[6] != 4 || data[7] != 1 || data[19] || (data[18] != 3 && data[18] != 4)) return {};
        const auto header = (be(data) & 65535u) + 4;
        const uint64_t samples = be(data + 12), rate = be(data + 8);
        const uint64_t length = header + ((samples + 31) / 32) * 18;
        if (!samples || samples > rate * 20 || length < 64 || length > 1024*1024 ||
            length > available - offset) return {};
        try { return std::vector<uint8_t>(data, data + length); }
        catch (...) { return {}; }
    }

    struct Voice
    {
        uint32_t handle = 0, partition = 0, id = 0;
        std::string name;
        std::vector<uint8_t> encoded;
        Ambience gain;
        std::vector<int16_t> pcm;
        bool pending = false, loading = false, draining = false;
        bool stereo = false; // plays at full level on both sides, a mono line at the guest's centre pan
        static constexpr float kCentre = 0.70710678f; // measured against the decoded battle lines
        float level(float volume) const { return stereo ? volume : volume * kCentre; }
        // Sounds that loop (crowds, rain, a sports field: 75 of the story scenes' files) or are longer than kWhole are not
        // decoded as a whole: gain.reader streams them, like the ambience.
        static constexpr uint32_t kWhole = 48000 * 6;
        bool active() const { return pending || loading || draining || !pcm.empty() || gain.reader; }

        void stop(uint32_t frames)
        {
            if (frames && (!pcm.empty() || gain.reader) && !gain.paused)
                gain.stop(frames);
            else
            {
                pending = loading = draining = false;
                pcm.clear();
                gain.reader.reset();
            }
        }

        void mix(int16_t *out, uint32_t frames)
        {
            // Retire on the next sink tick, after the last block went to the port.
            draining = false;
            if (gain.reader)
            {
                gain.mix(out, frames);
                draining = !gain.reader;
                if (gain.failed) // the file could not be read on: over, as at its end
                    gain.failed = false;
                return;
            }
            if (gain.paused || pcm.empty()) return;
            while (frames--)
            {
                gain.addSample(out, pcm.data() + gain.position * 2);
                ++gain.position;
                if (gain.position * 2 == pcm.size() || (gain.stopping && !gain.remaining))
                {
                    pcm.clear();
                    draining = true;
                    return;
                }
            }
        }
    };

    // Calls on the EE and sink threads are serialized by ambienceMutex.
    // The worker releases it for every archive lookup, read and decode.
    struct VoiceBank
    {
        std::array<Voice, 4> slots;
        std::array<uint64_t, 4> serial{};
        std::condition_variable wake;
        std::thread worker;
        bool quitting = false;
        uint64_t started = 0, failed = 0, ended = 0;

        bool playing() const
        {
            for (auto &v : slots) if (v.active()) return true;
            return false;
        }

        bool enqueue(unsigned index, uint32_t handle, uint32_t partition, uint32_t id,
                     const std::string &name, float volume, uint32_t fade,
                     std::vector<uint8_t> encoded = {})
        {
            if (quitting) return false;
            if (!worker.joinable())
            {
                try { worker = std::thread(&VoiceBank::run, this); }
                catch (...) { return false; }
            }
            auto &v = slots[index];
            ++serial[index];
            v.handle = handle;
            v.partition = partition;
            v.id = id;
            v.name = name;
            v.encoded = std::move(encoded);
            v.pcm.clear();
            v.stereo = false;
            v.gain.start(nullptr, v.level(volume), fade);
            v.pending = true;
            v.loading = v.draining = false;
            wake.notify_one();
            return true;
        }

        void run()
        {
#if defined(PLATFORM_VITA)
            // std::thread starts at the lowest priority: right for this work, but only off the game thread's core.
            const char *core = std::getenv("PS2X_VITA_GAME_CORE");
            const int gameCore = core && *core >= '0' && *core <= '2' ? *core - '0' : 1;
            sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), 0x70000 & ~(0x10000 << gameCore));
            VoiceArchives archives("ux0:data/p3fes/DATA.CVM");
#else
            VoiceArchives archives("DATA.CVM");
#endif
            std::unique_lock<std::mutex> lock(ambienceMutex);
            for (;;)
            {
                wake.wait(lock, [&] {
                    for (auto &v : slots) if (v.pending) return true;
                    return quitting;
                });
                if (quitting) return;
                for (unsigned i = 0; i < slots.size(); ++i)
                {
                    auto &v = slots[i];
                    if (!v.pending) continue;
                    const auto token = serial[i];
                    const auto name = v.name;
                    const auto id = v.id;
                    auto encoded = std::move(v.encoded);
                    v.pending = false;
                    v.loading = true;
                    lock.unlock();
                    const auto openedAt = std::chrono::steady_clock::now();
                    std::vector<int16_t> samples;
                    std::unique_ptr<AdxStreamReader> stream;
                    bool stereo = false;
                    try
                    {
                        auto reader = std::make_unique<AdxStreamReader>();
                        const bool ok = encoded.empty() ? archives.open(*reader, name, id)
                                                        : reader->openMemory(encoded.data(), encoded.size());
                        if (ok)
                        {
                            stereo = reader->sourceChannels() == 2;
                            const auto length = reader->metadata().totalFrames;
                            if (encoded.empty() && (reader->sourceHasLoop() || length > Voice::kWhole))
                            {
                                stream = std::make_unique<AdxStreamReader>();
                                if (!archives.openStream(*stream, name, id))
                                    stream.reset();
                            }
                            else if (length && length <= 48000 * 20 && !reader->sourceHasLoop())
                            {
                                samples.resize(length * 2);
                                uint32_t got = 0;
                                bool eof = false;
                                if (!reader->readFrames(samples.data(), uint32_t(length), got, eof) ||
                                    got != length || !eof || reader->decodeFailed()) samples.clear();
                            }
                        }
                    }
                    catch (...) { samples.clear(); stream.reset(); }
                    lock.lock();
                    if (serial[i] == token && v.loading)
                    {
                        v.loading = false;
                        if (stereo)
                        {
                            v.stereo = true;
                            v.gain.volume /= Voice::kCentre;
                            v.gain.target /= Voice::kCentre;
                        }
                        v.gain.failed = samples.empty() && !stream;
                        if (v.gain.failed) ++failed;
                        else ++started;
                        v.pcm.swap(samples);
                        const bool streams = stream != nullptr;
                        const auto count = streams ? size_t(stream->metadata().totalFrames) : v.pcm.size()/2;
                        v.gain.reader = std::move(stream);
                        v.gain.position = 0;
                        lock.unlock();
                        std::fprintf(stderr, "[native-voice] slot=%u %s id=%u frames=%u %s, ready after %.0f ms\n",
                                     i+2, name.c_str(), id, unsigned(count), streams ? "streamed" : count ? "native" : "guest",
                                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - openedAt).count());
                        lock.lock();
                    }
                }
            }
        }
    };

    extern VoiceBank voices;
}
