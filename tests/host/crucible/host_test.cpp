// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Crucible-Host's own tests (LLD-01.8 §8). Until the kernel core's trap entry exists, the test
// plays the core: an upcall stands in for kaos::core::enter, and on_core runs kernel code on a
// virtual core. Page tables are built by hand in the machine's fake RAM.
//
// Controls (built with KAOS_HOST_FLAW, each run on one case, which must fail):
//   1  shootdown IPIs dropped: T1 must report a stale translation
//   2  a table freed after address fences only: T3 must report the cached table
//   3  a descriptor handed over without its clean: the DMA model must report the read
//   4  timers delivered late: the stand-in's deadline check must fail
//   5  a core that idles without looking at its queue: the lost-wakeup check must fire
#include "../support/host_test.hpp"

#include <crucible/barrier.hpp>

#include <cstring>
#include <string>
#include <vector>

#ifndef KAOS_HOST_FLAW
#define KAOS_HOST_FLAW 0
#endif

using namespace kaos::crucible::host;
namespace kc = kaos::crucible;

namespace {

constexpr PhysAddr kRam = 0x8000'0000;

// Hand-built Sv39 tables in fake RAM: a bump allocator of zeroed table pages from +1 MiB.
struct Tables {
    HostMachine& m;
    PhysAddr next = kRam + (1 << 20);
    PhysAddr root;
    explicit Tables(HostMachine& mm) : m(mm) { root = page(); }
    PhysAddr page()
    {
        PhysAddr p = next;
        next += 4096;
        std::memset(m.phys(p, 4096), 0, 4096);
        return p;
    }
    std::uint64_t& pte(PhysAddr table, std::uint64_t index)
    {
        return *reinterpret_cast<std::uint64_t*>(m.phys(table + index * 8, 8));
    }
    // Maps one 4 KiB page; returns the L0 table that holds it.
    PhysAddr map(VirtAddr va, PhysAddr pa, std::uint64_t flags)
    {
        PhysAddr t = root;
        for (int lvl = 2; lvl > 0; lvl--) {
            std::uint64_t& e = pte(t, va >> (12 + 9 * lvl) & 511);
            if (!(e & PTE_V)) e = make_pte(page(), PTE_V);
            t = pte_pa(e);
        }
        pte(t, va >> 12 & 511) = make_pte(pa, flags | PTE_V | PTE_A | PTE_D);
        return t;
    }
    void unmap(VirtAddr va)
    {
        PhysAddr t = root;
        for (int lvl = 2; lvl > 0; lvl--) t = pte_pa(pte(t, va >> (12 + 9 * lvl) & 511));
        pte(t, va >> 12 & 511) = 0;
    }
};

constexpr std::uint64_t kUser = PTE_R | PTE_W | PTE_U;

}  // namespace

// ---- Boot ------------------------------------------------------------------------------------

KTEST_CASE(host_boot, presets)
{
    for (const MachineBuilder& b : {MachineBuilder::qemu_virt(), MachineBuilder::k1(), MachineBuilder::k3(),
                                    MachineBuilder::qemu_virt().paging(Paging::sv48).cores(1)}) {
        auto m = b.build();
        const kaos::boot::ParseResult r = m->boot();
        REQUIRE(r.error == kaos::boot::Error::Ok);
        const kaos::boot::BootFacts& f = m->facts();
        CHECK(f.cores == b.config().cores);
        CHECK(f.timebase_hz == b.config().timebase_hz);
        CHECK(f.boot_hart == 0x100);
        CHECK(f.harts[f.boot_index].hartid == 0x100);
        CHECK(f.harts[0].mmu == (b.config().paging == Paging::sv48 ? 48 : 39));
        CHECK(f.intc.kind == (b.config().intc == Intc::aia ? kaos::boot::IntcKind::AiaMsi : kaos::boot::IntcKind::Plic));
        CHECK(f.console.base == b.config().uart);
        std::uint64_t ram = 0;
        for (std::uint32_t i = 0; i < f.ram_count; i++) ram += f.ram[i].size;
        std::uint64_t want = 0;
        for (const Bank& k : b.config().ram) want += k.bytes;
        CHECK(ram == want);
        CHECK(f.reserved_count == b.config().reserved.size());
        CHECK(f.harts[0].ext.has(kaos::boot::Ext::zicbom) && f.harts[0].cbom == 64);
    }
    // A feature turned off is absent from the facts.
    auto m = MachineBuilder::qemu_virt().feature(Feature::svpbmt, false).feature(Feature::sstc, false).build();
    REQUIRE(m->boot().error == kaos::boot::Error::Ok);
    CHECK(!m->facts().harts[0].ext.has(kaos::boot::Ext::svpbmt));
    CHECK(!m->facts().harts[0].ext.has(kaos::boot::Ext::sstc));
}

