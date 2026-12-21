// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The trap path's portable parts (LLD-01.2 §3, §4.4, §4.5, §4.8, §4.9, §4.12): the frame layout
// (compile time, in frame.hpp), every scause code and interrupt decoded as §4.8's table says, the
// fixup lookup and its status words, the exit sstatus, the frame accessors and the mcontext
// rotation, and the FP and vector switch against a recording Hw: save-on-dirty, zeroing for an
// Initial thread, and the lazy restore's (koid, serial) owner.
// KAOS_TRAP_FLAW_DECODE builds the control: a load page fault decoded as an instruction fetch.
#include <trap.hpp>

#include <kaos/ktest/ktest.hpp>

#include <array>
#include <deque>
#include <string>
#include <vector>

using namespace kaos::crucible::rv64;

namespace {

struct Row {
    u64 code;
    TrapKind kind;
    FaultKind fault;
    Access access;
    bool translation, memory;
};

// §4.8, exceptions. `memory`: the address is stval.
constexpr Row kExceptions[] = {
    {0, TrapKind::Fault, FaultKind::Misaligned, Access::Execute, false, true},
    {1, TrapKind::Fault, FaultKind::Bus, Access::Execute, false, true},
    {2, TrapKind::Fault, FaultKind::Illegal, Access::Read, false, false},
    {3, TrapKind::Fault, FaultKind::Breakpoint, Access::Read, false, false},
    {4, TrapKind::Fault, FaultKind::Misaligned, Access::Read, false, true},
    {5, TrapKind::Fault, FaultKind::Bus, Access::Read, false, true},
    {6, TrapKind::Fault, FaultKind::Misaligned, Access::Write, false, true},
    {7, TrapKind::Fault, FaultKind::Bus, Access::Write, false, true},
    {8, TrapKind::Call, FaultKind::Illegal, Access::Read, false, false},
    {12, TrapKind::Fault, FaultKind::Unmapped, Access::Execute, true, true},
    {13, TrapKind::Fault, FaultKind::Unmapped, Access::Read, true, true},
    {15, TrapKind::Fault, FaultKind::Unmapped, Access::Write, true, true},
    {18, TrapKind::Fault, FaultKind::ControlFlow, Access::Read, false, false},
    {19, TrapKind::Fault, FaultKind::HardwareError, Access::Read, false, false},
};

constexpr u64 kStval = 0x1234'5000, kPc = 0x10'0040;

// CHECK_MSG's message must outlive the case.
const char* keep(std::string s)
{
    static std::deque<std::string> kept;
    return kept.emplace_back(std::move(s)).c_str();
}

}  // namespace

KTEST_CASE(trap, decode_exceptions)
{
    for (u64 code = 0; code < 64; code++) {
        const Cause c = decode(code, kStval, kPc);
        const Row* row = nullptr;
        for (const Row& r : kExceptions)
            if (r.code == code) row = &r;
        if (!row) {   // not possible from U-mode: Illegal, logged
            CHECK_MSG(c.kind == TrapKind::Fault && c.fault == FaultKind::Illegal && c.unexpected,
                      keep("unlisted exception " + std::to_string(code)));
            continue;
        }
        const std::string at = "exception " + std::to_string(code);
        CHECK_MSG(c.kind == row->kind, keep(at));
        CHECK_MSG(!c.unexpected, keep(at));
        if (row->kind == TrapKind::Fault) {
            CHECK_MSG(c.fault == row->fault, keep(at));
            CHECK_MSG(c.access == row->access, keep(at + ": access"));
            CHECK_MSG(c.translation == row->translation, keep(at + ": translation"));
        }
        CHECK_MSG(c.address == (row->memory ? kStval : kPc), keep(at + ": address"));
    }
}

KTEST_CASE(trap, decode_interrupts)
{
    for (u64 code = 0; code < 64; code++) {
        const Cause c = decode(SCAUSE_INTERRUPT | code, kStval, kPc);
        const std::string at = "interrupt " + std::to_string(code);
        switch (code) {
        case 1: CHECK_MSG(c.kind == TrapKind::Software && !c.unexpected, keep(at)); break;
        case 5: CHECK_MSG(c.kind == TrapKind::Timer && !c.unexpected, keep(at)); break;
        case 9: CHECK_MSG(c.kind == TrapKind::External && !c.unexpected, keep(at)); break;
        case 13: CHECK_MSG(c.kind == TrapKind::Ignore && !c.unexpected, keep(at)); break;
        default: CHECK_MSG(c.kind == TrapKind::Ignore && c.unexpected, keep(at)); break;
        }
        CHECK_MSG(c.address == kPc, keep(at));
    }
}

