// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The call path on Crucible-Host (LLD-02.2 §8.1): threads in domains of their own, whose calls
// a test gives one at a time and whose answers it reads. Every case ends with every slot and
// frame back.
#include "ipc_rig.hpp"

// 32 words and 3 capabilities each way, whichever side comes first.
KAOS_HOST_TEST(ipc, echo, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	Party &s = r.party(), &c = r.party();
	const uint64_t e = r.endpoint(s);
	const uint64_t to = r.give(c, r.slot(s, e).header, KAOS_RIGHT_CALL);
	uint64_t mem[3];
	for (uint64_t& h : mem) {
		h = r.memory(c);
	}
	const uint64_t full = kaos_meta(32, 3);
	for (uint32_t round = 0; round < 6; round++) {
		const uint32_t before = r.held(s), mine = r.held(c);
		for (uint64_t i = 0; i < 32; i++) {
			c.page[i] = i < 29 ? uint64_t{1000} * round + i : mem[i - 29];
			s.page[i] = 0;
		}
		if (round % 2 == 0) {
			CHECK(r.run(s, recv(e)).status == 999);
			CHECK(r.run(c, call(to, 70 + round, full)).status == 999);
		} else {
			CHECK(r.run(c, call(to, 70 + round, full)).status == 999);
			CHECK(r.slot(s, e).queued == 1);
			(void)r.run(s, recv(e));
		}
		REQUIRE(!s.busy);
		const Answer got = s.last;
		CHECK(got.status == KAOS_OK && got.r1 == 70 + round && got.r3 == 0);
		CHECK(got.r2 == (32 | uint64_t{3} << KAOS_META_RECV_CAPS_SHIFT));
		CHECK(r.held(s) == before + 4);
		for (uint64_t i = 0; i < 29; i++) {
			CHECK(s.page[i] == uint64_t{1000} * round + i);
		}
		for (uint32_t i = 0; i < 3; i++) {
			const Answer a = r.run(s, user_call(KAOS_SYS_CAP_INFO, s.page[29 + i]));
			CHECK(a.status == KAOS_OK && a.r1 == KAOS_KIND_MEMORY &&
			      a.r2 == (kAll | KAOS_RIGHT_MAP_READ) &&
			      a.r3 == r.named(mem[i], &c.d->table)->koid);
		}
		// The same three back, and an answer of its own.
		for (uint64_t i = 0; i < 29; i++) {
			s.page[i] = ~i;
		}
		const uint64_t back[3] = {s.page[29], s.page[30], s.page[31]};
		CHECK(r.run(s, reply(got.r4, 5, full)).status == KAOS_OK);
		CHECK(!c.busy && c.last.status == KAOS_OK && c.last.r1 == 5 && c.last.r3 == 0 &&
		      c.last.r4 == 0 && c.last.r2 == (32 | uint64_t{3} << KAOS_META_RECV_CAPS_SHIFT));
		for (uint64_t i = 0; i < 29; i++) {
			CHECK(c.page[i] == ~i);
		}
		CHECK(r.held(c) == mine + 3);
		CHECK_MSG(r.run(s, reply(got.r4, 5)).status == KAOS_REVOKED, "a token used twice");
		for (uint32_t i = 0; i < 3; i++) {
			CHECK(r.run(c, close(c.page[29 + i])).status == KAOS_OK);
			CHECK(r.run(s, close(back[i])).status == KAOS_OK);
		}
		CHECK(r.held(s) == before && r.held(c) == mine);
	}
	CHECK(r.slot(s, e).calls_total == 6);
	CHECK(r.all_back());
}

// §6, with nothing left behind by any refusal.
KAOS_HOST_TEST(ipc, refusals, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	Party &s = r.party(), &c = r.party(), &d = r.party(), &bare = r.party(nullptr, false);
	const uint64_t e = r.endpoint(s, 1);
	core::ipc::EndpointSlot& slot = r.slot(s, e);
	const uint64_t to = r.give(c, slot.header, KAOS_RIGHT_CALL), mem = r.memory(c);
	const uint64_t to_d = r.give(d, slot.header, KAOS_RIGHT_CALL);
	const uint64_t to_b = r.give(bare, slot.header, KAOS_RIGHT_CALL);
	obj::ObjectHeader& sent = *r.named(mem, &c.d->table);
	const uint64_t weak = r.give(c, sent, KAOS_RIGHT_INSPECT);
	const uint32_t refs = sent.refs;
	const auto refused = [&](Party& p, UserStep step, uint64_t want, const char* what) {
		const Answer a = r.run(p, step);
		CHECK_MSG(a.status == want && (a.r1 | a.r2 | a.r3 | a.r4) == 0, what);
		CHECK_MSG(sent.refs == refs, "a refused call kept a reference");
	};
	refused(c, call(0, 1, 33), KAOS_BAD_HANDLE, "no handle");
	refused(c, call(mem, 1), KAOS_BAD_HANDLE, "another kind");
	refused(s, call(r.give(s, slot.header, KAOS_RIGHT_REPLY), 1), KAOS_NO_RIGHTS, "no CALL");
	refused(c, recv(to), KAOS_NO_RIGHTS, "no REPLY");
	for (const uint64_t meta :
	     std::initializer_list<uint64_t>{uint64_t{33}, uint64_t{1} << 6, kaos_meta(1, 2),
	                                     uint64_t{1} << 32, KAOS_META_KERNEL, uint64_t{1} << 11}) {
		refused(c, call(to, 1, meta), KAOS_INVALID, "a meta word");
		refused(s, reply_recv(0, 1, meta, e, 1), KAOS_BAD_HANDLE, "no token");
	}
	refused(c, call(to, 1, KAOS_META_BOUNDED, 1), KAOS_INVALID, "a bounded poll");
	refused(bare, call(to_b, 1, 1), KAOS_INVALID, "words and no page");
	c.page[0] = mem;
	c.page[1] = weak;
	refused(c, call(to, 1, kaos_meta(2, 2)), KAOS_NO_RIGHTS, "a capability without GRANT");
	c.page[1] = 0;
	refused(c, call(to, 1, kaos_meta(2, 2)), KAOS_BAD_HANDLE, "a capability that is none");
	refused(c, call(to, 1, kaos_meta(1, 1), 1), KAOS_WOULD_BLOCK, "a poll");
	refused(s, recv(e, 1), KAOS_WOULD_BLOCK, "a poll");
	CHECK(r.run(d, call(to_d, 1)).status == 999); // the queue's one place
	refused(c, call(to, 1, kaos_meta(1, 1)), KAOS_BUSY, "a full queue");
	CHECK(slot.busy_total == 1);
	// A receiver without a page fails both sides, and the endpoint goes on.
	r.kill(d);
	CHECK(slot.queued == 0);
	const uint64_t e_b = r.give(bare, slot.header, KAOS_RIGHT_REPLY);
	CHECK(r.run(bare, recv(e_b)).status == 999);
	refused(c, call(to, 1, kaos_meta(1, 1)), KAOS_LIMIT, "a receiver without a page");
	CHECK(!bare.busy && bare.last.status == KAOS_LIMIT);
	CHECK(r.run(c, call(to, 1, kaos_meta(1, 1))).status == 999);
	CHECK(r.run(bare, recv(e_b)).status == KAOS_LIMIT);
	CHECK(!c.busy && c.last.status == KAOS_LIMIT && sent.refs == refs);
	// And a caller without one, given words.
	CHECK(r.run(s, recv(e)).status == 999);
	CHECK(r.run(bare, call(to_b, 3)).status == 999);
	CHECK(s.last.status == KAOS_OK && s.last.r1 == 3);
	CHECK(r.run(s, reply(s.last.r4, 1, 2)).status == KAOS_LIMIT);
	CHECK(!bare.busy && bare.last.status == KAOS_LIMIT);
	// A token is nobody's to give, whoever holds it.
	CHECK(r.run(c, call(to, 1)).status == 999);
	const Answer got = r.run(s, recv(e));
	CHECK(r.run(s, user_call(KAOS_SYS_CAP_COPY, got.r4, 0, 0)).status == KAOS_NO_RIGHTS);
	s.page[0] = got.r4;
	CHECK(r.run(s, reply(got.r4, 1, kaos_meta(1, 1))).status == KAOS_NO_RIGHTS);
	CHECK(r.run(s, reply(got.r4, 1)).status == KAOS_OK);
	CHECK(!c.busy && c.last.status == KAOS_OK);
	CHECK(r.run(c, user_call(KAOS_SYS_ENDPOINT_CREATE, 4097)).status == KAOS_INVALID);
	CHECK(r.all_back());
}

