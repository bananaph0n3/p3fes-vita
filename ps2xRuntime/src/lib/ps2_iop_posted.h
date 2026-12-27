#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <utility>
#include <vector>

// EE -> IOP DMA on its way (ps2_iop_host.cpp): the bytes as the EE sent them and the IOP time at which they arrive. The game
// thread puts them in and goes on; whoever runs the IOP writes each one when the IOP gets to its time, in the order sent.
// One thread puts in. Only the thread that holds the IOP takes out.
class Ps2IopPostedDma
{
public:
    struct Transfer
    {
        uint64_t at = 0u; // in EE cycles, as the IOP's clock is counted
        uint32_t source = 0u, destination = 0u;
        std::vector<uint8_t> bytes;
    };
    static constexpr uint64_t kNone = ~uint64_t{0};
    static constexpr size_t kMostTransfers = 128u, kMostBytes = 512u * 1024u;

    // False, and the transfer is left as it was: too much is waiting already.
    bool push(Transfer &transfer)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_waiting.size() >= kMostTransfers || m_bytes + transfer.bytes.size() > kMostBytes)
            return false;
        m_bytes += transfer.bytes.size();
        m_waiting.push_back(std::move(transfer));
        m_first.store(m_waiting.front().at);
        return true;
    }
    [[nodiscard]] uint64_t first() const noexcept { return m_first.load(); }

    // Writes what has arrived by `delivered`.
    template <class Apply>
    void applyDue(uint64_t delivered, Apply &&apply)
    {
        while (first() != kNone && first() <= delivered)
            apply(take());
    }
    // How much of `step` the IOP may run from `delivered` (after applyDue) before the next one arrives.
    [[nodiscard]] uint64_t room(uint64_t delivered, uint64_t step) const noexcept
    {
        const uint64_t next = first();
        return next != kNone && next - delivered < step ? next - delivered : step;
    }
    // All of them, each with the IOP run up to its time: before the EE touches the IOP in any other way.
    template <class Run, class Apply>
    void flush(uint64_t &delivered, Run &&run, Apply &&apply)
    {
        while (first() != kNone)
        {
            if (first() > delivered)
            {
                run(first() - delivered);
                delivered = first();
            }
            apply(take());
        }
    }

private:
    Transfer take()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        Transfer transfer = std::move(m_waiting.front());
        m_waiting.pop_front();
        m_bytes -= transfer.bytes.size();
        m_first.store(m_waiting.empty() ? kNone : m_waiting.front().at);
        return transfer;
    }

    std::mutex m_mutex;
    std::deque<Transfer> m_waiting;
    size_t m_bytes = 0u;
    std::atomic<uint64_t> m_first{kNone};
};
