#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

// Live request `compare`: switches speedups off and on by itself while the user plays, and logs what each one saves. Every
// switch gets blocks of 45 game frames in the order on, off, off, on; the first five frames of a block do not count.
namespace p3fes_self_compare
{
    struct Subject
    {
        const char *name;
        std::function<void(bool)> set;
        bool normal; // the state it goes back to
    };

    class Compare
    {
    public:
        static constexpr int kFrames = 45, kIgnored = 5, kBlocks = 12;

        bool running() const { return !m_subjects.empty(); }

        void start(std::vector<Subject> subjects)
        {
            stop();
            m_subjects = std::move(subjects);
            m_subject = m_block = m_frame = 0;
            begin();
        }

        void stop()
        {
            if (running())
                m_subjects[m_subject].set(m_subjects[m_subject].normal);
            m_subjects.clear();
        }

        // Once per game frame, with the clocks of the game thread (its own running time) and of the wall, in microseconds.
        // Returns what to show, empty when it is over.
        std::string frame(uint64_t ran, uint64_t wall)
        {
            if (!running())
                return {};
            if (m_frame++ == kIgnored)
                m_ran = ran, m_wall = wall;
            if (m_frame <= kIgnored + kFrames)
                return text();
            const bool on = isOn();
            const double cpu = static_cast<double>(ran - m_ran) / kFrames * 0.001, time = static_cast<double>(wall - m_wall) / kFrames * 0.001;
            m_cpu[on].push_back(cpu);
            m_time[on].push_back(time);
            m_frame = 0;
            if (++m_block == kBlocks)
            {
                report();
                m_subjects[m_subject].set(m_subjects[m_subject].normal);
                m_block = 0;
                if (++m_subject == m_subjects.size())
                {
                    m_subject = 0;
                    m_subjects.clear();
                    std::fprintf(stderr, "[compare] done\n");
                    return {};
                }
            }
            begin();
            return text();
        }

    private:
        bool isOn() const { return m_block % 4 == 0 || m_block % 4 == 3; }

        void begin()
        {
            if (m_block == 0)
                for (bool on : {false, true})
                    m_cpu[on].clear(), m_time[on].clear();
            m_subjects[m_subject].set(isOn());
        }

        std::string text() const
        {
            return "comparing " + std::to_string(m_subject * kBlocks + m_block + 1u) + " of " + std::to_string(m_subjects.size() * kBlocks);
        }

        static void mean(const std::vector<double> &v, double &average, double &error)
        {
            average = error = 0.0;
            for (double x : v)
                average += x / static_cast<double>(v.size());
            for (double x : v)
                error += (x - average) * (x - average);
            error = std::sqrt(error / static_cast<double>(v.size() * (v.size() - 1u)));
        }

        void report() const
        {
            double cpu[2], cpuError[2], time[2], timeError[2];
            for (bool on : {false, true})
                mean(m_cpu[on], cpu[on], cpuError[on]), mean(m_time[on], time[on], timeError[on]);
            std::fprintf(stderr, "[compare] %s: game thread %.2f ms off, %.2f on, saves %.2f +- %.2f | frame %.2f ms off, %.2f on\n",
                         m_subjects[m_subject].name, cpu[0], cpu[1], cpu[0] - cpu[1], std::sqrt(cpuError[0] * cpuError[0] + cpuError[1] * cpuError[1]),
                         time[0], time[1]);
        }

        std::vector<Subject> m_subjects;
        size_t m_subject = 0;
        int m_block = 0, m_frame = 0;
        uint64_t m_ran = 0u, m_wall = 0u;
        std::vector<double> m_cpu[2], m_time[2];
    };
}
