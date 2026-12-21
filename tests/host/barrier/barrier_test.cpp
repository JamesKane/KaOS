// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The portable parts of LLD-01.3 on Crucible-Host: the cache block walk (§4.5), the handover's
// choice between a fence and a clean, frame zeroing, the barriers as single events, and
// kstd::cas's results for every order and both widths, alone and under contention. The RV64
// sequences themselves are held by check-codegen.
#include <crucible/barrier.hpp>
#include <kstd/atomic.hpp>

#include <kaos/ktest/ktest.hpp>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

namespace cache = kaos::crucible::cache;
using cache::Op;

namespace {

struct Event {
    Op op;
    std::uintptr_t addr;
};
std::vector<Event> g_events;

void hook(Op op, std::uintptr_t addr) { g_events.push_back({op, addr}); }

// Records cache operations for the life of the guard, with the given facts.
struct Recording {
    explicit Recording(kaos::crucible::CacheFacts f)
    {
        g_events.clear();
        cache::set_facts(f);
        cache::set_hook(hook);
    }
    ~Recording()
    {
        cache::set_hook(nullptr);
        cache::set_facts({});
    }
};

kaos::crucible::CacheFacts noncoherent(std::uint16_t block)
{
    kaos::crucible::CacheFacts f;
    f.cbom_block = block;
    f.coherent_dma = false;
    return f;
}

std::vector<std::uintptr_t> addrs(Op op)
{
    std::vector<std::uintptr_t> v;
    for (const Event& e : g_events)
        if (e.op == op)
            v.push_back(e.addr);
    return v;
}

}  // namespace

KTEST_CASE(barrier_host, block_walk)
{
    Recording r(noncoherent(64));
    alignas(4096) static unsigned char buf[4096];
    const auto base = reinterpret_cast<std::uintptr_t>(buf);

    cache::clean(buf, 0);
    CHECK(g_events.empty());                                     // nothing for an empty range
    cache::clean(buf, 64);
    CHECK((addrs(Op::Clean) == std::vector<std::uintptr_t>{base}));
    g_events.clear();
    cache::clean(buf + 63, 2);                                   // two bytes, two blocks
    CHECK((addrs(Op::Clean) == std::vector<std::uintptr_t>{base, base + 64}));
    g_events.clear();
    cache::flush(buf + 100, 200);                                // [100, 300): blocks 64..256
    CHECK((addrs(Op::Flush) == std::vector<std::uintptr_t>{base + 64, base + 128, base + 192, base + 256}));
    g_events.clear();
    cache::flush(buf, 4096);
    CHECK(addrs(Op::Flush).size() == 64);
    CHECK(addrs(Op::Flush).back() == base + 4096 - 64);
}

KTEST_CASE(barrier_host, no_zicbom)
{
    // Without a usable Zicbom there is nothing to issue (non-coherent DMA is refused earlier).
    kaos::crucible::CacheFacts f;
    f.cbom_block = 0;
    Recording r(f);
    static unsigned char buf[256];
    cache::clean(buf, sizeof buf);
    cache::flush(buf, sizeof buf);
    CHECK(g_events.empty());
}

KTEST_CASE(barrier_host, dma_fence_choice)
{
    alignas(64) static unsigned char desc[128];
    {
        Recording r(kaos::crucible::CacheFacts{});   // coherent: the fence only
        kaos::crucible::dma_fence(desc, sizeof desc);
        CHECK(g_events.size() == 1 && g_events[0].op == Op::DmaFence);
    }
    {
        Recording r(noncoherent(64));                // clean every block, then the fence
        kaos::crucible::dma_fence(desc, sizeof desc);
        CHECK(g_events.size() == 3);
        CHECK(addrs(Op::Clean).size() == 2);
        CHECK(!g_events.empty() && g_events.back().op == Op::DmaFence);
    }
}

KTEST_CASE(barrier_host, zero_frame)
{
    Recording r(kaos::crucible::CacheFacts{});
    auto frame = std::make_unique<unsigned char[]>(4096);
    std::memset(frame.get(), 0xA5, 4096);
    cache::zero_frame(frame.get());
    bool zero = true;
    for (int i = 0; i < 4096; i++)
        zero = zero && frame[i] == 0;
    CHECK(zero);
    CHECK(addrs(Op::ZeroFrame).size() == 1);
}

KTEST_CASE(barrier_host, acquire_release)
{
    std::uint64_t w64 = 0;
    std::uint32_t w32 = 0;
    kaos::crucible::store_release(&w64, std::uint64_t(0x1122334455667788));
    kaos::crucible::store_release(&w32, std::uint32_t(0x99AABBCC));
    CHECK(kaos::crucible::load_acquire(&w64) == 0x1122334455667788u);
    CHECK(kaos::crucible::load_acquire(&w32) == 0x99AABBCCu);

    // Message passing across threads through the pair (TSan checks the ordering claim).
    static std::uint64_t data;
    static std::uint64_t flag;
    data = 0;
    flag = 0;
    std::thread producer([] {
        data = 42;
        kaos::crucible::store_release(&flag, std::uint64_t(1));
    });
    while (kaos::crucible::load_acquire(&flag) == 0) {
    }
    CHECK(data == 42);
    producer.join();
}

template <class T>
static void cas_orders(::kaos::ktest::Context& kt_)
{
    for (std::memory_order o : {std::memory_order_relaxed, std::memory_order_acquire,
                                std::memory_order_release, std::memory_order_acq_rel}) {
        std::atomic<T> a{5};
        T expected = 5;
        CHECK(kstd::cas(a, expected, T(9), o));
        CHECK(a.load(std::memory_order_relaxed) == 9);
        CHECK(expected == 5);
        expected = 5;
        CHECK(!kstd::cas(a, expected, T(11), o));   // fails: expected gets what a holds
        CHECK(expected == 9);
        CHECK(a.load(std::memory_order_relaxed) == 9);
    }
}

KTEST_CASE(barrier_host, cas_results)
{
    cas_orders<std::uint64_t>(kt_);
    cas_orders<std::uint32_t>(kt_);
    std::atomic<std::uint64_t> top{~std::uint64_t(0)};
    std::uint64_t e = ~std::uint64_t(0);
    CHECK(kstd::cas(top, e, std::uint64_t(0), std::memory_order_acq_rel));   // all 64 bits compared
}

KTEST_CASE(barrier_host, cas_contended)
{
    // Four threads each add 10000 through cas retry loops: no update is lost.
    std::atomic<std::uint64_t> counter{0};
    std::vector<std::thread> ts;
    for (int t = 0; t < 4; t++)
        ts.emplace_back([&counter] {
            for (int i = 0; i < 10000; i++) {
                std::uint64_t seen = counter.load(std::memory_order_relaxed);
                while (!kstd::cas(counter, seen, seen + 1, std::memory_order_acq_rel)) {
                }
            }
        });
    for (auto& t : ts)
        t.join();
    CHECK(counter.load(std::memory_order_relaxed) == 40000);
}
