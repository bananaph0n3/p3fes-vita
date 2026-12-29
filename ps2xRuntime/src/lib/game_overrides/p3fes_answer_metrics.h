#pragma once

#include <algorithm>
#include <cstdint>

namespace p3fes_story_bot
{
enum class AnswerHelp { None, BootTitle, ReturnedToTitle, Stalled, NoFrames };

class AnswerHelpWait
{
public:
    bool expired(uint64_t ms, AnswerHelp reason, bool request, bool paused)
    {
        if (reason != m_reason || request || paused)
            m_since = ms;
        m_reason = reason;
        return reason != AnswerHelp::None && !paused && ms - m_since >= 5u * 60u * 1000u;
    }

private:
    AnswerHelp m_reason = AnswerHelp::None;
    uint64_t m_since = 0u;
};

class AnswerScenePicture
{
public:
    bool due(uint64_t ms, bool scene, int major, int minor)
    {
        if (!scene)
        {
            m_inScene = false;
            return false;
        }
        if (!m_inScene || major != m_major || minor != m_minor)
        {
            m_inScene = m_pending = true;
            m_major = major;
            m_minor = minor;
            m_entered = ms;
        }
        if (!m_pending || ms - m_entered < 3000u)
            return false;
        m_pending = false;
        return true;
    }

private:
    bool m_inScene = false, m_pending = false;
    int m_major = -1, m_minor = -1;
    uint64_t m_entered = 0u;
};

// The watcher samples a monotonic clock and the renderer's completed-picture counter.
class FrameStats
{
public:
    void reset(uint64_t ms, uint32_t frames)
    {
        *this = {};
        m_since = m_second = ms;
        m_first = m_frames = frames;
    }

    bool sample(uint64_t ms, uint32_t frames)
    {
        const auto elapsed = ms - m_second;
        if (elapsed < 1000u)
            return false;
        const double fps = rate(elapsed, frames - m_frames);
        m_worst = m_sampled ? std::min(m_worst, fps) : fps;
        m_sampled = true;
        m_missed += missedIn(elapsed, frames - m_frames);
        m_second = ms;
        m_frames = frames;
        if (fps >= 27.0)
        {
            m_slow = 0u;
            m_marked = false;
            return false;
        }
        m_slow += elapsed;
        if (m_slow <= 2000u || m_marked)
            return false;
        m_marked = true;
        return true;
    }

    double mean(uint64_t ms, uint32_t frames) const { return rate(ms - m_since, frames - m_first); }
    double worst(uint64_t ms, uint32_t frames) const { return m_sampled ? m_worst : mean(ms, frames); }
    uint32_t missed(uint64_t ms, uint32_t frames) const { return m_missed + missedIn(ms - m_second, frames - m_frames); }

private:
    static double rate(uint64_t ms, uint32_t frames) { return ms ? frames * 1000.0 / ms : 0.0; }
    static uint32_t missedIn(uint64_t ms, uint32_t frames)
    {
        const auto due = static_cast<uint32_t>((ms * 30u + 500u) / 1000u);
        return due > frames ? due - frames : 0u;
    }
    uint64_t m_since = 0u, m_second = 0u, m_slow = 0u;
    uint32_t m_first = 0u, m_frames = 0u, m_missed = 0u;
    double m_worst = 0.0;
    bool m_sampled = false, m_marked = false;
};
}
