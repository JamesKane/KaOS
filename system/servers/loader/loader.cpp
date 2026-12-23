// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The loader service (LLD-03.3): so far for the files of the boot image alone, which are slices of
// it, so nothing is cached and no session holds anything. Volumes come with P2.storage (D-135).
#include <kaos/loader/boot.hpp>
#include <kaos/service/ask.hpp>
#include <kaos/service/lock.hpp>
#include <kaos/service/service.hpp>
#include <kaos/service/table.hpp>

namespace kaos::loader {

namespace {

using service::Ask;
using service::Hold;
using service::kcall;

constexpr uint32_t kReceivers = 2;
constexpr uint8_t kPriority = 100;       // LLD-03.6 §4.3
constexpr uint32_t kSessionsMax = 16384; // a badge each, which this team pays for

struct Session {
	uint64_t key = 0; // the badge's value, never one twice
	kaos_koid_t team = 0;
	uint32_t flags = 0;
};

constinit BootImages g_images;
constinit service::Lock g_lock; // of the two below
constinit service::Table<Session> g_sessions;
constinit uint64_t g_last = 0;

uint32_t flags_of(uint64_t badge) // 0 too for one that is gone
{
	if ((badge & KAOS_BADGE_INIT) != 0) {
		return KAOS_LOAD_SESSION_BOOT;
	}
	const Hold hold(g_lock);
	const Session* const s = g_sessions.find(badge);
	return s != nullptr ? s->flags : 0;
}

void open(Ask& ask)
{
	const uint64_t flags = ask.words[0], team = ask.words[1], exe = ask.words[2];
	if (ask.count != 3 || ask.caps != 0 || exe > g_images.files().count()) {
		return ask.answer(KAOS_LOADER_BAD_REQUEST);
	}
	if ((flags & ~uint64_t{flags_of(ask.badge)}) != 0) {
		return ask.answer(KAOS_LOADER_NO_RIGHTS);
	}
	uint64_t value = 0;
	{
		const Hold hold(g_lock);
		if (g_sessions.count() >= kSessionsMax) {
			return ask.answer(KAOS_LOADER_LIMIT);
		}
		value = ++g_last;
		Session* const s = g_sessions.add(value);
		if (s == nullptr) {
			return ask.answer(KAOS_LOADER_NO_MEMORY);
		}
		s->team = team;
		s->flags = static_cast<uint32_t>(flags);
	}
	const kaos_sysret r = kcall(KAOS_SYS_BADGE_MINT, service::self().endpoint, value);
	if (r.status != KAOS_OK) {
		const Hold hold(g_lock);
		g_sessions.remove(g_sessions.find(value));
		return ask.answer(KAOS_LOADER_NO_MEMORY);
	}
	ask.give(0, r.r1, 0); // if it does not arrive, BADGE_GONE comes
}

void take(Ask& ask)
{
	if (ask.kernel) {
		if (ask.tag == KAOS_KMSG_BADGE_GONE) {
			const Hold hold(g_lock);
			if (Session* const s = g_sessions.find(ask.badge); s != nullptr) {
				g_sessions.remove(s);
			}
		}
		(void)ask.take_token();
		return;
	}
	switch (ask.tag) {
	case KAOS_LOADER_PROBE:
		ask.words[0] = KAOS_LOADER_VERSION;
		return ask.answer(0, 1);
	case KAOS_LOADER_SESSION:
		return open(ask);
	case KAOS_LOADER_LOAD:
		return ask.answer(KAOS_LOADER_NO_VOLUME);
	case KAOS_LOADER_LOAD_BOOT: {
		if ((flags_of(ask.badge) & KAOS_LOAD_SESSION_BOOT) == 0) {
			return ask.answer(KAOS_LOADER_NO_RIGHTS);
		}
		uint64_t meta = 0;
		Image image;
		const uint64_t tag =
		    g_images.serve(ask.words, kaos_meta(ask.count - ask.caps, 0), meta, image);
		(void)kcall(KAOS_SYS_IPC_REPLY, ask.take_token(), tag, meta);
		return BootImages::close(image);
	}
	case KAOS_LOADER_RELEASE: // a slice has no users to count
		return ask.answer(0);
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
		Ask ask(me.words, r, KAOS_LOADER_BAD_REQUEST);
		take(ask);
	}
}

bool open_images()
{
	const kaos_handle_t memory = service::self().named("bootfs");
	kaos_cap_info i{};
	if (kcall(KAOS_SYS_CAP_INFO, memory, reinterpret_cast<uint64_t>(&i)).status != KAOS_OK) {
		return false;
	}
	const uint64_t at = kcall(KAOS_SYS_VM_MAP, service::self().startup.slot(KAOS_SLOT_DOMAIN),
	                          memory, 0, i.aux0, 0, KAOS_PROT_READ)
	                        .r1;
	return at != 0 && g_images.open(memory, {reinterpret_cast<const uint8_t*>(at), i.aux0 * 4096},
	                                service::self().support);
}

} // namespace

} // namespace kaos::loader

int kaos::service::service_main()
{
	if (self().endpoint == 0) {
		return 1;
	}
	if (!loader::open_images()) {
		return 3;
	}
	for (uint32_t i = 0; i < loader::kReceivers; i++) {
		if (!spawn(loader::receive, i, loader::kPriority, "loader.receiver")) {
			return 2;
		}
	}
	ready();
	wait_for_stop();
	return 0;
}
