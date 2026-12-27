#pragma once
#include "p3fes_adx_stream.h"
#include <algorithm>
#include <array>
#include <mutex>

namespace p3fes_native_bgm::detail
{
    // The EE hooks and the sink share this state under ambienceMutex.
    struct Ambience
    {
        std::unique_ptr<AdxStreamReader> reader;
        std::array<int16_t, 2048> scratch{};
        float volume = 1, pan = 0, envelope = 1;
        bool paused = false, loop = true, failed = false, stopping = false;
        uint32_t remaining = 0, gainFrames = 0;
        float target = 1;
        uint64_t position = 0;

        void start(std::unique_ptr<AdxStreamReader> source, float gain, uint32_t fadeFrames)
        {
            reader = std::move(source);
            setVolume(gain, 0);
            pan = 0;
            position = 0;
            paused = failed = stopping = false;
            loop = true;
            remaining = fadeFrames;
            envelope = remaining ? 0 : 1;
        }

        void setVolume(float gain, uint32_t frames)
        {
            target = gain;
            gainFrames = frames;
            if (!frames)
                volume = gain;
        }

        void stop(uint32_t frames = 0)
        {
            stopping = true;
            remaining = frames;
            if (!frames || paused)
                reader.reset();
        }

        void addSample(int16_t *&out, const int16_t *input)
        {
            if (gainFrames)
            {
                volume += (target - volume) / gainFrames;
                --gainFrames;
            }
            if (remaining)
            {
                envelope += ((stopping ? 0.f : 1.f) - envelope) / remaining;
                --remaining;
            }
            for (int ch = 0; ch < 2; ++ch, ++out)
            {
                const float balance = 1 - std::max(0.f, ch ? -pan : pan);
                const int sample = int(input[ch] * volume * envelope * balance);
                *out = int16_t(std::clamp(*out + sample, -32768, 32767));
            }
        }

        void mix(int16_t *out, uint32_t frames)
        {
            if (!reader || paused)
                return;
            const auto &m = reader->metadata();
            while (frames)
            {
                // The decoder restores ADPCM history at the embedded loop.
                // Count output frames separately so disabling repeat works even
                // after the resampler has read ahead into the next iteration.
                const uint64_t end = m.hasLoop ? m.loopEndExclusive : m.totalFrames;
                uint32_t count = std::min<uint64_t>({frames, scratch.size()/2, end - position});
                uint32_t got = 0;
                bool eof = false;
                if (!count || !reader->readFrames(scratch.data(), count, got, eof) ||
                    got != count || reader->decodeFailed())
                {
                    failed = true;
                    reader.reset();
                    return;
                }
                for (uint32_t i = 0; i < got; ++i)
                {
                    addSample(out, scratch.data() + 2*i);
                    if (stopping && !remaining)
                    {
                        reader.reset();
                        return;
                    }
                }
                frames -= got;
                position += got;
                if (position == end)
                {
                    if (!loop || !m.hasLoop || m.loopStart >= end)
                    {
                        reader.reset();
                        return;
                    }
                    position = m.loopStart;
                }
            }
        }
    };

    extern std::mutex ambienceMutex;
    extern Ambience ambience;
    bool ensureAmbienceOutput();
}