KTEST_CASE(trap, fixups)
{
    const UfixRecord table[] = {{0x100, 0x140, 0x900}, {0x200, 0x204, 0x910}};
    CHECK(find_fixup(table, 0x100) == &table[0]);
    CHECK(find_fixup(table, 0x13c) == &table[0]);
    CHECK(find_fixup(table, 0x140) == nullptr);   // end is one past the last
    CHECK(find_fixup(table, 0x0ff) == nullptr);
    CHECK(find_fixup(table, 0x200) == &table[1]);
    CHECK(find_fixup({}, 0x100) == nullptr);
    for (u64 s = 0; s < 64; s++)
        CHECK_MSG(usercopy_cause(s) == (s == 5 || s == 7 || s == 13 || s == 15), keep(std::to_string(s)));
    CHECK(usercopy_status(13) == 1 && usercopy_status(5) == 1);
    CHECK(usercopy_status(15) == 3 && usercopy_status(7) == 3);
    CHECK(guard_status(2) == 0x201);
}

KTEST_CASE(trap, exit_sstatus)
{
    // Every bit the kernel may hold that must not reach U-mode, plus UXL and SD as the hart has them.
    const u64 uxl = u64(2) << 32, sd = u64(1) << 63;
    const u64 now = uxl | sd | SSTATUS_SIE | SSTATUS_SPP | SSTATUS_SUM | SSTATUS_MXR | SSTATUS_FS_MASK |
                    SSTATUS_VS_MASK;
    const u64 s = compose_sstatus(now, XState::Clean, XState::Off);
    CHECK(s == (uxl | sd | SSTATUS_SPIE | (u64(2) << SSTATUS_FS_SHIFT)));
    CHECK(field_fs(compose_sstatus(0, XState::Initial, XState::Dirty)) == XState::Initial);
    CHECK(field_vs(compose_sstatus(0, XState::Initial, XState::Dirty)) == XState::Dirty);
    // The exit keeps Dirty while the registers on the core are newer than the record.
    ThreadContext t{};
    t.fs = XState::Clean;
    t.vs = XState::Initial;
    t.frame.sstatus = u64(3) << SSTATUS_FS_SHIFT;
    CHECK(exit_fs(t) == XState::Dirty);
    CHECK(exit_vs(t) == XState::Initial);
}

KTEST_CASE(trap, frame_views)
{
    Frame f{};
    frame_init_entry(f, 0x1000, 0x8000, 1, 2, 3, 0x7000);
    CHECK(frame_pc(f) == 0x1000 && frame_sp(f) == 0x8000 && f.x[reg(4)] == 0x7000);
    CHECK(frame_arg(f, 0) == 1 && frame_arg(f, 1) == 2 && frame_arg(f, 2) == 3 && frame_arg(f, 3) == 0);
    CHECK(f.flags == 0 && f.sstatus == 0);
    f.x[reg(17)] = 42;
    CHECK(frame_call_number(f) == 42);
    f.pc = 0x1004;
    frame_rewind_call(f);
    CHECK(f.pc == 0x1000 && (f.flags & FLAG_REWOUND));

    for (unsigned i = 0; i < 31; i++) f.x[i] = 0x100 + i;
    f.sstatus = 0xdead;
    std::array<u64, 32> view{};
    frame_user_view_get(f, view);
    CHECK(view[0] == 0x100 && view[30] == 0x100 + 30 && view[31] == f.pc);
    view[31] = 0x2000;
    view[1] = 0x9000;
    frame_user_view_set(f, view);
    CHECK(f.pc == 0x2000 && frame_sp(f) == 0x9000 && f.sstatus == 0xdead);

    // §4.12: __gregs[0] = pc, __gregs[n] = xn; the rotation round-trips.
    std::array<u64, 32> g{};
    frame_to_gregs(f, g);
    CHECK(g[0] == f.pc && g[1] == f.x[reg(1)] && g[2] == frame_sp(f) && g[31] == f.x[reg(31)]);
    Frame h{};
    frame_from_gregs(h, g);
    for (unsigned i = 0; i < 31; i++) CHECK(h.x[i] == f.x[i]);
    CHECK(h.pc == f.pc);
}