KTEST_CASE(host_boot, board_blobs)
{
    // The real boards' own descriptions, through the same reader.
    struct Blob {
        const char* file;
        std::uint32_t cores;
    } blobs[] = {{"qemu-virt-plic-4.dtb", 4}, {"qemu-virt-aia-4.dtb", 4}, {"k1-orangepi-rv2.dtb", 8},
                 {"k3-vendor-pico-itx.dtb", 8}};
    for (const Blob& b : blobs) {
        auto m = MachineBuilder::qemu_virt().dtb_from_file(std::string(KAOS_TEST_DTB_DIR "/") + b.file).build();
        const kaos::boot::ParseResult r = m->boot();
        CHECK_MSG(r.error == kaos::boot::Error::Ok, b.file);
        CHECK_MSG(m->facts().cores == b.cores, b.file);
    }
}

KTEST_CASE(host_boot, no_memory_refused)
{
    // A blob with no /memory is refused as on RV64. (The writer with no RAM banks.)
    auto m = MachineBuilder::qemu_virt().build();
    Config c = m->config();
    c.ram.clear();
    HostMachine bare(c);
    CHECK(bare.boot().error == kaos::boot::Error::NoRam);
}

// ---- Physical memory, the recorder, the driver -----------------------------------------------

KAOS_HOST_TEST(host_mem, phys, MachineBuilder::qemu_virt())
{
    std::byte* p = m.phys(kRam + 4096, 8);
    REQUIRE(p != nullptr);
    CHECK(m.phys_of(p) == kRam + 4096);
    CHECK(m.phys(kRam + (256ull << 20) - 8, 8) != nullptr);
    CHECK(m.phys_of(&p) == std::nullopt);
    m.add_device_window(0x1000'0000, 0x100);
    // Each refused access is a failure of the test; check them, then clear by taking a copy.
    CHECK(m.phys(kRam - 8, 8) == nullptr);
    CHECK(m.phys(kRam + (256ull << 20) - 4, 8) == nullptr);
    CHECK(m.phys(0x1000'0010, 4) == nullptr);
    CHECK(m.failures().size() == 3);
    CHECK(m.failures()[0].find("out-of-range physical access 0x7ffffff8") != std::string::npos);
    CHECK(m.failures()[2].find("device window") != std::string::npos);
    const_cast<std::vector<std::string>&>(m.failures()).clear();   // expected
}

KTEST_CASE(host_mem, recorder_ring)
{
    Recorder r(4);
    for (int i = 0; i < 10; i++) r.add(0, Kind::idle, std::uint64_t(i));
    CHECK(r.dropped() == 6);
    CHECK(r.mark() == 10);
    const auto v = r.since(0);
    REQUIRE(v.size() == 4);
    CHECK(v[0].seq == 6 && v[0].args[0] == 6 && v[3].seq == 9);
    CHECK(r.since(8).size() == 2);
    CHECK(r.count(Kind::idle) == 4 && r.count(Kind::idle, 1) == 0);
}

KAOS_HOST_TEST(host_panic, halt_returns_to_test, MachineBuilder::qemu_virt())
{
    REQUIRE(m.boot().error == kaos::boot::Error::Ok);
    m.set_upcall([&](std::uint32_t, const Delivery&) { m.halt("boom"); });
    m.on_core(0, [&] { m.timer_arm(m.time_now() + 10); });
    CHECK(m.run_until_quiescent() == RunResult::panicked);
    CHECK(m.panicked() && m.panic_message() == "boom");
    CHECK(m.record().count(Kind::panic) == 1);
}

KAOS_HOST_TEST(host_start, cores, MachineBuilder::qemu_virt())
{
    REQUIRE(m.boot().error == kaos::boot::Error::Ok);
    static std::vector<std::uint32_t> ran;
    ran.clear();
    m.faults().fail_core_start[2] = true;
    m.on_core(0, [&] {
        CHECK(m.start_core(1, [](std::uint32_t c) { ran.push_back(c); }));
        CHECK(!m.start_core(2, [](std::uint32_t c) { ran.push_back(c); }));
        CHECK(m.start_core(3, [](std::uint32_t c) { ran.push_back(c); }));
    });
    CHECK((ran == std::vector<std::uint32_t>{1, 3}));
    CHECK(m.core(1).started && !m.core(2).started);
    CHECK(m.record().count(Kind::fault_injected) == 1);
}

// ---- Time ------------------------------------------------------------------------------------

KAOS_HOST_TEST(host_clock, timer, MachineBuilder::qemu_virt().cores(2))
{
    REQUIRE(m.boot().error == kaos::boot::Error::Ok);
#if KAOS_HOST_FLAW == 4
    m.faults().late_timers = true;
#endif
    struct Fire {
        std::uint32_t core;
        std::uint64_t at;
    };
    std::vector<Fire> fired;
    m.set_upcall([&](std::uint32_t c, const Delivery& d) {
        if (d.cause == Cause::timer) fired.push_back({c, m.time_now()});
    });
    m.on_core(0, [&] { CHECK(m.start_core(1, [](std::uint32_t) {})); });
    m.on_core(0, [&] { m.timer_arm(100); });
    m.on_core(1, [&] { m.timer_arm(50); });
    CHECK(m.run_until_quiescent() == RunResult::quiescent);
    REQUIRE(fired.size() == 2);   // each once, at its core, in deadline order
    CHECK(fired[0].core == 1 && fired[1].core == 0);
    CHECK_MSG(fired[0].at == 50 && fired[1].at == 100, "a timer was handled late");
    CHECK(m.record().count(Kind::timer_arm) == 2 && m.record().count(Kind::timer_fire) == 2);
}

KAOS_HOST_TEST(host_clock, sbi_timer_without_sstc, MachineBuilder::qemu_virt().feature(Feature::sstc, false))
{
    REQUIRE(m.boot().error == kaos::boot::Error::Ok);
    m.on_core(0, [&] { m.timer_arm(5); });
    CHECK(m.record().count(Kind::timer_arm) == 0 && m.record().count(Kind::sbi_call) == 1);
}

KTEST_CASE(host_clock, drift)
{
    VirtualClock c(10'000'000);
    c.set_drift_ppm(1000);   // the core's clock runs 0.1 % fast
    c.advance(1'000'000'000);
    CHECK(c.ticks() == 10'010'000);
    c.advance_to_ticks(20'020'000);
    CHECK(c.ticks() >= 20'020'000 && c.ticks() < 20'020'003);
}

// ---- Determinism -----------------------------------------------------------------------------

KTEST_CASE(host_sequential, determinism)
{
    auto run = [](std::uint64_t seed) {
        auto m = MachineBuilder::qemu_virt().seed(seed).shuffle(true).build();
        m->boot();
        for (std::uint32_t c = 1; c < 4; c++) m->on_core(0, [&] { m->start_core(c, [](std::uint32_t) {}); });
        int n = 0;
        m->set_upcall([&](std::uint32_t, const Delivery&) {
            if (n++ < 200) m->timer_arm(m->time_now() + 1 + std::uint64_t(n % 7));
            m->send_ipi(0b1111 & ~(1u << m->current_core()), Ipi::kick);
            if (n > 150) m->idle();
        });
        for (std::uint32_t c = 0; c < 4; c++) m->on_core(c, [&] { m->timer_arm(c + 1); });
        m->run_until([&] { return n >= 400; });
        std::vector<std::uint64_t> v;
        for (const Record& r : m->record().since(0)) {
            v.push_back(std::uint64_t(r.kind) << 40 | std::uint64_t(r.core) << 32 | r.args[0]);
        }
        return v;
    };
    const auto a = run(7), b = run(7), c = run(8);
    CHECK(a.size() > 400);
    CHECK(a == b);
    CHECK(a != c);   // another seed, another schedule
}

// ---- The TLB model -----------------------------------------------------------------------------

namespace {
bool g_flush_all = true;

// The stand-in kernel's shootdown handler: flush the space, as the IPI asked.
void shootdown_upcall(HostMachine& m, std::uint32_t c, const Delivery& d)
{
    if (d.cause == Cause::ipi && d.source == std::uint32_t(Ipi::shootdown)) {
        if (g_flush_all)
            m.sfence(m.core(c).asid, std::nullopt);
        else
            m.sfence(m.core(c).asid, 0x4000);   // an address fence: leaves only
    }
}
}  // namespace

KAOS_HOST_TEST(host_tlb, stale_after_free, MachineBuilder::qemu_virt().cores(2))
{
    REQUIRE(m.boot().error == kaos::boot::Error::Ok);
#if KAOS_HOST_FLAW == 1
    m.faults().drop_shootdowns = true;
#endif
    g_flush_all = true;
    m.set_upcall([&](std::uint32_t c, const Delivery& d) { shootdown_upcall(m, c, d); });
    Tables t(m);
    const PhysAddr frame = kRam + (8 << 20);
    t.map(0x4000, frame, kUser);
    m.on_core(0, [&] { CHECK(m.start_core(1, [](std::uint32_t) {})); });
    for (std::uint32_t c : {0u, 1u})
        m.on_core(c, [&] {
            m.switch_space(t.root, 5);
            m.resume_user(c);   // prefetch: every leaf of the space enters the TLB
        });
    CHECK(m.translate(0, 0x4000, true, false, true) == frame);
    CHECK(m.core(1).tlb.lookup(5, 0x4000) != nullptr);
    // Unmap on core 0: clear the PTE, fence locally, shoot down core 1, then free the frame.
    m.on_core(0, [&] {
        t.unmap(0x4000);
        m.sfence(5, 0x4000);
        m.send_ipi(1u << 1, Ipi::shootdown);
    });
    m.run_until_quiescent();
    CHECK(m.check_unmapped(5, 0x4000, 4096).empty());   // T2
    m.on_core(0, [&] { m.note_frame_free(frame >> 12); });
}

KTEST_CASE(host_tlb, prefetch)
{
    // The same flawed unmap (no shootdown at all) on a core that never touched the page: with
    // prefetch off it passes T1, with prefetch on (the default) T1 catches it.
    for (bool prefetch : {false, true}) {
        auto m = MachineBuilder::qemu_virt().cores(2).tlb_prefetch(prefetch).build();
        REQUIRE(m->boot().error == kaos::boot::Error::Ok);
        Tables t(*m);
        const PhysAddr frame = kRam + (8 << 20);
        t.map(0x4000, frame, kUser);
        m->on_core(0, [&] { m->start_core(1, [](std::uint32_t) {}); });
        m->on_core(1, [&] {
            m->switch_space(t.root, 5);
            m->resume_user(1);
        });
        m->on_core(0, [&] {
            t.unmap(0x4000);
            m->note_frame_free(frame >> 12);
        });
        const auto found = m->check_tlb();
        CHECK(found.empty() == !prefetch);
        if (prefetch) CHECK(!found.empty() && found[0].find("stale translation: core 1 asid 5 va 0x4000") == 0);
    }
}

KAOS_HOST_TEST(host_tlb, nonleaf, MachineBuilder::qemu_virt().cores(2))
{
    REQUIRE(m.boot().error == kaos::boot::Error::Ok);
    g_flush_all = KAOS_HOST_FLAW != 2;
    m.set_upcall([&](std::uint32_t c, const Delivery& d) { shootdown_upcall(m, c, d); });
    Tables t(m);
    const PhysAddr l0 = t.map(0x4000, kRam + (8 << 20), kUser);
    m.on_core(0, [&] { m.start_core(1, [](std::uint32_t) {}); });
    m.on_core(1, [&] { m.switch_space(t.root, 5); });
    CHECK(m.translate(1, 0x4000, false, false, true).has_value());   // core 1 caches the tables
    // Free the L0 table: clear its pointer in L1, fence, shoot down, then free.
    m.on_core(0, [&] {
        m.switch_space(t.root, 5);
        PhysAddr l1 = pte_pa(t.pte(t.root, 0));
        t.pte(l1, 0) = 0;
        if (g_flush_all)
            m.sfence(5, std::nullopt);
        else
            m.sfence(5, 0x4000);
        m.send_ipi(1u << 1, Ipi::shootdown);
    });
    m.run_until_quiescent();
    m.on_core(0, [&] { m.note_frame_free(l0 >> 12); });
}

// ---- The DMA model -----------------------------------------------------------------------------

namespace {
struct NonCoherent {
    NonCoherent()
    {
        kaos::crucible::CacheFacts f;
        f.cbom_block = 64;
        f.coherent_dma = false;
        kc::cache::set_facts(f);
    }
    ~NonCoherent() { kc::cache::set_facts({}); }
};
}  // namespace

KAOS_HOST_TEST(host_dma, clean_before_read, MachineBuilder::qemu_virt())
{
    NonCoherent nc;
    const PhysAddr ring = kRam + (16 << 20);
    m.dma().declare_noncoherent(ring, 4096);
    std::byte* p = m.phys(ring, 4096);
    m.dma().cpu_write(ring, 128);   // the driver writes two descriptors
#if KAOS_HOST_FLAW == 3
    kc::dma_fence();                 // the fence alone: no clean
#else
    kc::dma_fence(p, 128);           // clean both blocks, then the fence
#endif
    m.dma().device_read(ring, 128);
    for (const std::string& v : m.check_dma()) std::fprintf(stderr, "DMA: %s\n", v.c_str());
    CHECK(m.check_dma().empty());
    CHECK(m.record().count(Kind::cbo_clean) == (KAOS_HOST_FLAW == 3 ? 0 : 2));

    // Without the fence: the clean alone is not a handover.
    m.dma().clear_reports();
    m.dma().cpu_write(ring + 128, 64);
    kc::cache::clean(p + 128, 64);
    m.dma().device_read(ring + 128, 64);
    REQUIRE(m.check_dma().size() == 1);
    CHECK(m.check_dma()[0].find("descriptor published without dma_fence") == 0);
    m.dma().clear_reports();
}

KAOS_HOST_TEST(host_dma, inval_after_write, MachineBuilder::qemu_virt())
{
    NonCoherent nc;
    const PhysAddr buf = kRam + (16 << 20);
    m.dma().declare_noncoherent(buf, 4096);
    std::byte* p = m.phys(buf, 4096);
    m.dma().cpu_read(buf, 64);          // the CPU had the line
    m.dma().device_write(buf, 64);      // the device fills the buffer
    kc::cache::flush(p, 64);            // completion: flush, then read
    m.dma().cpu_read(buf, 64);
    CHECK(m.check_dma().empty());
    m.dma().cpu_read(buf + 64, 64);     // without the flush: stale
    m.dma().device_write(buf + 64, 64);
    m.dma().cpu_read(buf + 64, 64);
    REQUIRE(m.check_dma().size() == 1);
    CHECK(m.check_dma()[0].find("stale CPU read") == 0);
    m.dma().clear_reports();
}

KAOS_HOST_TEST(host_dma, partial_block, MachineBuilder::qemu_virt())
{
    NonCoherent nc;
    const PhysAddr buf = kRam + (16 << 20);
    m.dma().declare_noncoherent(buf, 4096);
    kc::cache::clean(m.phys(buf, 4096) + 8, 16);
    REQUIRE(m.dma().warnings().size() == 1);
    CHECK(m.dma().warnings()[0].find("partial block") == 0);
    kc::cache::clean(m.phys(buf, 4096), 64);
    CHECK(m.dma().warnings().size() == 1);
}

KAOS_HOST_TEST(host_dma, eviction, MachineBuilder::qemu_virt().evict_rate_ppm(1'000'000).seed(3))
{
    // An eviction writes a dirty block back early; legal, and the device then reads it clean.
    const PhysAddr buf = kRam + (16 << 20);
    m.dma().declare_noncoherent(buf, 4096);
    m.dma().cpu_write(buf, 64);
    CHECK(m.dma().state(buf) == DmaModel::State::Clean);
}

// ---- The interrupt controller ------------------------------------------------------------------

KAOS_HOST_TEST(host_intc, plic, MachineBuilder::qemu_virt())
{
    REQUIRE(m.boot().error == kaos::boot::Error::Ok);
    std::vector<std::uint32_t> claimed;
    bool complete = true, ack = false;
    m.set_upcall([&](std::uint32_t, const Delivery& d) {
        if (d.cause != Cause::interrupt) return;
        if (auto l = m.claim()) {
            claimed.push_back(*l);
            if (ack) m.intc().lower_wired(*l);   // the driver services the device
            if (complete) m.complete(*l);
        }
    });
    m.on_core(0, [&] {
        m.line_route(10, 0);
        m.line_route(11, 0);
        m.line_unmask(10);
    });
    m.intc().raise_wired(11, true);              // masked: held, not lost
    m.intc().raise_wired(10, false);             // edge: one latched delivery
    m.run_until_quiescent(10);
    CHECK((claimed == std::vector<std::uint32_t>{10}));
    m.on_core(0, [&] { m.line_unmask(11); });
    complete = false;                            // a level line, claimed, not completed:
    m.run_until_quiescent(10);                   // not offered again
    CHECK((claimed == std::vector<std::uint32_t>{10, 11}));
    CHECK(m.check_lines().size() == 1 && m.check_lines()[0] == "line 11 claimed on core 0, never completed");
    complete = ack = true;
    m.on_core(0, [&] { m.complete(11); });       // still raised: pending again, once serviced gone
    m.run_until_quiescent(10);
    CHECK(claimed.size() == 3 && claimed[2] == 11);
    CHECK(m.check_lines().empty());
}

KAOS_HOST_TEST(host_intc, aia, MachineBuilder::k3())
{
    REQUIRE(m.boot().error == kaos::boot::Error::Ok);
    std::vector<std::uint32_t> claimed;
    m.set_upcall([&](std::uint32_t, const Delivery& d) {
        if (d.cause != Cause::interrupt) return;
        if (auto l = m.claim()) {
            claimed.push_back(*l);
            if (*l < 0x8000'0000u) m.complete(*l);
        }
    });
    m.on_core(0, [&] {
        m.line_route(10, 0);
        m.line_unmask(10);
    });
    m.intc().raise_wired(10, true);
    m.run_until_quiescent(10);
    CHECK(claimed.size() == 1);                  // forwarding cleared it; still raised, no re-offer
    m.on_core(0, [&] {
        m.line_mask(10);
        m.line_unmask(10);                       // SETIPNUM_LE: the raised input is pending again
    });
    m.run_until_quiescent(10);
    CHECK(claimed.size() == 2);
    m.intc().lower_wired(10);
    m.intc().raise_wired(10, true);              // a new assertion
    m.run_until_quiescent(10);
    CHECK(claimed.size() == 3);
    m.intc().raise_msi(42, 0);
    m.run_until_quiescent(10);
    CHECK(claimed.size() == 4 && claimed[3] == (42u | 0x8000'0000u));
    // The checks: unmask twice, a complete without a claim.
    m.on_core(0, [&] {
        m.line_unmask(10);
        m.complete(12);
    });
    const auto e = m.check_lines();
    CHECK(e.size() == 2);
}

KAOS_HOST_TEST(host_intc, ipis_and_spurious, MachineBuilder::qemu_virt())
{
    REQUIRE(m.boot().error == kaos::boot::Error::Ok);
    for (std::uint32_t c = 1; c < 4; c++) m.on_core(0, [&] { m.start_core(c, [](std::uint32_t) {}); });
    std::vector<std::uint32_t> got;
    m.set_upcall([&](std::uint32_t c, const Delivery& d) {
        if (d.cause == Cause::ipi) got.push_back(c);
        if (d.cause == Cause::interrupt) CHECK(m.claim() == 33u);   // the spurious line
    });
    m.faults().ipi_delay_steps = 5;
    m.on_core(0, [&] { m.send_ipi(0b1110, Ipi::kick); });
    CHECK(m.record().count(Kind::sbi_call) == 3);   // PLIC machines send IPIs through SBI
    m.faults().spurious_interrupt_line = 33;
    m.run_until_quiescent(100);
    CHECK((got == std::vector<std::uint32_t>{1, 2, 3}));
    CHECK(m.record().count(Kind::fault_injected) == 1);
}

// ---- Idle --------------------------------------------------------------------------------------

KAOS_HOST_TEST(host_idle, lost_wakeup, MachineBuilder::qemu_virt())
{
    REQUIRE(m.boot().error == kaos::boot::Error::Ok);
    std::uint32_t queued = 0;
    [[maybe_unused]] std::uint32_t ran = 0;
    m.set_queue_length([&](std::uint32_t) { return queued; });
    m.set_upcall([&](std::uint32_t, const Delivery& d) {
        if (d.cause == Cause::ipi) queued++;     // a wake made a thread runnable
#if KAOS_HOST_FLAW != 5
        while (queued) {                         // the scheduler runs what is queued...
            queued--;
            ran++;
        }
#endif
        m.idle();                                // ...and only then waits
    });
    m.on_core(0, [&] { m.send_ipi(1, Ipi::kick); });
    m.run_until_quiescent();
    CHECK(m.core(0).idle);
#if KAOS_HOST_FLAW != 5
    CHECK(ran == 1);
#endif
}