// Callers in the order they called; receivers, the latest first.
KAOS_HOST_TEST(ipc, order, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	Party& s = r.party();
	const uint64_t e = r.endpoint(s);
	std::vector<Party*> c;
	std::vector<uint64_t> to;
	for (uint32_t i = 0; i < 4; i++) {
		c.push_back(&r.party());
		to.push_back(r.give(*c[i], r.slot(s, e).header, KAOS_RIGHT_CALL));
		CHECK(r.run(*c[i], call(to[i], i)).status == 999);
	}
	r.kill(*c[1]); // from the middle
	for (const uint64_t want : {0, 2, 3}) {
		const Answer a = r.run(s, recv(e));
		CHECK_MSG(a.status == KAOS_OK && a.r1 == want, "not in the order of the calls");
		if (a.status == KAOS_OK) {
			(void)r.run(s, reply(a.r4, 0));
		}
	}
	Party &s2 = r.party(s.d), &s3 = r.party(s.d);
	for (Party* p : {&s, &s2, &s3}) {
		CHECK(r.run(*p, recv(e)).status == 999);
	}
	r.kill(s2);
	CHECK(r.slot(s, e).recv_count == 2);
	CHECK(r.run(*c[0], call(to[0], 9)).status == 999);
	CHECK(!s3.busy && s.busy && s3.last.r1 == 9);
	CHECK(r.run(*c[2], call(to[2], 8)).status == 999);
	CHECK(!s.busy && s.last.r1 == 8);
	CHECK(r.all_back());
}

// What each side's end does to the other (§4.15).
KAOS_HOST_TEST(ipc, ends, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	Party &s = r.party(), &c = r.party(), &d = r.party();
	const uint64_t e = r.endpoint(s);
	core::ipc::EndpointSlot& slot = r.slot(s, e);
	const uint64_t to = r.give(c, slot.header, KAOS_RIGHT_CALL);
	const uint64_t to_d = r.give(d, slot.header, KAOS_RIGHT_CALL);
	const uint64_t mem = r.memory(c), gift = r.memory(s);
	const uint32_t refs = r.named(gift, &s.d->table)->refs;
	// The token closed unanswered.
	CHECK(r.run(c, call(to, 1)).status == 999);
	Answer a = r.run(s, recv(e));
	CHECK(r.run(s, close(a.r4)).status == KAOS_OK);
	CHECK(!c.busy && c.last.status == KAOS_CANCELED);
	CHECK(r.run(s, reply(a.r4, 1)).status == KAOS_REVOKED);
	// The caller killed: queued with a capability, and taken. What the reply would have given it
	// goes back.
	obj::ObjectHeader& sent = *r.named(mem, &c.d->table);
	const uint32_t had = sent.refs;
	Party& c2 = r.party(c.d);
	c2.page[0] = mem;
	CHECK(r.run(c2, call(to, 1, kaos_meta(1, 1))).status == 999);
	CHECK(sent.refs == had + 1);
	r.kill(c2);
	CHECK(slot.queued == 0 && slot.callers_head == 0 && sent.refs == had);
	Party& c3 = r.party(c.d);
	CHECK(r.run(c3, call(to, 1)).status == 999);
	a = r.run(s, recv(e));
	r.kill(c3);
	s.page[0] = gift;
	const uint32_t held = r.held(s);
	CHECK(r.run(s, reply(a.r4, 1, kaos_meta(1, 1))).status == KAOS_REVOKED);
	CHECK(r.held(s) == held - 1); // the token's handle
	CHECK(r.named(gift, &s.d->table)->refs == refs);
	// The endpoint's last REPLY handle: those who wait for it are refused, a taken call is not.
	CHECK(r.run(c, call(to, 1)).status == 999);
	a = r.run(s, recv(e));
	CHECK(r.run(d, call(to_d, 2)).status == 999);
	Party& c4 = r.party(c.d);
	c4.page[0] = mem;
	CHECK(r.run(c4, call(to, 2, kaos_meta(1, 1))).status == 999);
	CHECK(r.run(s, close(e)).status == KAOS_OK);
	r.m.on_core(0, [&] { r.k.reclaim_all(); });
	r.settle();
	CHECK(!d.busy && d.last.status == KAOS_REVOKED);
	CHECK(!c4.busy && c4.last.status == KAOS_REVOKED && sent.refs == had);
	CHECK(r.run(d, call(to_d, 2)).status == KAOS_REVOKED);
	CHECK(r.run(s, reply(a.r4, 77)).status == KAOS_OK);
	CHECK(!c.busy && c.last.status == KAOS_OK && c.last.r1 == 77);
	// A receiver that waits when it dies.
	const uint64_t f = r.endpoint(s);
	Party& s2 = r.party(s.d);
	CHECK(r.run(s2, recv(f)).status == 999);
	CHECK(r.run(s, close(f)).status == KAOS_OK);
	r.settle();
	CHECK(!s2.busy && s2.last.status == KAOS_REVOKED);
	CHECK(r.all_back());
}

