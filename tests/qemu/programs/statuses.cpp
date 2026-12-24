// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What every call refuses (LLD-02.1 §4.2, §8): each that takes a handle gets one of another kind,
// one whose object has ended and one without a right; then arguments that no call takes. The
// runner holds each status to tests/abi/call-statuses.txt; this program knows which one is due.
#include "hw.hpp"

#include <initializer_list>
#include <kaos/abi/ipc.h>
#include <kaos/abi/kinds.h>
#include <kaos/abi/structs.h>

using namespace p1;

const char* const p1::kProgram = "statuses";

namespace {

constexpr u64 kNoPage = 0x10'0000'0000; // an address of nobody's
constexpr u64 kPast = 1;                // a deadline that has gone by

enum Kind : u32 {
	Domain,
	Thread,
	Sched,
	Memory,
	Endpoint,
	Signal,
	Set,
	Bell,
	Lease,
	Part,
	Supply,
	Line_,
	Stream,
	Trap,
	kKinds
};
constexpr const char* kNames[] = {"domain",   "thread",   "context", "memory", "endpoint", "signal",
                                  "wait set", "doorbell", "lease",   "part",   "supply"};
struct Three {
	kaos_handle_t good, bare, dead; // with every right, with none, and of an object that has ended
};
Three g_h[kKinds];
kaos_handle_t g_manager; // of the last doorbell

struct Row {
	const char* name;
	u64 number;
	u64 op; // kNoOp: none, and the handle is in a0
	Kind kind;
};
constexpr u64 kNoOp = ~u64{0};
constexpr Row kRows[] = {
    {"VM_MAP", KAOS_SYS_VM_MAP, kNoOp, Domain},
    {"VM_UNMAP", KAOS_SYS_VM_UNMAP, kNoOp, Domain},
    {"VM_PROTECT", KAOS_SYS_VM_PROTECT, kNoOp, Domain},
    {"THREAD_CREATE", KAOS_SYS_THREAD_CREATE, kNoOp, Domain},
    {"DOMAIN_KILL", KAOS_SYS_DOMAIN_KILL, kNoOp, Domain},
    {"DOMAIN_INFO", KAOS_SYS_DOMAIN_INFO, kNoOp, Domain},
    {"FAULT_BIND", KAOS_SYS_FAULT_BIND, kNoOp, Domain},
    {"MEM.SYNC_ICACHE", KAOS_SYS_MEM, KAOS_MEM_OP_SYNC_ICACHE, Domain},
    {"DEBUG.THREADS", KAOS_SYS_DEBUG, KAOS_DEBUG_OP_THREADS, Domain},
    {"DEBUG.OPEN", KAOS_SYS_DEBUG, KAOS_DEBUG_OP_OPEN, Domain},
    {"DEBUG.MEM_READ", KAOS_SYS_DEBUG, KAOS_DEBUG_OP_MEM_READ, Domain},
    {"DEBUG.MEM_WRITE", KAOS_SYS_DEBUG, KAOS_DEBUG_OP_MEM_WRITE, Domain},
    {"THREAD_START", KAOS_SYS_THREAD_START, kNoOp, Thread},
    {"THREAD_INFO", KAOS_SYS_THREAD_INFO, kNoOp, Thread},
    {"THREAD_CTL.SET_NAME", KAOS_SYS_THREAD_CTL, KAOS_THREAD_OP_SET_NAME, Thread},
    {"THREAD_CTL.KILL", KAOS_SYS_THREAD_CTL, KAOS_THREAD_OP_KILL, Thread},
    {"SCHED.BIND", KAOS_SYS_SCHED, KAOS_SCHED_OP_BIND, Thread},
    {"DEBUG.STOP", KAOS_SYS_DEBUG, KAOS_DEBUG_OP_STOP, Thread},
    {"DEBUG.RESUME", KAOS_SYS_DEBUG, KAOS_DEBUG_OP_RESUME, Thread},
    {"DEBUG.REGS_GET", KAOS_SYS_DEBUG, KAOS_DEBUG_OP_REGS_GET, Thread},
    {"DEBUG.REGS_SET", KAOS_SYS_DEBUG, KAOS_DEBUG_OP_REGS_SET, Thread},
    {"SCHED.CONFIGURE", KAOS_SYS_SCHED, KAOS_SCHED_OP_CONFIGURE, Sched},
    {"SCHED.INFO", KAOS_SYS_SCHED, KAOS_SCHED_OP_INFO, Sched},
    {"MEM.RESIZE", KAOS_SYS_MEM, KAOS_MEM_OP_RESIZE, Memory},
    {"MEM.SEAL", KAOS_SYS_MEM, KAOS_MEM_OP_SEAL, Memory},
    {"MEM.SUPPLY", KAOS_SYS_MEM, KAOS_MEM_OP_SUPPLY, Memory},
    {"MEM.SCAN", KAOS_SYS_MEM, KAOS_MEM_OP_SCAN, Memory},
    {"MEM.DISCARD", KAOS_SYS_MEM, KAOS_MEM_OP_DISCARD, Memory},
    {"MEM.SLICE", KAOS_SYS_MEM, KAOS_MEM_OP_SLICE, Memory},
    {"IPC_CALL", KAOS_SYS_IPC_CALL, kNoOp, Endpoint},
    {"IPC_RECV", KAOS_SYS_IPC_RECV, kNoOp, Endpoint},
    {"BADGE_MINT", KAOS_SYS_BADGE_MINT, kNoOp, Endpoint},
    {"BADGE_REVOKE", KAOS_SYS_BADGE_REVOKE, kNoOp, Endpoint},
    {"SIGNAL_RAISE", KAOS_SYS_SIGNAL_RAISE, kNoOp, Signal},
    {"SIGNAL_WAIT", KAOS_SYS_SIGNAL_WAIT, kNoOp, Signal},
    {"DOORBELL.CREATE", KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, Signal},
    {"DOORBELL.RING", KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, Bell},
    {"WAITSET_WATCH", KAOS_SYS_WAITSET_WATCH, kNoOp, Set},
    {"WAITSET_WAIT", KAOS_SYS_WAITSET_WAIT, kNoOp, Set},
    {"LEASE.WINDOW", KAOS_SYS_LEASE, KAOS_LEASE_OP_WINDOW, Lease},
    {"LEASE.LINE", KAOS_SYS_LEASE, KAOS_LEASE_OP_LINE, Lease},
    {"LEASE.STREAM", KAOS_SYS_LEASE, KAOS_LEASE_OP_STREAM, Lease},
    {"LEASE.TRAP", KAOS_SYS_LEASE, KAOS_LEASE_OP_TRAP, Lease},
    {"LEASE.PLATFORM", KAOS_SYS_LEASE, KAOS_LEASE_OP_PLATFORM, Lease},
    {"LEASE.STATE", KAOS_SYS_LEASE, KAOS_LEASE_OP_STATE, Lease},
    {"LEASE.END", KAOS_SYS_LEASE, KAOS_LEASE_OP_END, Lease},
    {"LEASE.DONE", KAOS_SYS_LEASE, KAOS_LEASE_OP_DONE, Lease},
    {"LEASE.DESTROY_DERIVED", KAOS_SYS_LEASE, KAOS_LEASE_OP_DESTROY_DERIVED, Lease},
    {"LEASE.ACK", KAOS_SYS_LEASE, KAOS_LEASE_OP_ACK, Line_},
    {"LEASE.INFO", KAOS_SYS_LEASE, KAOS_LEASE_OP_INFO, Line_},
    {"LEASE.ATTACH", KAOS_SYS_LEASE, KAOS_LEASE_OP_ATTACH, Stream},
    {"LEASE.DETACH", KAOS_SYS_LEASE, KAOS_LEASE_OP_DETACH, Stream},
    {"LEASE.STREAM_SYNC", KAOS_SYS_LEASE, KAOS_LEASE_OP_STREAM_SYNC, Stream},
    {"LEASE.TRAP_CALL", KAOS_SYS_LEASE, KAOS_LEASE_OP_TRAP_CALL, Trap},
    {"LEASE.DIVIDE", KAOS_SYS_LEASE, KAOS_LEASE_OP_DIVIDE, Lease},
    {"LEASE.PART_OFFER", KAOS_SYS_LEASE, KAOS_LEASE_OP_PART_OFFER, Lease},
    {"LEASE.MSI", KAOS_SYS_LEASE, KAOS_LEASE_OP_MSI, Lease},
    {"LEASE.UNCONFINED", KAOS_SYS_LEASE, KAOS_LEASE_OP_UNCONFINED, Lease},
    {"LEASE.STOP_BEGIN", KAOS_SYS_LEASE, KAOS_LEASE_OP_STOP_BEGIN, Lease},
    {"LEASE.STOP_PROVED", KAOS_SYS_LEASE, KAOS_LEASE_OP_STOP_PROVED, Lease},
    {"LEASE.PART_CLAIM", KAOS_SYS_LEASE, KAOS_LEASE_OP_PART_CLAIM, Part},
    {"LEASE.LINE_MASK", KAOS_SYS_LEASE, KAOS_LEASE_OP_LINE_MASK, Line_},
    {"LEASE.LINE_MODERATE", KAOS_SYS_LEASE, KAOS_LEASE_OP_LINE_MODERATE, Line_},
    {"SUPPLY.BIND", KAOS_SYS_SUPPLY, KAOS_SUPPLY_OP_BIND, Supply},
    {"SUPPLY.END", KAOS_SYS_SUPPLY, KAOS_SUPPLY_OP_END, Supply},
    {"SUPPLY.DONE", KAOS_SYS_SUPPLY, KAOS_SUPPLY_OP_DONE, Supply},
};

u32 g_cases;

void due(kaos_sysret r, u64 want, const char* name, const char* what)
{
	g_cases++;
	if (r.status != want) {
		Line() << "statuses: wrong: " << name << " " << what << ": " << r.status << ", not "
		       << want;
		g_bad++;
	}
}
u64 ptr(const void* p)
{
	return reinterpret_cast<u64>(p);
}

kaos_handle_t thread_of(kaos_handle_t domain, kaos_handle_t sched)
{
	kaos_thread_args args{};
	args.sched = sched;
	args.pc = ptr(reinterpret_cast<const void*>(&_start)); // never started
	return made(call(KAOS_SYS_THREAD_CREATE, domain, ptr(&args)), "a thread");
}
// A new one of `kind`. What is made on a lease is another line, device or set of traps each time.
kaos_handle_t make(Kind kind, u32 round)
{
	switch (kind) {
	case Domain:
		return made(call(KAOS_SYS_DOMAIN_CREATE, 0), "a domain");
	case Thread:
		return thread_of(g_start->domain, g_start->sched);
	case Sched:
		return made(call(KAOS_SYS_SCHED_CREATE, KAOS_SCHED_FIXED, KAOS_INIT_PRIORITY), "a context");
	case Memory:
		return made(call(KAOS_SYS_MEM_CREATE, 2, KAOS_MEM_RESIZABLE, 4), "a memory");
	case Endpoint:
		return made(call(KAOS_SYS_ENDPOINT_CREATE), "an endpoint");
	case Signal:
		return made(call(KAOS_SYS_SIGNAL_CREATE), "a signal");
	case Set:
		return made(call(KAOS_SYS_WAITSET_CREATE), "a wait set");
	case Bell: {
		const kaos_sysret r = call(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, g_h[Signal].good, 1);
		g_manager = made(r, "a doorbell");
		return r.r2;
	}
	case Lease:
		return root();
	case Part: {
		const kaos_lease_spec none = no_spec();
		return made(op(KAOS_LEASE_OP_PART_OFFER, g_h[Lease].good, ptr(&none)), "a part");
	}
	case Supply:
		return made(call(KAOS_SYS_SUPPLY, KAOS_SUPPLY_OP_CREATE), "a supply");
	case Line_:
		return made(op(KAOS_LEASE_OP_LINE, g_h[Lease].good, 1 + round), "a line");
	case Stream:
		return made(op(KAOS_LEASE_OP_STREAM, g_h[Lease].good, 100 + round), "a stream");
	default:
		return made(op(KAOS_LEASE_OP_TRAP, g_h[Lease].good, 1), "a trap");
	}
}
kaos_handle_t copy(kaos_handle_t h, u64 rights)
{
	return made(call(KAOS_SYS_CAP_COPY, h, rights), "a copy");
}

void handles()
{
	for (u32 k = 0; k < kKinds; k++) {
		g_h[k].good = make(Kind(k), 0);
		g_h[k].bare = copy(g_h[k].good, 0);
		if (k == Domain || k == Thread) {
			continue; // a handle keeps its record, for the exit code: it never ends (LLD-02.3 §4.9)
		}
		kaos_handle_t end = make(Kind(k), 1);
		g_h[k].dead = copy(end, call(KAOS_SYS_CAP_INFO, end).r2); // the rights are looked at first
		if (k == Bell) {
			end = g_manager; // the one with DESTROY
		}
		if (k >= Line_) {
			is(op(KAOS_LEASE_OP_DESTROY_DERIVED, g_h[Lease].good, end), KAOS_OK, "DESTROY_DERIVED");
			close(end);
		} else {
			due(call(KAOS_SYS_CAP_CLOSE, end, KAOS_CAP_CLOSE_DESTROY), KAOS_OK, "CAP_CLOSE",
			    kNames[k]);
		}
	}
	for (const Row& r : kRows) {
		const auto with = [&](kaos_handle_t h) {
			if (r.number == KAOS_SYS_IPC_CALL || r.number == KAOS_SYS_IPC_RECV) {
				return call_short(r.number, h);
			}
			return r.op == kNoOp ? call(r.number, h) : call(r.number, r.op, h);
		};
		due(with(g_h[r.kind == Signal ? Endpoint : Signal].good), KAOS_BAD_HANDLE, r.name,
		    "with another kind");
		if (g_h[r.kind].dead != 0) {
			due(with(g_h[r.kind].dead), KAOS_REVOKED, r.name, "on an object that has ended");
		}
		due(with(g_h[r.kind].bare), KAOS_NO_RIGHTS, r.name, "without the right");
	}
	due(call(KAOS_SYS_CAP_CLOSE), KAOS_BAD_HANDLE, "CAP_CLOSE", "nothing");
	const kaos_handle_t bare = g_h[Signal].bare, dead = g_h[Signal].dead;
	const kaos_handle_t gone = make(Signal, 0);
	close(gone);
	due(call(KAOS_SYS_CAP_CLOSE, gone), KAOS_REVOKED, "CAP_CLOSE", "twice");
	due(call(KAOS_SYS_CAP_CLOSE, bare, KAOS_CAP_CLOSE_DESTROY), KAOS_NO_RIGHTS, "CAP_CLOSE",
	    "DESTROY");
	due(call(KAOS_SYS_CAP_INFO, gone), KAOS_REVOKED, "CAP_INFO", "of a closed handle");
	due(call(KAOS_SYS_CAP_INFO, dead), KAOS_OK, "CAP_INFO", "of an object that has ended");
	due(call(KAOS_SYS_CAP_COPY, gone), KAOS_REVOKED, "CAP_COPY", "of a closed handle");
	due(call(KAOS_SYS_CAP_COPY, bare), KAOS_NO_RIGHTS, "CAP_COPY", "without GRANT");
	due(call(KAOS_SYS_CAP_ATTENUATE, gone), KAOS_REVOKED, "CAP_ATTENUATE", "of a closed handle");
	due(call(KAOS_SYS_CAP_ATTENUATE, bare, KAOS_RIGHT_GRANT), KAOS_NO_RIGHTS, "CAP_ATTENUATE",
	    "to more");
	due(call(KAOS_SYS_IPC_REPLY, gone), KAOS_REVOKED, "IPC_REPLY", "to nobody");
	due(call_short(KAOS_SYS_IPC_REPLY_RECV, 0, 0, 0, g_h[Endpoint].good, kPast), KAOS_BAD_HANDLE,
	    "IPC_REPLY_RECV", "to nobody");
}

void arguments()
{
	const auto h = [](Kind k) { return g_h[k].good; };
	static u64 buffer[8];
	static const kaos_lease_spec none = no_spec();
	const u64 buf = ptr(buffer), me = g_start->thread, dom = g_start->domain;
	const u64 own = g_start->msg_page; // memory the kernel mapped, on the host too
	const struct {
		kaos_sysret r;
		u64 want;
		const char *name, *what;
	} cases[] = {
	    {call(KAOS_SYS_CAP_CLOSE, h(Signal), 2), KAOS_INVALID, "CAP_CLOSE", "a flag"},
	    {call(KAOS_SYS_CAP_COPY, h(Signal), 0x20), KAOS_INVALID, "CAP_COPY", "a reserved right"},
	    {call(KAOS_SYS_CAP_ATTENUATE, h(Signal), 0x20), KAOS_INVALID, "CAP_ATTENUATE",
		 "a reserved right"},
	    {call(KAOS_SYS_CAP_INFO, h(Signal), kNoPage), KAOS_BAD_ADDRESS, "CAP_INFO", "to nowhere"},
	    {call(KAOS_SYS_MEM_CREATE, 0), KAOS_INVALID, "MEM_CREATE", "of no pages"},
	    {call(KAOS_SYS_MEM_CREATE, 1, KAOS_MEM_SEALED), KAOS_INVALID, "MEM_CREATE", "sealed"},
	    {call(KAOS_SYS_MEM_CREATE, 1, KAOS_MEM_CONTIGUOUS, 99), KAOS_INVALID, "MEM_CREATE",
		 "an alignment"},
	    {call(KAOS_SYS_MEM_CREATE, 1, KAOS_MEM_WITHIN_REACH, 0, h(Signal)), KAOS_BAD_HANDLE,
		 "MEM_CREATE", "a reach"},
	    {call(KAOS_SYS_MEM_CREATE, 1, KAOS_MEM_PAGED, 0, h(Signal)), KAOS_BAD_HANDLE, "MEM_CREATE",
		 "a pager"},
	    {call(KAOS_SYS_VM_MAP, dom, h(Memory), 0, 1, 0, 6), KAOS_NO_RIGHTS, "VM_MAP",
		 "X without the right"},
	    {call(KAOS_SYS_VM_MAP, dom, g_h[Memory].dead, 0, 1, 0, 1), KAOS_REVOKED, "VM_MAP",
		 "a dead memory"},
	    {call(KAOS_SYS_VM_MAP, dom, h(Memory), 0, 9, 0, 1), KAOS_OUT_OF_RANGE, "VM_MAP",
		 "past its end"},
	    {call(KAOS_SYS_VM_UNMAP, dom, 1, 1), KAOS_INVALID, "VM_UNMAP", "an odd address"},
	    {call(KAOS_SYS_VM_PROTECT, dom, kNoPage, 1, 7), KAOS_INVALID, "VM_PROTECT", "W and X"},
	    {call(KAOS_SYS_SCHED_CREATE, 0x100), KAOS_INVALID, "SCHED_CREATE", "a kind"},
	    {call(KAOS_SYS_SCHED_CREATE, KAOS_SCHED_DEADLINE), KAOS_UNSUPPORTED, "SCHED_CREATE",
		 "DEADLINE"},
	    {call(KAOS_SYS_THREAD_CREATE, dom, kNoPage), KAOS_BAD_ADDRESS, "THREAD_CREATE",
		 "from nowhere"},
	    {call(KAOS_SYS_THREAD_START, me), KAOS_INVALID, "THREAD_START", "a second time"},
	    {call(KAOS_SYS_THREAD_INFO, me, kNoPage), KAOS_BAD_ADDRESS, "THREAD_INFO", "to nowhere"},
	    {call(KAOS_SYS_THREAD_CTL, KAOS_THREAD_OP_KILL, me), KAOS_INVALID, "THREAD_CTL.KILL",
		 "itself"},
	    {call(KAOS_SYS_THREAD_CTL, KAOS_THREAD_OP_SET_NAME, me, buf, 1000), KAOS_INVALID,
		 "THREAD_CTL.SET_NAME", "too long"},
	    {call(KAOS_SYS_ADDR_WAIT, buf + 2), KAOS_INVALID, "ADDR_WAIT", "an odd address"},
	    {call(KAOS_SYS_ADDR_WAIT, buf, 0, kPast, me), KAOS_UNSUPPORTED, "ADDR_WAIT", "an owner"},
	    {call(KAOS_SYS_ADDR_WAKE, buf + 2), KAOS_INVALID, "ADDR_WAKE", "an odd address"},
	    {call(KAOS_SYS_ENDPOINT_CREATE, u64{1} << 40), KAOS_INVALID, "ENDPOINT_CREATE", "a limit"},
	    {call(KAOS_SYS_BADGE_MINT, h(Endpoint), 0), KAOS_INVALID, "BADGE_MINT", "0"},
	    {call(KAOS_SYS_BADGE_REVOKE, h(Endpoint), 0), KAOS_INVALID, "BADGE_REVOKE", "0"},
	    {call(KAOS_SYS_SIGNAL_CREATE, 2), KAOS_INVALID, "SIGNAL_CREATE", "a flag"},
	    {call(KAOS_SYS_SIGNAL_CREATE, KAOS_SIGNAL_TIMELINE), KAOS_UNSUPPORTED, "SIGNAL_CREATE",
		 "a timeline"},
	    {call(KAOS_SYS_SIGNAL_RAISE, h(Signal), 0), KAOS_INVALID, "SIGNAL_RAISE", "nothing"},
	    {call(KAOS_SYS_SIGNAL_WAIT, h(Signal), 0), KAOS_INVALID, "SIGNAL_WAIT", "for nothing"},
	    {call(KAOS_SYS_WAITSET_WATCH, h(Set), h(Signal), 0), KAOS_INVALID, "WAITSET_WATCH",
		 "the end of none"},
	    {call(KAOS_SYS_WAITSET_WATCH, h(Set), h(Memory), 1), KAOS_BAD_HANDLE, "WAITSET_WATCH",
		 "a memory"},
	    {call(KAOS_SYS_WAITSET_WAIT, h(Set), buf, 0), KAOS_INVALID, "WAITSET_WAIT", "for no event"},
	    {call(KAOS_SYS_DOMAIN_CREATE, 1 << 6), KAOS_INVALID, "DOMAIN_CREATE", "an authority"},
	    {call(KAOS_SYS_DOMAIN_INFO, dom, kNoPage), KAOS_BAD_ADDRESS, "DOMAIN_INFO", "to nowhere"},
	    {call(KAOS_SYS_FAULT_BIND, h(Domain), h(Signal)), KAOS_BAD_HANDLE, "FAULT_BIND",
		 "to a signal"},
	    {call(KAOS_SYS_LOG_WRITE, buf, KAOS_LOG_WRITE_MAX + 1), KAOS_INVALID, "LOG_WRITE",
		 "too long"},
	    {call(KAOS_SYS_MEM, KAOS_MEM_OP_RESIZE, h(Memory), 5), KAOS_OUT_OF_RANGE, "MEM.RESIZE",
		 "past its most"},
	    {call(KAOS_SYS_MEM, KAOS_MEM_OP_SLICE, h(Memory), 0, 1, 0x20), KAOS_INVALID, "MEM.SLICE",
		 "a reserved right"},
	    {call(KAOS_SYS_MEM, KAOS_MEM_OP_SLICE, h(Memory), 0, 1, KAOS_RIGHT_MAP_EXEC),
		 KAOS_NO_RIGHTS, "MEM.SLICE", "more rights"},
	    {call(KAOS_SYS_MEM, KAOS_MEM_OP_SUPPLY, h(Memory), 0, h(Memory), 0, 1), KAOS_INVALID,
		 "MEM.SUPPLY", "with no pager"},
	    {call(KAOS_SYS_MEM, KAOS_MEM_OP_SCAN, h(Memory), 0, 1, KAOS_MEM_SCAN_DIRTY, buf),
		 KAOS_INVALID, "MEM.SCAN", "with no pager"},
	    {call(KAOS_SYS_MEM, KAOS_MEM_OP_SCAN, h(Memory), 0, 1, 0, buf), KAOS_INVALID, "MEM.SCAN",
		 "for no kind"},
	    {call(KAOS_SYS_MEM, KAOS_MEM_OP_DISCARD, h(Memory), 0, 0), KAOS_INVALID, "MEM.DISCARD",
		 "of no pages"},
	    {call(KAOS_SYS_MEM, KAOS_MEM_OP_DISCARD, h(Memory), 9, 1), KAOS_OUT_OF_RANGE, "MEM.DISCARD",
		 "past its end"},
	    {call(KAOS_SYS_DEBUG, KAOS_DEBUG_OP_THREADS, dom, 0, buf, 0), KAOS_INVALID, "DEBUG.THREADS",
		 "none"},
	    {call(KAOS_SYS_DEBUG, KAOS_DEBUG_OP_THREADS, dom, 0, kNoPage, 1), KAOS_BAD_ADDRESS,
		 "DEBUG.THREADS", "to nowhere"},
	    {call(KAOS_SYS_DEBUG, KAOS_DEBUG_OP_OPEN, dom, 1), KAOS_INVALID, "DEBUG.OPEN",
		 "no thread of it"},
	    {call(KAOS_SYS_DEBUG, KAOS_DEBUG_OP_STOP, me), KAOS_INVALID, "DEBUG.STOP", "itself"},
	    {call(KAOS_SYS_DEBUG, KAOS_DEBUG_OP_REGS_GET, me, buf), KAOS_INVALID, "DEBUG.REGS_GET",
		 "its own"},
	    {call(KAOS_SYS_DEBUG, KAOS_DEBUG_OP_REGS_SET, h(Thread), kNoPage), KAOS_BAD_ADDRESS,
		 "DEBUG.REGS_SET", "from nowhere"},
	    {call(KAOS_SYS_DEBUG, KAOS_DEBUG_OP_MEM_READ, dom, own + 4, buf, 1), KAOS_INVALID,
		 "DEBUG.MEM_READ", "an odd address"},
	    {call(KAOS_SYS_DEBUG, KAOS_DEBUG_OP_MEM_READ, dom, own, kNoPage, 1), KAOS_BAD_ADDRESS,
		 "DEBUG.MEM_READ", "to nowhere"},
	    {call(KAOS_SYS_DEBUG, KAOS_DEBUG_OP_MEM_WRITE, dom, own, kNoPage, 1), KAOS_BAD_ADDRESS,
		 "DEBUG.MEM_WRITE", "from nowhere"},
	    {call(KAOS_SYS_DEBUG, KAOS_DEBUG_OP_MEM_WRITE, dom, own, buf, 0), KAOS_INVALID,
		 "DEBUG.MEM_WRITE", "no words"},
	    {op(KAOS_LEASE_OP_WINDOW, h(Lease), 0x1000'1000, 0, 3), KAOS_INVALID, "LEASE.WINDOW",
		 "of no pages"},
	    {op(KAOS_LEASE_OP_LINE, h(Lease), 1), KAOS_BUSY, "LEASE.LINE", "twice"},
	    {op(KAOS_LEASE_OP_STREAM, h(Lease), 100), KAOS_BUSY, "LEASE.STREAM", "twice"},
	    {op(KAOS_LEASE_OP_ATTACH, h(Stream), kNoPage), KAOS_BAD_ADDRESS, "LEASE.ATTACH",
		 "from nowhere"},
	    {op(KAOS_LEASE_OP_DETACH, h(Stream), 77), KAOS_INVALID, "LEASE.DETACH",
		 "what is not attached"},
	    {op(KAOS_LEASE_OP_STREAM_SYNC, h(Stream), 77, 0, 8, 1), KAOS_INVALID, "LEASE.STREAM_SYNC",
		 "what is not attached"},
	    {op(KAOS_LEASE_OP_PLATFORM, h(Lease), kNoPage), KAOS_BAD_ADDRESS, "LEASE.PLATFORM",
		 "to nowhere"},
	    {op(KAOS_LEASE_OP_TRAP, h(Lease), 1 << 7), KAOS_INVALID, "LEASE.TRAP", "a function"},
	    {op(KAOS_LEASE_OP_TRAP, h(Lease), 1 << KAOS_TRAP_FN_FW_REG), KAOS_UNSUPPORTED, "LEASE.TRAP",
		 "FW_REG"},
	    {op(KAOS_LEASE_OP_TRAP_CALL, h(Trap), 5), KAOS_NO_RIGHTS, "LEASE.TRAP_CALL",
		 "another function"},
	    {op(KAOS_LEASE_OP_DESTROY_DERIVED, h(Lease), h(Signal)), KAOS_BAD_HANDLE,
		 "LEASE.DESTROY_DERIVED", "a signal"},
	    {op(KAOS_LEASE_OP_END, h(Lease), 2), KAOS_INVALID, "LEASE.END", "a flag"},
	    {op(KAOS_LEASE_OP_DIVIDE, h(Lease), kNoPage), KAOS_BAD_ADDRESS, "LEASE.DIVIDE",
		 "from nowhere"},
	    {op(KAOS_LEASE_OP_DIVIDE, h(Lease), ptr(&none), 4), KAOS_INVALID, "LEASE.DIVIDE", "a flag"},
	    {op(KAOS_LEASE_OP_PART_OFFER, h(Lease), ptr(&none), 0, 5), KAOS_INVALID, "LEASE.PART_OFFER",
		 "five supplies"},
	    {op(KAOS_LEASE_OP_LINE_MASK, h(Line_), 2), KAOS_INVALID, "LEASE.LINE_MASK", "a mode"},
	    {op(KAOS_LEASE_OP_LINE_MODERATE, h(Line_), 1'000'000'001), KAOS_INVALID,
		 "LEASE.LINE_MODERATE", "over a second"},
	    {op(KAOS_LEASE_OP_UNCONFINED, h(Lease), kNoPage, 4), KAOS_BAD_ADDRESS, "LEASE.UNCONFINED",
		 "to nowhere"},
	    {op(KAOS_LEASE_OP_STOP_PROVED, h(Lease), 1, 1), KAOS_OK, "LEASE.STOP_PROVED", "of nothing"},
	    {call(KAOS_SYS_SUPPLY, KAOS_SUPPLY_OP_CREATE, 0, 5), KAOS_INVALID, "SUPPLY.CREATE",
		 "five parents"},
	    {call(KAOS_SYS_SUPPLY, KAOS_SUPPLY_OP_BIND, h(Supply), h(Lease)), KAOS_INVALID,
		 "SUPPLY.BIND", "a root lease"},
	    {call(KAOS_SYS_SUPPLY, KAOS_SUPPLY_OP_END, h(Supply), 60'000'000'001), KAOS_INVALID,
		 "SUPPLY.END", "over a minute"},
	    {call(KAOS_SYS_SUPPLY, KAOS_SUPPLY_OP_DONE, h(Supply)), KAOS_BUSY, "SUPPLY.DONE",
		 "before its end"},
	};
	for (const auto& c : cases) {
		due(c.r, c.want, c.name, c.what);
	}
	// What is not built, of every call that has operations (the table's `waits`), and no call.
	for (const u64 n : {u64{KAOS_SYS_SIGNAL_CTL}, u64{42}, u64{64}, u64{1} << 32}) {
		due(call(n), KAOS_UNSUPPORTED, "a call", "that is not built");
	}
	for (const u64 n : {KAOS_SYS_LEASE, KAOS_SYS_MEM, KAOS_SYS_DEBUG, KAOS_SYS_SCHED,
	                    KAOS_SYS_DOORBELL, KAOS_SYS_SUPPLY, KAOS_SYS_THREAD_CTL}) {
		due(call(n, 63), KAOS_UNSUPPORTED, "an operation", "that is not built");
	}
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	handles();
	arguments();
	Line() << "statuses: calls=" << u64{sizeof(kRows) / sizeof(kRows[0])} << " cases=" << g_cases
	       << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
