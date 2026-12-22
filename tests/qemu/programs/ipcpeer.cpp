// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A caller of `ipc`'s server, one of several: messages of every shape, each answer checked; what
// a call leaves in the registers; a call that is never answered; and the server's end.
#include "ipcpeer.hpp"

#include "loader.hpp"

#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>

using namespace p1;

const char* const p1::kProgram = "ipcpeer";

namespace {

u64 g_endpoint, g_me;

u64 koid(kaos_handle_t h)
{
	return call(KAOS_SYS_CAP_INFO, h).r3;
}

void echo(u64 round, const kaos_handle_t* mine, const u64* koids)
{
	const Shape s = shape(round);
	volatile u64* const m = words(g_start->msg_page);
	for (u32 i = 0; i < s.words - s.caps; i++) {
		m[i] = word(g_me, round, i);
	}
	for (u32 i = 0; i < s.caps; i++) {
		m[s.words - s.caps + i] = mine[i];
	}
	const u64 tag = kEcho | round << 8;
	const kaos_sysret r =
	    call_short(KAOS_SYS_IPC_CALL, g_endpoint, tag, kaos_meta(s.words, s.caps));
	if (r.status != KAOS_OK || r.r1 != tag || kaos_meta_words(r.r2) != s.words ||
	    kaos_meta_recv_caps(r.r2) != s.caps || r.r3 != 0 || r.r4 != 0) {
		check(false, "an answer");
		return;
	}
	bool same = true;
	for (u32 i = 0; i < s.words - s.caps; i++) {
		same = same && m[i] == ~word(g_me, round, i);
	}
	check(same, "an answer's words");
	for (u32 i = 0; i < s.caps; i++) {
		const kaos_handle_t h = m[s.words - s.caps + i];
		check(h != mine[i] && koid(h) == koids[i], "a capability that came back");
		close(h);
	}
}

// D-91: what a short return gives back.
void registers()
{
	CallRegs r{};
	r.x[17] = KAOS_SYS_IPC_CALL;
	r.x[10] = g_endpoint;
	r.x[11] = kEcho;
	call_with_regs(&r);
	check(r.x[10] == KAOS_OK && r.x[11] == kEcho && r.x[12] == 0, "a call with full registers");
	check(r.x[3] == 0x103 && r.x[4] == 0x104, "gp or tp after a call");
	for (u32 n = 1; n < 32; n++) {
		const bool answer = n >= 10 && n <= 14;
		if (n != 2 && n != 3 && n != 4 && !answer && r.x[n] != 0 && r.x[n] != 0x100 + n &&
		    !(n == 17 && r.x[n] == KAOS_SYS_IPC_CALL)) {
			Line() << "ipcpeer: wrong: x" << n << " after a call is neither the caller's nor zero";
			g_bad++;
		}
	}
	bool fp = true;
	for (u32 n = 0; n < 32; n++) {
		fp = fp && r.f[n] == 0x200 + n;
	}
	check(fp, "an FP register after a call");
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	g_endpoint = child_words()[kEndpoint];
	g_me = child_words()[kNumber];
	const u64 rounds = child_words()[kRounds];
	if (rounds == 0) { // killed as it waits, or refused when the endpoint goes
		exit(call_short(KAOS_SYS_IPC_CALL, g_endpoint, kEcho).status);
	}
	kaos_handle_t mine[3];
	u64 koids[3];
	for (u32 i = 0; i < 3; i++) {
		const kaos_sysret m = call(KAOS_SYS_MEM_CREATE, 1);
		check(m.status == KAOS_OK, "mem_create");
		mine[i] = m.r1;
		koids[i] = koid(m.r1);
		const u64 va = map(m.r1, 0, 1, kReadWrite);
		*words(va) = word(g_me, i, 1);
		unmap(va, 1);
	}
	for (u64 round = 0; round < rounds && g_bad == 0; round++) {
		echo(round, mine, koids);
		if (round % 64 == 0) {
			registers();
			check(call_short(KAOS_SYS_IPC_CALL, g_endpoint, kDrop).status == KAOS_CANCELED,
			      "a token closed unanswered");
		}
	}
	check(call_short(KAOS_SYS_IPC_CALL, g_endpoint, kBye).status == KAOS_OK, "goodbye");
	// The endpoint goes when every caller has said so.
	kaos_sysret r{};
	do {
		yield();
		r = call_short(KAOS_SYS_IPC_CALL, g_endpoint, kEcho);
	} while (r.status == KAOS_OK);
	check(r.status == KAOS_REVOKED, "a call to an endpoint that is gone");
	for (const kaos_handle_t h :
	     {mine[0], mine[1], mine[2], g_endpoint, start->sched, start->thread, start->domain}) {
		close(h);
	}
	exit(g_bad != 0 ? 1 : 0);
}