// A token from an earlier call names that call: closing it does nothing to the next.
KAOS_HOST_TEST(ipc, stale_token, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	Party &s = r.party(), &c = r.party();
	const uint64_t e = r.endpoint(s);
	const uint64_t to = r.give(c, r.slot(s, e).header, KAOS_RIGHT_CALL);
	CHECK(r.run(c, call(to, 1)).status == 999);
	const Answer first = r.run(s, recv(e));
	// Another copy of its name, as a thread that has read the table and not yet the token has.
	obj::Resolved named{};
	CHECK(obj::resolve<World>(s.d->table, first.r4, 0, 0, named) == Status::ok);
	CHECK(r.run(s, reply(first.r4, 1)).status == KAOS_OK);
	CHECK(r.run(c, call(to, 2)).status == 999);
	const Answer second = r.run(s, recv(e));
	m.on_core(0, [&] {
		auto& o = r.k.kernel.header(uint8_t(obj::Kind::reply_token), named.index);
		CHECK(core::object::Kinds<World>::close_unshared(named.kind, o, named.gen));
	});
	r.settle();
	CHECK_MSG(c.busy, "an old token ended a later call");
	CHECK(r.run(s, reply(second.r4, 6)).status == KAOS_OK);
	CHECK(!c.busy && c.last.r1 == 6);
	CHECK(r.all_back());
}

// §4.9.
KAOS_HOST_TEST(ipc, reply_recv, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	Party &s = r.party(), &c = r.party(), &d = r.party();
	const uint64_t e = r.endpoint(s);
	const uint64_t to = r.give(c, r.slot(s, e).header, KAOS_RIGHT_CALL);
	const uint64_t to_d = r.give(d, r.slot(s, e).header, KAOS_RIGHT_CALL);
	CHECK(r.run(c, call(to, 1)).status == 999);
	CHECK(r.run(d, call(to_d, 2)).status == 999);
	const Answer one = r.run(s, recv(e));
	CHECK(one.r1 == 1);
	// Its errors change nothing.
	CHECK(r.run(s, reply_recv(one.r4, 1, 33, e)).status == KAOS_INVALID);
	CHECK(r.run(s, reply_recv(one.r4, 1, 0, 0)).status == KAOS_BAD_HANDLE);
	s.page[0] = 0;
	CHECK(r.run(s, reply_recv(one.r4, 1, kaos_meta(1, 1), e)).status == KAOS_BAD_HANDLE);
	CHECK(c.busy);
	const Answer two = r.run(s, reply_recv(one.r4, 11, 0, e)); // the next without a wait
	CHECK(two.status == KAOS_OK && two.r1 == 2);
	CHECK(!c.busy && c.last.r1 == 11);
	r.kill(d);
	// Its caller is gone: that is not an answer, and it waits for the next.
	CHECK(r.run(s, reply_recv(two.r4, 12, 0, e)).status == 999);
	CHECK(r.run(c, call(to, 3)).status == 999);
	CHECK(!s.busy && s.last.r1 == 3);
	CHECK(r.run(s, reply_recv(s.last.r4, 13, 0, e, 1)).status == KAOS_WOULD_BLOCK);
	CHECK(!c.busy && c.last.r1 == 13);
	CHECK(r.held(s) == 1);
	// The endpoint gone, the call it brought is still answered.
	CHECK(r.run(c, call(to, 4)).status == 999);
	const Answer last = r.run(s, recv(e));
	CHECK(r.run(s, close(e)).status == KAOS_OK);
	CHECK(r.run(s, reply_recv(last.r4, 14, 0, e)).status == KAOS_REVOKED);
	CHECK(!c.busy && c.last.status == KAOS_OK && c.last.r1 == 14);
	CHECK(r.all_back());
}

