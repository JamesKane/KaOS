// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The root of tree.cpp's tree: it makes the children and what they have, reports them, and waits
// to be killed.
#include "loader.hpp"
#include "tree.hpp"

using namespace p1;

const char* const p1::kProgram = "treepeer";

namespace {

u64 made(const kaos_sysret& r, const char* what)
{
	if (r.status != KAOS_OK) {
		give_up(what);
	}
	return r.r1;
}
// The child gets `h`, and has the only handle.
void hand(kaos_handle_t child, kaos_handle_t h)
{
	const u64 rights = call(KAOS_SYS_CAP_INFO, h).r2;
	(void)made(call(KAOS_SYS_CAP_COPY, h, rights, child), "a handle for a child");
	close(h);
}

void fill(kaos_handle_t child)
{
	for (u32 i = 0; i < kMemories; i++) {
		const kaos_handle_t m =
		    made(call(KAOS_SYS_MEM_CREATE, 2, i % 10 == 0 ? KAOS_MEM_EAGER : 0), "a memory");
		if (i % 26 == 0) {
			(void)made(call(KAOS_SYS_VM_MAP, child, m, 0, 2, 0, kReadWrite), "a child's mapping");
		}
		hand(child, m);
	}
	for (u32 i = 0; i < kSets; i++) {
		hand(child, made(call(KAOS_SYS_WAITSET_CREATE), "a wait set"));
	}
	for (u32 i = 0; i < kEndpoints; i++) {
		hand(child, made(call(KAOS_SYS_ENDPOINT_CREATE), "an endpoint"));
	}
	for (u32 i = 0; i < kSignals; i++) {
		const kaos_handle_t s = made(call(KAOS_SYS_SIGNAL_CREATE), "a signal");
		if (i < kDoorbells) {
			const kaos_sysret b = call(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, s, 1);
			(void)made(b,
			           "a doorbell"); // its manager's handle cannot be given: this domain keeps it
			hand(child, b.r2);
		}
		hand(child, s);
	}
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	const kaos_handle_t report = child_words()[kReport];
	auto* const m = reinterpret_cast<volatile u64*>(start->msg_page);
	const auto tell = [&](u64 tag, u32 caps) {
		const kaos_sysret r = call_short(KAOS_SYS_IPC_CALL, report, tag, kaos_meta(caps, caps));
		(void)made(r, "the report");
	};
	const kaos_handle_t kept = made(call(KAOS_SYS_MEM_CREATE, 1, KAOS_MEM_EAGER), "a memory");
	kaos_handle_t child[kChildren];
	for (kaos_handle_t& c : child) {
		c = made(call(KAOS_SYS_DOMAIN_CREATE, 0), "a child");
		fill(c);
	}
	for (u32 i = 0; i < kChildren;) {
		u32 n = 0;
		for (; n < 3 && i < kChildren; i++) {
			m[n++] = child[i];
		}
		tell(kHandles, n);
	}
	m[0] = kept;
	tell(kMemory, 1);
	tell(kDone, 0); // which is not answered
	give_up("the root lives");
}
