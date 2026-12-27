// Host test of ps2_iop_posted.h, the EE -> IOP DMA that no longer waits for the IOP: every transfer reaches the IOP at the same
// IOP time, in the same order and with the same bytes as when the game thread did it itself at the call, whatever the worker
// does in between; and every other look at the IOP finds the same. Then the same with a real worker thread.
#include "../../ps2_iop_posted.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>

#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)
struct Seen { uint64_t time, what; bool operator==(const Seen &o) const { return time == o.time && what == o.what; } };
struct Iop
{
    uint64_t delivered = 0u;
    std::vector<Seen> seen;
    void write(uint64_t id) { seen.push_back({delivered, id}); }
};

int main()
{
    constexpr uint64_t lag = 8000u * 295u, rpcLag = 33000u * 295u, field = 4921000u;
    std::mt19937_64 rng(7);
    unsigned long long transfers = 0u, syncs = 0u;
    for (int round = 0; round < 3000; ++round)
    {
        Iop iop;
        std::vector<Seen> expected; // where the call itself would have put each one, the IOP being where it is at the call
        Ps2IopPostedDma dma;
        uint64_t posted = 0u, id = 0u;
        const auto apply = [&](const Ps2IopPostedDma::Transfer &t) {
            CHECK(t.bytes.size() == t.source && std::all_of(t.bytes.begin(), t.bytes.end(), [&](uint8_t b) { return b == static_cast<uint8_t>(t.destination); }));
            iop.write(t.destination);
        };
        const auto run = [&](uint64_t cycles) { iop.delivered += cycles; };
        const auto worker = [&](uint64_t cycles) { // the worker's loop, as far as `cycles` go
            dma.applyDue(iop.delivered, apply);
            while (cycles != 0u && iop.delivered < posted)
            {
                const uint64_t step = dma.room(iop.delivered, std::min({posted - iop.delivered, cycles, uint64_t{36864}}));
                CHECK(step != 0u);
                run(step);
                cycles -= step;
                dma.applyDue(iop.delivered, apply);
            }
        };
        for (int event = 0; event < 400; ++event)
        {
            const unsigned kind = rng() % 10u;
            if (kind < 3u) // the EE's clock goes on, now and then by a whole field
                posted += rng() % (rng() % 8u ? 300000u : field);
            else if (kind < 5u)
                worker(rng() % 2000000u);
            else if (kind < 8u) // a DMA
            {
                const uint64_t at = posted > lag ? posted - lag : 0u;
                expected.push_back({std::max(iop.delivered, at), ++id});
                Ps2IopPostedDma::Transfer t{at, static_cast<uint32_t>(1u + rng() % 9000u), static_cast<uint32_t>(id), {}};
                t.bytes.assign(t.source, static_cast<uint8_t>(id));
                if (!dma.push(t)) // too much waiting: the call does it, after the ones before
                {
                    CHECK(t.bytes.size() == t.source);
                    dma.flush(iop.delivered, run, apply);
                    iop.delivered = std::max(iop.delivered, at);
                    apply(t);
                }
                ++transfers;
            }
            else // the EE touches the IOP otherwise (call, memory access, module): it sees everything sent before
            {
                const uint64_t behind = kind == 8u ? rpcLag : 0u, to = posted > behind ? posted - behind : 0u;
                dma.flush(iop.delivered, run, apply);
                iop.delivered = std::max(iop.delivered, to);
                CHECK(iop.seen.size() == expected.size() && iop.delivered <= std::max(posted, to));
                ++syncs;
            }
        }
        dma.flush(iop.delivered, run, apply);
        CHECK(iop.seen == expected);
    }

    // a worker thread that takes while the game thread puts in, as in ps2_iop_host.cpp
    Ps2IopPostedDma dma;
    std::mutex iop;
    std::atomic<uint64_t> posted{0};
    std::atomic<bool> stop{false};
    uint64_t delivered = 0u, next = 1u;
    const auto apply = [&](const Ps2IopPostedDma::Transfer &t) {
        CHECK(t.destination == next++ && t.bytes.size() == t.source && t.bytes.back() == static_cast<uint8_t>(t.destination) && delivered >= t.at);
    };
    const auto run = [&](uint64_t cycles) { delivered += cycles; };
    std::thread worker([&] {
        while (!stop.load())
        {
            std::lock_guard<std::mutex> lock(iop);
            dma.applyDue(delivered, apply);
            const uint64_t p = posted.load();
            if (p > delivered)
            {
                run(dma.room(delivered, std::min<uint64_t>(p - delivered, 36864u)));
                dma.applyDue(delivered, apply);
            }
        }
    });
    uint64_t sent = 0u;
    for (int i = 0; i < 200000; ++i)
    {
        const uint64_t p = posted += rng() % 200000u;
        Ps2IopPostedDma::Transfer t{p > lag ? p - lag : 0u, static_cast<uint32_t>(1u + rng() % 4096u), static_cast<uint32_t>(sent + 1u), {}};
        t.bytes.assign(t.source, static_cast<uint8_t>(t.destination));
        if (dma.push(t))
            ++sent;
        if (i % 7 == 0)
        {
            std::lock_guard<std::mutex> lock(iop);
            dma.flush(delivered, run, apply);
            CHECK(next == sent + 1u);
        }
    }
    stop = true;
    worker.join();
    dma.flush(delivered, run, apply);
    CHECK(next == sent + 1u);
    std::printf("PASS: %llu transfers and %llu other syncs, same times and order; %llu through two threads\n", transfers, syncs,
                static_cast<unsigned long long>(sent));
}
