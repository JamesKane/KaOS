// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The records of the teams, and the receiver (LLD-03.7 §3.1, §4.2). What needs the registrar
// (ATTACH, DETACH, END, ANSWER, parked teams) comes with it (P2.registrar, D-136).
#include "server.hpp"

#include <kaos/abi/rights.h>
#include <kaos/service/ask.hpp>
#include <kaos/service/lock.hpp>
#include <kaos/service/table.hpp>

namespace kaos::debug {

namespace {

using service::Ask;
using service::Hold;
using service::kcall;

constexpr uint32_t kBadgesMax = 4;     // of each kind, of one team
constexpr uint32_t kStartedMax = 1024; // by one caller that is no service
constexpr uint32_t kSweep = 16, kQueue = 64;
constexpr uint32_t kProof =
    uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_DEBUG | KAOS_RIGHT_KILL;
constexpr uint32_t kGiven = uint32_t{KAOS_DEBUG_SERVICE} | KAOS_DEBUG_LIST | KAOS_DEBUG_MAY_ATTACH;

struct Team {
	uint64_t key = 0; // its koid
	kaos_koid_t starter = 0;
	kaos_handle_t domain = 0;
	uint32_t flags = 0, started = 0;
	uint32_t badges[2]{}; // its own, and CLIENT ones
	Names names;
};

constinit service::Lock g_lock; // of the records
constinit service::Table<Team> g_teams;
constinit uint32_t g_swept = 0;

// One that fills it and one that empties it; the collector sleeps on g_in.
constinit Fault g_queue[kQueue]{};
constinit uint32_t g_in = 0, g_out = 0;

void drop(Team* t)
{
	if (Team* const starter = g_teams.find(t->starter); starter != nullptr) {
		starter->started -= starter->started != 0 ? 1 : 0;
	}
	service::close(t->domain);
	g_teams.remove(t);
}

void sweep()
{
	for (uint32_t i = 0; i < kSweep && g_teams.places() != 0; i++) {
		Team* const t = g_teams.place(g_swept++ % g_teams.places());
		if (t != nullptr && !service::domain_lives(t->domain)) {
			drop(t);
		}
	}
}

// A service's badge may give every flag (LLD-03.2 §4.3); a team's own, what it has.
uint32_t flags_of(uint64_t badge)
{
	if ((badge & KAOS_BADGE_INIT) != 0) {
		return kGiven;
	}
	const Team* const t = g_teams.find(badge & ~KAOS_BADGE_DEBUG_CLIENT);
	return t != nullptr ? t->flags : 0;
}

void open(Ask& ask)
{
	const uint64_t* const w = ask.words;
	const uint64_t koid = ask.count == KAOS_DEBUG_SESSION_WORDS ? w[1] : 0;
	const uint64_t name = w[2] & 0xFFFF'FFFF, path = w[2] >> 32;
	if (koid == 0 || koid >= KAOS_BADGE_DEBUG_CLIENT || name > KAOS_DEBUG_NAME_MAX ||
	    path > KAOS_DEBUG_PATH_MAX || !ask.proves(koid, kProof)) {
		return ask.answer(KAOS_REPLY_BAD_REQUEST);
	}
	const auto flags = static_cast<uint32_t>(w[0]);
	const bool service = (ask.badge & KAOS_BADGE_INIT) != 0;
	const Hold hold(g_lock);
	sweep();
	if ((flags & ~(flags_of(ask.badge) | KAOS_DEBUG_RECORD_ONLY | KAOS_DEBUG_CLIENT)) != 0) {
		return ask.answer(KAOS_REPLY_NOT_ALLOWED);
	}
	const uint64_t from_koid = service ? 0 : ask.badge & ~KAOS_BADGE_DEBUG_CLIENT;
	Team* from = g_teams.find(from_koid);
	Team* t = g_teams.find(koid);
	if (t == nullptr) {
		if (from != nullptr && from->started >= kStartedMax) {
			return ask.answer(KAOS_REPLY_LIMIT);
		}
		t = g_teams.add(koid);
		if (t == nullptr) {
			return ask.answer(KAOS_REPLY_NO_MEMORY);
		}
		t->starter = from_koid;
		t->flags = flags & kGiven;
		t->domain = ask.got[0];
		ask.got[0] = 0;
		t->names.set({reinterpret_cast<const char*>(&w[KAOS_DEBUG_NAME_WORD]), name},
		             {reinterpret_cast<const char*>(&w[KAOS_DEBUG_PATH_WORD]), path});
		from = g_teams.find(from_koid); // the table may have moved
		if (from != nullptr) {
			from->started++;
		}
	}
	if ((flags & KAOS_DEBUG_RECORD_ONLY) != 0) {
		return ask.answer(KAOS_REPLY_DONE);
	}
	const bool client = (flags & KAOS_DEBUG_CLIENT) != 0;
	if (t->badges[client ? 1 : 0] >= kBadgesMax) {
		return ask.answer(KAOS_REPLY_LIMIT);
	}
	const kaos_sysret r = kcall(KAOS_SYS_BADGE_MINT, service::self().endpoint,
	                            koid | (client ? KAOS_BADGE_DEBUG_CLIENT : 0));
	if (r.status != KAOS_OK) {
		return ask.answer(KAOS_REPLY_NO_MEMORY);
	}
	t->badges[client ? 1 : 0]++;
	ask.give(KAOS_REPLY_DONE, r.r1, 0);
}

void teams(Ask& ask)
{
	if (ask.count != 1) {
		return ask.answer(KAOS_REPLY_BAD_REQUEST);
	}
	const Hold hold(g_lock);
	if ((flags_of(ask.badge) & KAOS_DEBUG_LIST) == 0) {
		return ask.answer(KAOS_REPLY_NOT_ALLOWED);
	}
	uint64_t after = ask.words[0];
	uint32_t n = 0;
	for (; n < KAOS_DEBUG_TEAMS_MAX; n++) {
		const Team* least = nullptr;
		for (uint32_t i = 0; i < g_teams.places(); i++) {
			const Team* const t = g_teams.place(i);
			if (t != nullptr && t->key > after && (least == nullptr || t->key < least->key)) {
				least = t;
			}
		}
		if (least == nullptr) {
			break;
		}
		after = least->key;
		ask.words[2 + 2 * n] = least->key;
		ask.words[3 + 2 * n] = least->starter;
	}
	ask.words[0] = n;
	ask.words[1] = after;
	ask.answer(KAOS_REPLY_DONE, 2 + 2 * n);
}

void team(Ask& ask)
{
	if (ask.count != 1) {
		return ask.answer(KAOS_REPLY_BAD_REQUEST);
	}
	const Hold hold(g_lock);
	if ((flags_of(ask.badge) & KAOS_DEBUG_LIST) == 0) {
		return ask.answer(KAOS_REPLY_NOT_ALLOWED);
	}
	const Team* const t = g_teams.find(ask.words[0]);
	kaos_domain_info i{};
	if (t == nullptr ||
	    kcall(KAOS_SYS_DOMAIN_INFO, t->domain, reinterpret_cast<uint64_t>(&i)).status != KAOS_OK) {
		return ask.answer(KAOS_REPLY_NOT_FOUND);
	}
	ask.words[0] = i.live_threads;
	ask.words[1] = i.frames_used;
	ask.words[2] = 0; // the kernel counts processor time by thread; the sum is D-136
	ask.words[3] = i.state;
	ask.words[4] = t->names.name_size;
	const uint32_t words = (t->names.name_size + 7u) / 8;
	__builtin_memcpy(&ask.words[5], t->names.name, 8 * size_t{words});
	ask.answer(KAOS_REPLY_DONE, 5 + words);
}

void gone(uint64_t badge)
{
	const Hold hold(g_lock);
	Team* const t =
	    (badge & KAOS_BADGE_INIT) == 0 ? g_teams.find(badge & ~KAOS_BADGE_DEBUG_CLIENT) : nullptr;
	if (t == nullptr) {
		return;
	}
	uint32_t& badges = t->badges[(badge & KAOS_BADGE_DEBUG_CLIENT) != 0 ? 1 : 0];
	badges -= badges != 0 ? 1 : 0;
#ifndef KAOS_DEBUG_FLAW_GONE
	if (service::domain_lives(t->domain)) {
		return; // it let go of its slot 12: its record is still its record
	}
#endif
	drop(t);
}

void enqueue(Ask& ask)
{
	const uint32_t in = __atomic_load_n(&g_in, __ATOMIC_RELAXED);
	Fault f;
	f.badge = ask.badge;
	f.when = service::now(*service::self().support);
	__builtin_memcpy(f.words, ask.words, sizeof f.words);
	f.token = ask.take_token();
	if (in - __atomic_load_n(&g_out, __ATOMIC_ACQUIRE) == kQueue) {
		ask.words[0] = KAOS_EXIT_FAULT; // no time for this one
		(void)kcall(KAOS_SYS_IPC_REPLY, f.token, KAOS_VERDICT_KILL_DOMAIN, kaos_meta(1, 0));
		return;
	}
	g_queue[in % kQueue] = f;
	__atomic_store_n(&g_in, in + 1, __ATOMIC_RELEASE);
	(void)kcall(KAOS_SYS_ADDR_WAKE, reinterpret_cast<uint64_t>(&g_in), 1);
}

void take(Ask& ask)
{
	if (ask.kernel) {
		if (ask.tag == KAOS_KMSG_FAULT) {
			return enqueue(ask);
		}
		(void)ask.take_token();
		if (ask.tag == KAOS_KMSG_BADGE_GONE) {
			gone(ask.badge);
		}
		return;
	}
	switch (ask.tag) {
	case KAOS_DEBUG_PROBE:
		ask.words[0] = KAOS_DEBUG_VERSION;
		return ask.answer(KAOS_REPLY_DONE, 1);
	case KAOS_DEBUG_SESSION:
		return open(ask);
	case KAOS_DEBUG_TEAMS:
		return teams(ask);
	case KAOS_DEBUG_TEAM:
		return team(ask);
	case KAOS_DEBUG_ATTACH:
	case KAOS_DEBUG_DETACH:
	case KAOS_DEBUG_END:
	case KAOS_DEBUG_ANSWER:
		return ask.answer(KAOS_REPLY_NOT_ALLOWED);
	default:
		return;
	}
}

void receive(uint64_t /*argument*/)
{
	const Caller me = service::me();
	for (;;) {
		const kaos_sysret r =
		    kaos_syscall_short(KAOS_SYS_IPC_RECV, service::self().endpoint, 0, 0, 0, 0);
		if (r.status != KAOS_OK) {
			return;
		}
		Ask ask(me.words, r, KAOS_REPLY_BAD_REQUEST);
		take(ask);
	}
}

void collector(uint64_t /*argument*/)
{
	for (uint32_t out = 0;; out++) {
		for (;;) {
			const uint32_t in = __atomic_load_n(&g_in, __ATOMIC_ACQUIRE);
			if (in != out) {
				break;
			}
			(void)kcall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<uint64_t>(&g_in), in);
		}
		const Fault f = g_queue[out % kQueue];
		__atomic_store_n(&g_out, out + 1, __ATOMIC_RELEASE);
		collect(f);
	}
}

} // namespace

bool known(kaos_koid_t koid, Known& out)
{
	const Hold hold(g_lock);
	const Team* const t = g_teams.find(koid);
	if (t == nullptr) {
		return false;
	}
	out.koid = koid;
	out.names = t->names;
	out.domain = kcall(KAOS_SYS_CAP_COPY, t->domain, kProof).r1;
	return out.domain != 0;
}

} // namespace kaos::debug

int kaos::service::service_main()
{
	if (self().endpoint == 0) {
		return 1;
	}
	if (!spawn(debug::write_reports, 0, debug::kWorker, "debug.writer") ||
	    !spawn(debug::collector, 0, debug::kWorker, "debug.collector") ||
	    !spawn(debug::receive, 0, debug::kReceiver, "debug.receiver")) {
		return 2;
	}
	ready();
	wait_for_stop();
	return 0;
}