// §4.14: a deadline ends a wait, never a call that has been taken.
KAOS_HOST_TEST(ipc, deadlines, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	Party &s = r.party(), &c = r.party();
	const uint64_t e = r.endpoint(s);
	const uint64_t to = r.give(c, r.slot(s, e).header, KAOS_RIGHT_CALL), mem = r.memory(c);
	const auto soon = [] { return HostKernel::P::now_ns() + 200'000; };
	const auto pass = [&](uint64_t t) {
		(void)m.run_until([&] { return HostKernel::P::now_ns() > t; }, 1'000'000);
	};
	const uint32_t refs = r.named(mem, &c.d->table)->refs;
	c.page[0] = mem;
	uint64_t t = soon();
	CHECK(r.run(c, call(to, 1, kaos_meta(1, 1), t)).status == 999);
	pass(t);
	r.settle();
	CHECK(!c.busy && c.last.status == KAOS_TIMED_OUT);
	CHECK(r.named(mem, &c.d->table)->refs == refs && r.slot(s, e).queued == 0);
	t = soon();
	CHECK(r.run(s, recv(e, t)).status == 999);
	pass(t);
	r.settle();
	CHECK(!s.busy && s.last.status == KAOS_TIMED_OUT);
	CHECK(r.slot(s, e).recv_count == 0 && r.slot(s, e).timeouts_total == 2);
	t = soon();
	CHECK(r.run(c, call(to, 1, 0, t)).status == 999);
	const Answer a = r.run(s, recv(e, t));
	CHECK(a.status == KAOS_OK);
	pass(t + 200'000);
	r.settle();
	CHECK(c.busy && !s.busy);
	CHECK(r.run(s, reply(a.r4, 4)).status == KAOS_OK);
	CHECK(!c.busy && c.last.status == KAOS_OK);
	CHECK(r.all_back());
}

// §4.14: a BOUNDED call's deadline covers the answer. The late reply's capabilities go back, and
// the next call, by the same token slot, is another.
KAOS_HOST_TEST(ipc, bounded, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	Party &s = r.party(), &c = r.party();
	const uint64_t e = r.endpoint(s), mem = r.memory(s);
	const uint64_t to = r.give(c, r.slot(s, e).header, KAOS_RIGHT_CALL);
	const uint32_t refs = r.named(mem, &s.d->table)->refs;
	const auto pass = [&](uint64_t t) {
		(void)m.run_until([&] { return HostKernel::P::now_ns() > t; }, 1'000'000);
		r.settle();
	};
	s.page[0] = mem;
	for (const bool waits : {false, true}) { // whichever side comes first
		const uint64_t t = HostKernel::P::now_ns() + 200'000;
		if (waits) {
			CHECK(r.run(s, recv(e)).status == 999);
		}
		CHECK(r.run(c, call(to, 1, KAOS_META_BOUNDED, t)).status == 999);
		if (!waits) {
			(void)r.run(s, recv(e));
		}
		const Answer got = s.last;
		REQUIRE(!s.busy && got.status == KAOS_OK);
		CHECK_MSG(got.r2 == 0, "the receiver sees the bit");
		pass(t + 200'000);
		CHECK_MSG(!c.busy && c.last.status == KAOS_TIMED_OUT, "a bounded call waits on");
		if (c.busy) {
			return; // the control
		}
		CHECK(r.run(c, call(to, 2)).status == 999);
		CHECK(r.run(s, reply(got.r4, 9, kaos_meta(1, 1))).status == KAOS_REVOKED);
		CHECK(c.busy && r.named(mem, &s.d->table)->refs == refs);
		const Answer next = r.run(s, recv(e));
		CHECK(next.r1 == 2 && r.run(s, reply(next.r4, 3)).status == KAOS_OK);
		CHECK(!c.busy && c.last.status == KAOS_OK && c.last.r1 == 3);
	}
	// In time, and the deadline that is left over does nothing to the call after it.
	const uint64_t t = HostKernel::P::now_ns() + 400'000;
	CHECK(r.run(c, call(to, 4, KAOS_META_BOUNDED, t)).status == 999);
	const Answer in_time = r.run(s, recv(e));
	CHECK(r.run(s, reply(in_time.r4, 5)).status == KAOS_OK);
	CHECK(!c.busy && c.last.status == KAOS_OK);
	CHECK(r.run(c, call(to, 6, KAOS_META_BOUNDED)).status == 999); // 0: for ever
	const Answer last = r.run(s, recv(e));
	pass(t + 200'000);
	CHECK(c.busy);
	CHECK(r.run(s, close(last.r4)).status == KAOS_OK);
	CHECK(!c.busy && c.last.status == KAOS_CANCELED);
	CHECK(r.all_back());
}

// §4.17: a session's value with each call; and its end told once, before any call, whoever has the
// last CALL and however it goes.
KAOS_HOST_TEST(ipc, badges, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	Party &s = r.party(), &c = r.party();
	const uint64_t e = r.endpoint(s);
	core::ipc::EndpointSlot& slot = r.slot(s, e);
	const auto mint = [&](uint64_t value) {
		const Answer a = r.run(s, user_call(KAOS_SYS_BADGE_MINT, e, value));
		CHECK(a.status == KAOS_OK);
		return a.r1;
	};
	// Moved: the client's handle is the session's only one.
	const auto to_client = [&](uint64_t h, uint32_t rights) {
		const uint64_t to = r.give(c, *r.named(h, &s.d->table), rights);
		const uint64_t gone = r.slot(s, e).notices;
		CHECK(r.run(s, close(h)).status == KAOS_OK);
		CHECK(r.slot(s, e).notices == gone);
		return to;
	};
	const auto told = [&](const Answer& a, uint64_t value) {
		return a.status == KAOS_OK && a.r1 == KAOS_KMSG_BADGE_GONE && a.r2 == KAOS_META_KERNEL &&
		       a.r3 == value && a.r4 == 0;
	};
	CHECK(r.run(s, user_call(KAOS_SYS_BADGE_MINT, e, 0)).status == KAOS_INVALID);
	CHECK(r.run(s, user_call(KAOS_SYS_BADGE_MINT, 0, 1)).status == KAOS_BAD_HANDLE);
	const uint64_t plain = r.give(c, slot.header, KAOS_RIGHT_CALL);
	CHECK(r.run(c, user_call(KAOS_SYS_BADGE_MINT, plain, 1)).status == KAOS_NO_RIGHTS);
	constexpr uint32_t kSession = KAOS_RIGHT_CALL | KAOS_RIGHT_GRANT;
	const uint64_t a1 = to_client(mint(71), kSession), a2 = to_client(mint(71), kSession);
	CHECK(slot.sessions == 2);
	// The value, both ways to a server.
	CHECK(r.run(c, call(a1, 5)).status == 999);
	Answer a = r.run(s, recv(e));
	CHECK(a.r1 == 5 && a.r3 == 71 && a.r2 == 0);
	CHECK(r.run(s, reply_recv(a.r4, 0, 0, e)).status == 999);
	CHECK(r.run(c, call(plain, 6)).status == 999);
	CHECK(!s.busy && s.last.r1 == 6 && s.last.r3 == 0);
	CHECK(r.run(s, reply(s.last.r4, 0)).status == KAOS_OK);
	CHECK(r.run(c, recv(a1)).status == KAOS_BAD_HANDLE);
	// A copy keeps the session. The last one's end comes before a call that waits.
	const Answer copy = r.run(c, user_call(KAOS_SYS_CAP_COPY, a1, KAOS_RIGHT_CALL, 0));
	CHECK(r.run(c, close(a1)).status == KAOS_OK && slot.notices == 0);
	Party& c2 = r.party(c.d);
	CHECK(r.run(c2, call(a2, 7)).status == 999);
	CHECK(r.run(c, close(copy.r1)).status == KAOS_OK);
	CHECK(slot.notices == 1 && slot.sessions == 2); // the server does not know yet
	CHECK(told(r.run(s, recv(e, 1)), 71));
	CHECK(slot.notices == 0 && slot.sessions == 1);
	a = r.run(s, recv(e));
	CHECK(a.r1 == 7 && a.r3 == 71);
	// A right given up is as good as a handle closed. The server waits: it is told at once.
	CHECK(r.run(s, reply_recv(a.r4, 0, 0, e)).status == 999);
	CHECK(r.run(c, user_call(KAOS_SYS_CAP_ATTENUATE, a2, KAOS_RIGHT_GRANT)).status == KAOS_OK);
	r.settle();
	CHECK_MSG(!s.busy && told(s.last, 71), "the server that waits was not told");
	if (s.busy) {
		return; // the control
	}
	CHECK(slot.sessions == 1); // the handle is there still
	CHECK(r.run(c, call(a2, 1)).status == KAOS_NO_RIGHTS);
	CHECK(r.run(c, close(a2)).status == KAOS_OK);
	CHECK(slot.sessions == 0 && slot.notices == 0);
	// One in a message that is never taken: the endpoint it was for told of it.
	const uint64_t other = r.endpoint(s);
	const uint64_t b = mint(9);
	s.page[0] = b;
	Party& s2 = r.party(s.d);
	s2.page[0] = b;
	CHECK(r.run(s2, call(other, 1, kaos_meta(1, 1))).status == 999);
	CHECK(r.run(s, close(b)).status == KAOS_OK && slot.notices == 0);
	r.kill(s2);
	CHECK(told(r.run(s, recv(e, 1)), 9));
	// The endpoint first: its notices go with it, and a session's calls are refused.
	const uint64_t x = to_client(mint(10), kSession), y = to_client(mint(11), kSession);
	CHECK(r.run(c, close(x)).status == KAOS_OK && slot.notices == 1);
	CHECK(r.run(s, close(e)).status == KAOS_OK);
	r.m.on_core(0, [&] { r.k.reclaim_all(); });
	CHECK(r.run(c, call(y, 1)).status == KAOS_REVOKED);
	CHECK(r.run(c, close(y)).status == KAOS_OK);
	CHECK(r.k.slots_out(obj::Kind::badge) == 0);
	CHECK(r.all_back());
}

// §4.18: every session of a value ends, with the calls that wait; the others go on, and no notice
// comes.
KAOS_HOST_TEST(ipc, revoke, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	Party &s = r.party(), &c = r.party(), &c2 = r.party();
	const uint64_t e = r.endpoint(s);
	core::ipc::EndpointSlot& slot = r.slot(s, e);
	const auto session = [&](Party& to, uint64_t value) {
		const Answer a = r.run(s, user_call(KAOS_SYS_BADGE_MINT, e, value));
		const uint64_t h = r.give(to, *r.named(a.r1, &s.d->table), KAOS_RIGHT_CALL);
		CHECK(a.status == KAOS_OK && r.run(s, close(a.r1)).status == KAOS_OK);
		return h;
	};
	const auto revoke = [](uint64_t h, uint64_t value) {
		return user_call(KAOS_SYS_BADGE_REVOKE, h, value);
	};
	std::vector<uint64_t> mine;
	mine.reserve(100);
	for (uint32_t i = 0; i < 100; i++) { // more than a step's, and one in two is another's
		mine.push_back(session(c, i % 2 == 0 ? 71 : 72));
	}
	const uint64_t two = session(c2, 72), one = session(c2, 71);
	CHECK(slot.sessions == 102);
	CHECK(r.run(s, revoke(e, 0)).status == KAOS_INVALID);
	CHECK(r.run(c, revoke(mine[0], 71)).status == KAOS_BAD_HANDLE);
	const uint64_t weak = r.give(c, slot.header, KAOS_RIGHT_CALL);
	CHECK(r.run(c, revoke(weak, 71)).status == KAOS_NO_RIGHTS);
	CHECK(r.run(s, revoke(e, 70)).status == KAOS_OK && s.last.r1 == 0);
	CHECK(r.run(c, call(mine[0], 1)).status == 999);
	CHECK(r.run(c2, call(two, 2)).status == 999 && slot.queued == 2);
	const Answer a = r.run(s, revoke(e, 71));
	CHECK(a.status == KAOS_OK && a.r1 == 1);
	CHECK(!c.busy && c.last.status == KAOS_REVOKED && c2.busy && slot.queued == 1);
	CHECK(slot.sessions == 51 && slot.walk_at == 0);
	CHECK(r.run(c, call(mine[2], 1)).status == KAOS_REVOKED);
	for (uint32_t i = 0; i < 100; i += 2) {
		CHECK(r.run(c, close(mine[i])).status == KAOS_OK);
	}
	CHECK(slot.notices == 0);
	Answer got = r.run(s, recv(e));
	CHECK(got.r1 == 2 && got.r3 == 72);
	// A taken call is answered, and the value can be given anew.
	CHECK(r.run(s, revoke(e, 72)).status == KAOS_OK && s.last.r1 == 0);
	CHECK(r.run(s, reply(got.r4, 8)).status == KAOS_OK);
	CHECK(!c2.busy && c2.last.r1 == 8);
	CHECK(r.run(c2, call(two, 1)).status == KAOS_REVOKED);
	CHECK(r.run(c2, call(one, 1)).status == KAOS_REVOKED);
	CHECK(slot.sessions == 0 && slot.badges_head == 0);
	const uint64_t again = session(c2, 72);
	CHECK(r.run(c2, call(again, 3)).status == 999);
	got = r.run(s, recv(e));
	CHECK(got.r1 == 3 && r.run(s, reply(got.r4, 0)).status == KAOS_OK);
	CHECK(r.run(c2, close(again)).status == KAOS_OK && slot.notices == 1);
	CHECK(r.run(s, revoke(e, 72)).status == KAOS_OK); // the notice stands
	CHECK(r.run(s, recv(e, 1)).r3 == 72);
	CHECK(r.all_back());
}

namespace {

// What the hook was told, last.
struct Verdict {
	ThreadSlot* t = nullptr;
	uint32_t status = 0, n = 0, count = 0;
	uint64_t tag = 0, word = 0;
} g_verdict;
constexpr uint64_t kAsk = 1004; // a "fault": a0 = the endpoint's handle in its own table

} // namespace

// §4.11: calls the kernel makes for a thread.
KAOS_HOST_TEST(ipc, kernel_calls, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	using Ipc = HostKernel::Ipc;
	g_verdict = {};
	Ipc::kernel_answer[uint8_t(core::sched::KCall::Fault)] =
	    [](ThreadSlot& t, uint32_t status, uint64_t tag, const uint64_t* words, uint32_t n) {
		    g_verdict = {&t, status, n, g_verdict.count + 1, tag, n != 0 ? words[n - 1] : 0};
		    core::answer(Threads::saved(t).frame, KAOS_OK, 4242 + tag);
	    };
	r.k.on_call = [&](uint32_t core, ThreadSlot& t, Frame& f) {
		if (crucible::frame_call_number(f) != kAsk) {
			HostKernel::Calls::dispatch(core, t, f);
			return;
		}
		const uint64_t words[8] = {1, 2, 3, 4, 5, 6, 7, 88};
		obj::ObjectHeader& o =
		    *r.named(crucible::frame_arg(f, 0), &Threads::domain_at(t.domain).table);
		const uint64_t gen = obj::generation(o.state) - crucible::frame_arg(f, 1);
		if (const uint32_t s =
		        Ipc::kernel_call(core, t, r.k.kernel.index_of(o), gen, 31,
		                         core::sched::KCall::Fault, KAOS_KMSG_FAULT, words, 8);
		    s != KAOS_OK) {
			core::answer(f, s);
		}
	};
	Party &s = r.party(), &c = r.party(nullptr, false), &d = r.party();
	const uint64_t e = r.endpoint(s, 1);
	core::ipc::EndpointSlot& slot = r.slot(s, e);
	const uint64_t to = r.give(c, slot.header, KAOS_RIGHT_CALL);
	const uint64_t to_d = r.give(d, slot.header, KAOS_RIGHT_CALL);
	const auto asked = [](const Answer& a) {
		return a.status == KAOS_OK && a.r1 == KAOS_KMSG_FAULT && a.r2 == (KAOS_META_KERNEL | 8) &&
		       a.r3 == 31 && a.r4 != 0;
	};
	CHECK(r.run(c, user_call(kAsk, to, 1)).status == KAOS_REVOKED); // an endpoint before this one
	CHECK(g_verdict.count == 0);
	// Behind a full queue: the limit is not the kernel's.
	CHECK(r.run(d, call(to_d, 1)).status == 999);
	CHECK_MSG(r.run(c, user_call(kAsk, to)).status == 999, "the queue's limit held the kernel");
	CHECK(slot.queued == 1 && slot.kqueued == 1);
	Answer a = r.run(s, recv(e));
	CHECK(a.r1 == 1 && r.run(s, reply(a.r4, 0)).status == KAOS_OK);
	s.page[7] = 0;
	a = r.run(s, recv(e));
	CHECK(asked(a) && s.page[0] == 1 && s.page[7] == 88 && slot.kqueued == 0);
	// Capabilities are refused, and the token is good still.
	const uint64_t mem = r.memory(s);
	const uint32_t refs = r.named(mem, &s.d->table)->refs;
	s.page[0] = mem;
	CHECK(r.run(s, reply(a.r4, 1, kaos_meta(1, 1))).status == KAOS_INVALID);
	CHECK(r.named(mem, &s.d->table)->refs == refs && g_verdict.count == 0 && c.busy);
	s.page[2] = 99;
	CHECK(r.run(s, reply(a.r4, 3, 3)).status == KAOS_OK);
	CHECK(g_verdict.t == c.t && g_verdict.status == KAOS_OK && g_verdict.tag == 3 &&
	      g_verdict.n == 3 && g_verdict.word == 99);
	r.settle();
	CHECK(!c.busy && c.last.r1 == 4245); // the hook's registers, not a call's
	// To a server that waits; and the token closed.
	CHECK(r.run(s, recv(e)).status == 999);
	CHECK(r.run(c, user_call(kAsk, to)).status == 999);
	CHECK(!s.busy && asked(s.last));
	CHECK(r.run(s, close(s.last.r4)).status == KAOS_OK);
	CHECK(g_verdict.status == KAOS_CANCELED && g_verdict.count == 2 && !c.busy);
	// The thread's own calls are its own again.
	CHECK(r.run(c, call(to, 5)).status == 999);
	a = r.run(s, recv(e));
	CHECK(a.r1 == 5 && a.r2 == 0 && r.run(s, reply(a.r4, 6)).status == KAOS_OK);
	CHECK(!c.busy && c.last.status == KAOS_OK && c.last.r1 == 6);
	// Killed with its question taken: the answer is too late, and the hook hears nothing.
	Party& k = r.party(c.d, false);
	CHECK(r.run(k, user_call(kAsk, to)).status == 999);
	a = r.run(s, recv(e));
	r.kill(k);
	CHECK(r.run(s, reply(a.r4, 0)).status == KAOS_REVOKED && g_verdict.count == 2);
	// The endpoint's end, with the question on its queue.
	CHECK(r.run(c, user_call(kAsk, to)).status == 999);
	CHECK(r.run(s, close(e)).status == KAOS_OK);
	r.m.on_core(0, [&] { r.k.reclaim_all(); });
	r.settle();
	CHECK(g_verdict.status == KAOS_REVOKED && g_verdict.count == 3 && !c.busy);
	CHECK(r.all_back());
}

// §4.3: a table that cannot give the four slots fails its own thread's call.
KAOS_HOST_TEST(ipc, reserved_slots, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	Party &s = r.party(), &c = r.party();
	const uint64_t e = r.endpoint(s);
	const uint64_t to = r.give(c, r.slot(s, e).header, KAOS_RIGHT_CALL);
	std::vector<uint64_t> filler;
	filler.reserve(obj::kLeafSlots);
	for (uint32_t i = 0; i < obj::kLeafSlots - 1 - 2 - 2; i++) { // slot 0, and all but two others
		filler.push_back(r.give(s, r.slot(s, e).header, KAOS_RIGHT_CALL));
	}
	r.k.refuse_after = 0;
	CHECK(r.run(s, recv(e)).status == KAOS_NO_MEMORY);
	CHECK(r.run(c, call(to, 5)).status == 999);
	CHECK(r.run(s, close(filler[0])).status == KAOS_OK);
	CHECK(r.run(s, close(filler[1])).status == KAOS_OK);
	const Answer a = r.run(s, recv(e));
	CHECK(a.status == KAOS_OK && a.r1 == 5);
	r.k.refuse_after = -1;
	CHECK(r.run(s, reply(a.r4, 1)).status == KAOS_OK);
	CHECK(r.all_back());
}

// Four cores: servers in reply_recv, clients with a capability in each call, and a thread that
// kills clients whatever they are doing.
KAOS_HOST_TEST(threaded, storm, MachineBuilder::qemu_virt().cores(4).mode(host::Mode::threaded))
{
	Rig r(m, 4);
	r.k.slow_save = true;
	constexpr uint32_t kClients = 5, kVictims = 60;
	constexpr uint64_t kCalls = 4000;
	DomainSlot *sd = nullptr, *cd = nullptr;
	m.on_core(0, [&] {
		sd = &r.domain();
		cd = &r.domain();
	});
	struct Shared {
		uint64_t e = 0, to = 0, mem = 0;
		std::atomic<uint32_t> left = kClients;
		std::atomic<uint32_t> wrong = 0;
	} sh;
	m.on_core(0, [&] {
		(void)HostKernel::Ipc::endpoint_create(0, 0, 4096, kBoth, sd->table, sh.e);
		obj::ObjectHeader& o = *r.named(sh.e, &sd->table);
		(void)r.k.kernel.install(cd->table, o, obj::generation(o.state), KAOS_RIGHT_CALL, true,
		                         sh.to);
		core::vm::ObjRef ref{};
		(void)HostKernel::Vm::create(0, 1, 0, 1, r.k.koids[0], ref);
		(void)r.k.kernel.install(cd->table, HostKernel::Vm::at(ref).header, ref.gen, kAll, false,
		                         sh.mem);
	});
	const auto regs = [](const Frame& f) { return &f.x[crucible::rv64::reg(10)]; };
	// A server closes what it was sent, and answers with tag + 1.
	const auto server = [&](uint64_t* const* page) {
		return [&, page, step = 0, tag = uint64_t{0}, token = uint64_t{0},
		        cap = uint64_t{0}](const Frame& f) mutable {
			const uint64_t* a = regs(f);
			if (step == 0) {
				step = 1;
				return recv(sh.e);
			}
			if (step == 1) {
				sh.wrong += a[0] != KAOS_OK;
				tag = a[1];
				token = a[4];
				cap = (*page)[1];
				step = 2;
				return close(cap);
			}
			sh.wrong += a[0] != KAOS_OK;
			step = 1;
			(*page)[0] = tag * 3;
			return reply_recv(token, tag + 1, 1, sh.e);
		};
	};
	const auto client = [&](uint64_t* const* page, uint64_t calls) {
		return [&, page, calls, n = uint64_t{0}](const Frame& f) mutable {
			const uint64_t* a = regs(f);
			if (n != 0) {
				sh.wrong += a[0] != KAOS_OK || a[1] != n + 1 || (*page)[0] != n * 3;
			}
			if (n == calls) {
				sh.left--;
				return user_call(KAOS_SYS_THREAD_EXIT, 0);
			}
			n++;
			(*page)[0] = 7;
			(*page)[1] = sh.mem;
			return call(sh.to, n, kaos_meta(2, 1));
		};
	};
	std::deque<uint64_t*> pages;
	const auto add = [&](DomainSlot& d, auto make) -> Party& {
		uint64_t** page = &pages.emplace_back(nullptr);
		const uint64_t pc = r.next_pc += 0x1000;
		m.script_for_entry(pc, std::make_unique<LambdaThread>(make(page)));
		Party& p = r.parties.emplace_back();
		m.on_core(0, [&] {
			p.d = &d;
			const uint32_t pfn = HostKernel::FrameWorld::alloc(true);
			*page = p.page = HostKernel::P::message_words(pfn);
			(void)Threads::thread_create(d, *r.x, {.pc = pc, .msg_pfn = pfn}, kAll, r.root,
			                             r.keep());
			p.t = &core::sched::thread_of(*r.named(r.handles.back()));
		});
		return p;
	};
	for (int i = 0; i < 2; i++) {
		(void)add(*sd, server);
	}
	for (uint32_t i = 0; i < kClients; i++) {
		(void)add(*cd, [&](uint64_t** p) { return client(p, kCalls); });
	}
	const size_t first_victim = r.parties.size();
	for (uint32_t i = 0; i < kVictims; i++) {
		(void)add(*cd, [&](uint64_t** p) { return client(p, ~0ull); });
	}
	constexpr uint64_t kKill = 1003;
	std::atomic<uint32_t> next = 0;
	r.k.on_call = [&](uint32_t c, ThreadSlot& t, Frame& f) {
		if (crucible::frame_call_number(f) != kKill) {
			HostKernel::Calls::dispatch(c, t, f);
			return;
		}
		const uint32_t i = next++;
		core::answer(f, KAOS_OK, i);
		if (i < kVictims) {
			(void)Sched::start(*r.parties[first_victim + i].t);
		}
		if (i >= 4 && i < kVictims + 4) {
			Sched::kill(*r.parties[first_victim + i - 4].t, 1);
		}
	};
	(void)add(*cd, [&](uint64_t**) {
		return [&, n = 0u](const Frame& f) mutable {
			if (n > 16 && regs(f)[1] >= kVictims + 4 && n % 16 == 1) {
				return user_call(KAOS_SYS_THREAD_EXIT, 0);
			}
			return n++ % 16 != 0 ? UserStep{host::UserAction::compute, {}} : user_call(kKill);
		};
	});
	m.on_core(0, [&] {
		for (size_t i = 0; i < r.parties.size(); i++) {
			if (i < first_victim || i >= first_victim + kVictims) {
				(void)Sched::start(*r.parties[i].t);
			}
		}
		Sched::schedule(0);
	});
	std::atomic<bool> empty = false;
	r.k.on_domain_empty = [&](DomainSlot& d) { empty = &d == cd; };
	const bool done =
	    r.k.run_threaded([&] { return sh.left == 0 && next >= kVictims + 4 && empty; }, 20'000'000);
	if (!done) {
		std::fprintf(stderr, "left %u next %u \n", sh.left.load(), next.load());
	}
	CHECK_MSG(done, "a call was never answered");
	CHECK(sh.wrong == 0);
	CHECK(r.k.resumed_unsaved == 0u);
	CHECK(core::ipc::endpoint_of(*r.named(sh.e, &sd->table)).calls_total >= kClients * kCalls);
	CHECK(r.held(r.parties[0]) <= 4); // the endpoint, and what a killed caller's call brought
	CHECK(r.all_back());
}

// Four cores: two holders of a session drop it at once, one by giving up the right and then
// closing, while servers take calls and notices. Each session's end is told once.
KAOS_HOST_TEST(threaded, sessions, MachineBuilder::qemu_virt().cores(4).mode(host::Mode::threaded))
{
	Rig r(m, 4);
	r.k.slow_save = true;
	constexpr uint32_t kPairs = 2;
	constexpr uint64_t kRounds = 3000;
	DomainSlot *sd = nullptr, *cd = nullptr;
	uint64_t e = 0, to = 0;
	m.on_core(0, [&] {
		sd = &r.domain();
		cd = &r.domain();
		(void)HostKernel::Ipc::endpoint_create(0, 0, 0, kBoth, sd->table, e);
		obj::ObjectHeader& o = *r.named(e, &sd->table);
		(void)r.k.kernel.install(cd->table, o, obj::generation(o.state), KAOS_RIGHT_MANAGE, true,
		                         to);
	});
	struct Pair {
		std::atomic<uint64_t> second = 0; // the copy, for the other thread to close
		std::vector<std::atomic<uint32_t>> told = std::vector<std::atomic<uint32_t>>(kRounds + 1);
	};
	std::array<Pair, kPairs> pairs;
	std::atomic<uint32_t> wrong = 0, notices = 0;
	const auto regs = [](const Frame& f) { return &f.x[crucible::rv64::reg(10)]; };
	const auto server = [&](const Frame& f) {
		const uint64_t* a = regs(f);
		if (a[0] == KAOS_OK && a[2] == KAOS_META_KERNEL) {
			pairs[a[3] >> 32].told[uint32_t(a[3])]++;
			notices++;
		} else if (a[0] == KAOS_OK && a[4] != 0) {
			wrong += a[1] != a[3]; // the tag a holder gives is its session's value
			return reply_recv(a[4], 0, 0, e);
		}
		return recv(e);
	};
	const auto holder = [&](uint32_t i) {
		return [&, i, step = 0, h = uint64_t{0}, n = uint64_t{0}](const Frame& f) mutable {
			const uint64_t* a = regs(f);
			const uint64_t value = uint64_t{i} << 32 | n;
			switch (step++) {
			case 0:
				if (pairs[i].second != 0) { // the last round's is not closed yet
					step = 0;
					return user_call(KAOS_SYS_SCHED, KAOS_SCHED_OP_YIELD);
				}
				if (n == kRounds) {
					return user_call(KAOS_SYS_THREAD_EXIT, 0);
				}
				n++;
				return user_call(KAOS_SYS_BADGE_MINT, to, value + 1);
			case 1:
				wrong += a[0] != KAOS_OK;
				h = a[1];
				return user_call(KAOS_SYS_CAP_COPY, h, KAOS_RIGHT_CALL, 0);
			case 2:
				wrong += a[0] != KAOS_OK;
				pairs[i].second = a[1];
				return n % 4 == 0 ? call(h, value) : user_call(KAOS_SYS_CAP_ATTENUATE, h, 0);
			default:
				wrong += a[0] != KAOS_OK;
				step = 0;
				return close(h);
			}
		};
	};
	const auto closer = [&](uint32_t i) {
		return [&, i, had = false, n = uint64_t{0}](const Frame&) mutable {
			if (had) {
				had = false;
				n++;
				pairs[i].second = 0;
			}
			const uint64_t h = pairs[i].second;
			if (n == kRounds) {
				return user_call(KAOS_SYS_THREAD_EXIT, 0);
			}
			had = h != 0;
			return had ? close(h) : user_call(KAOS_SYS_SCHED, KAOS_SCHED_OP_YIELD);
		};
	};
	const auto add = [&](DomainSlot& d, std::function<UserStep(const Frame&)> script) {
		const uint64_t pc = r.next_pc += 0x1000;
		m.script_for_entry(pc, std::make_unique<LambdaThread>(std::move(script)));
		Party& p = r.parties.emplace_back();
		m.on_core(0, [&] {
			p.d = &d;
			(void)Threads::thread_create(d, *r.x, {.pc = pc}, kAll, r.root, r.keep());
			p.t = &core::sched::thread_of(*r.named(r.handles.back()));
		});
	};
	add(*sd, server);
	add(*sd, server);
	for (uint32_t i = 0; i < kPairs; i++) {
		add(*cd, holder(i));
		add(*cd, closer(i));
	}
	m.on_core(0, [&] {
		for (const Party& p : r.parties) {
			(void)Sched::start(*p.t);
		}
		Sched::schedule(0);
	});
	const bool done = r.k.run_threaded([&] { return notices >= kPairs * kRounds; }, 20'000'000);
	CHECK_MSG(done, "a session's end was not told");
	CHECK(wrong == 0);
	for (const Pair& p : pairs) {
		CHECK_MSG(std::ranges::all_of(p.told.begin() + 1, p.told.end(),
		                              [](const auto& n) { return n == 1; }),
		          "a session's end told twice, or not");
	}
	CHECK(core::ipc::endpoint_of(*r.named(e, &sd->table)).notices == 0);
	CHECK(r.all_back());
}