namespace {

// The registers of one core, and every routine called.
struct Hw {
    u64 fp_regs = 0xbad;   // stands for f0-f31: whose values they are
    u64 vec_regs = 0xbad;
    std::vector<std::string> log;
    void fp_save(FpArea& a) { a.f[0] = fp_regs; log.push_back("fp_save"); }
    void fp_restore(const FpArea& a) { fp_regs = a.f[0]; log.push_back("fp_restore"); }
    void fp_zero() { fp_regs = 0; log.push_back("fp_zero"); }
    void vec_save(ThreadContext& t) { t.vcsr.vl = vec_regs; log.push_back("vec_save"); }
    void vec_restore(const ThreadContext& t) { vec_regs = t.vcsr.vl; log.push_back("vec_restore"); }
    void vec_zero() { vec_regs = 0; log.push_back("vec_zero"); }
};

// A thread that ran and wrote its FP (and vector) registers: what the entry would capture.
void ran_and_wrote(Hw& hw, ThreadContext& t, u64 value, bool vec)
{
    hw.fp_regs = value;
    t.frame.sstatus = u64(XState::Dirty) << SSTATUS_FS_SHIFT;
    if (vec) {
        hw.vec_regs = value;
        t.frame.sstatus |= u64(XState::Dirty) << SSTATUS_VS_SHIFT;
    }
}
void ran_clean(ThreadContext& t) { t.frame.sstatus = (u64(t.fs) << SSTATUS_FS_SHIFT) | (u64(t.vs) << SSTATUS_VS_SHIFT); }

}  // namespace

KTEST_CASE(trap, ctx_switch)
{
    Hw hw;
    CoreCtx core{OWNER_IS_NONE, OWNER_IS_NONE};
    ThreadContext a, b, c;
    ctx_init(a, true);
    ctx_init(b, true);
    ctx_init(c, false);
    CHECK(a.fs == XState::Initial && a.vs == XState::Initial && c.vs == XState::Off);

    // A starts Initial on a core of unknown contents: both zeroed.
    ctx_enter(hw, core, a, 2);
    CHECK(hw.fp_regs == 0 && hw.vec_regs == 0);
    CHECK(core.fp == OWNER_IS_ZERO);
    ran_and_wrote(hw, a, 0xa1, true);
    ctx_leave(hw, core, a, 2);
    CHECK(a.fs == XState::Clean && a.vs == XState::Clean && a.fp_serial == 1);
    CHECK(a.fp.f[0] == 0xa1 && a.vcsr.vl == 0xa1);
    CHECK(field_fs(a.frame.sstatus) == XState::Clean);   // the record is the truth now

    // B, Initial: must not see A's registers.
    ctx_enter(hw, core, b, 3);
    CHECK(hw.fp_regs == 0 && hw.vec_regs == 0);
    ran_and_wrote(hw, b, 0xb1, false);
    ctx_leave(hw, core, b, 3);

    // A again: restored from its record.
    hw.log.clear();
    ctx_enter(hw, core, a, 2);
    CHECK(hw.fp_regs == 0xa1 && hw.vec_regs == 0xa1);
    CHECK(hw.log == (std::vector<std::string>{"fp_restore", "vec_restore"}));

    // Lazy restore: A leaves without touching FP and comes back: nothing moves.
    ran_clean(a);
    hw.log.clear();
    ctx_leave(hw, core, a, 2);
    ctx_enter(hw, core, a, 2);
    CHECK(hw.log.empty());

    // Save-on-dirty: C never uses FP; a thousand switches save nothing.
    hw.log.clear();
    for (int i = 0; i < 1000; i++) {
        ctx_enter(hw, core, c, 4);
        ran_clean(c);
        ctx_leave(hw, core, c, 4);
    }
    CHECK(hw.log == (std::vector<std::string>{"fp_zero"}));
}

// The owner is (koid, serial): a thread that changed its state on another core since it left
// this one is restored, though this core's registers still hold an older state of the same koid.
KTEST_CASE(trap, lazy_restore_serial)
{
    Hw core_a_hw, core_b_hw;
    CoreCtx core_a{OWNER_IS_NONE, OWNER_IS_NONE}, core_b{OWNER_IS_NONE, OWNER_IS_NONE};
    ThreadContext t;
    ctx_init(t, false);
    ctx_enter(core_a_hw, core_a, t, 7);
    ran_and_wrote(core_a_hw, t, 1, false);
    ctx_leave(core_a_hw, core_a, t, 7);   // core A holds (7, 1)

    ctx_enter(core_b_hw, core_b, t, 7);   // migrates to B
    CHECK(core_b_hw.fp_regs == 1);
    ran_and_wrote(core_b_hw, t, 2, false);
    ctx_leave(core_b_hw, core_b, t, 7);   // B holds (7, 2)

    ctx_enter(core_a_hw, core_a, t, 7);   // back on A: A's registers hold 1, the record 2
    CHECK_MSG(core_a_hw.fp_regs == 2, "stale FP state on the core the thread left");
}
