// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The loader service (LLD-03.3). Files of the boot image are slices of it: they are answered at
// once and nothing is kept. Files of volumes go to a thread of their volume, and into the cache.
#include "cache.hpp"
#include "volumes.hpp"

#include <algorithm>
#include <kaos/loader/boot.hpp>
#include <kaos/service/ask.hpp>
#include <kaos/service/lock.hpp>
#include <kaos/service/service.hpp>

namespace kaos::loader {

namespace {

using service::Ask;
using service::Hold;
using service::kcall;

constexpr uint32_t kReceivers = 2;
constexpr uint8_t kPriority = 100;       // LLD-03.6 §4.3
constexpr uint32_t kSessionsMax = 16384; // a badge each, which this team pays for
constexpr uint64_t kIdleLeast = uint64_t{4} << 20;

constinit BootImages g_images;
constinit service::Lock g_lock; // of the cache, and of the volumes' queues
Cache* g_cache;
Volumes* g_volumes;
constinit uint64_t g_last = 0;

// A service's badge from `init` is a session without anybody having opened one. Under the lock.
Cache::Session* session(uint64_t badge)
{
	Cache::Session* const s = g_cache->find(badge);
	return s == nullptr && (badge & KAOS_BADGE_INIT) != 0
	           ? &g_cache->open(badge, KAOS_LOAD_SESSION_BOOT, 0, 0)
			   : s;
}
uint32_t flags_of(uint64_t badge) // 0 too for one that is gone
{
	const Hold hold(g_lock);
	const Cache::Session* const s = session(badge);
	return s != nullptr ? s->flags : 0;
}

void bury_dead()
{
	std::vector<kaos_handle_t> dead;
	{
		const Hold hold(g_lock);
		dead = g_cache->take_dead();
	}
	for (kaos_handle_t& h : dead) {
		service::close(h);
	}
}

void open(Ask& ask)
{
	const uint64_t flags = ask.words[0], team = ask.words[1], exe = ask.words[2];
	if (ask.count != 3 || ask.caps != 0 || (exe > g_images.files().count() && exe < kFirstId)) {
		return ask.answer(KAOS_LOADER_BAD_REQUEST);
	}
	uint64_t value = 0;
	uint32_t error = 0;
	{
		const Hold hold(g_lock);
		const Cache::Session* const from = session(ask.badge);
		if (from == nullptr || (flags & ~uint64_t{from->flags}) != 0) {
			return ask.answer(KAOS_LOADER_NO_RIGHTS);
		}
		Entry* const image = exe >= kFirstId ? g_cache->used_by(ask.badge, exe) : nullptr;
		if (exe >= kFirstId && image == nullptr) {
			return ask.answer(KAOS_LOADER_BAD_REQUEST); // it must be using it itself
		}
		if (g_cache->sessions() >= kSessionsMax) {
			return ask.answer(KAOS_LOADER_LIMIT);
		}
		const uint64_t family =
		    (ask.badge & KAOS_BADGE_INIT) != 0 ? 0 : g_cache->family_of(ask.badge);
		value = ++g_last;
		(void)g_cache->open(value, static_cast<uint32_t>(flags), team, family);
#if !defined(KAOS_LOADER_FLAW_EXE_UNUSED)
		if (image != nullptr && !g_cache->use(value, *image)) {
			error = KAOS_LOADER_LIMIT;
			g_cache->gone(value);
		}
#endif
	}
	if (error != 0) {
		return ask.answer(error);
	}
	const kaos_sysret r = kcall(KAOS_SYS_BADGE_MINT, service::self().endpoint, value);
	if (r.status != KAOS_OK) {
		const Hold hold(g_lock);
		g_cache->gone(value);
		return ask.answer(KAOS_LOADER_NO_MEMORY);
	}
	ask.give(0, r.r1, 0); // if it does not arrive, BADGE_GONE comes
}

void take(Ask& ask)
{
	if (ask.kernel) {
		if (ask.tag == KAOS_KMSG_BADGE_GONE) {
			{
				const Hold hold(g_lock);
				g_cache->gone(ask.badge);
			}
			bury_dead();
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
		(void)flags_of(ask.badge); // a service has its session from now on
		return g_volumes->load(ask);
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
	case KAOS_LOADER_RELEASE: // a slice of the boot image has no users to count
		if (ask.count != 0) {
			{
				const Hold hold(g_lock);
				g_cache->release(ask.badge, ask.words[0]);
			}
			bury_dead();
		}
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
	// For good, as the threads are. Up to a sixteenth of the memory is for images nobody uses now.
	const uint64_t frames = __atomic_load_n(&self().support->frames_total, __ATOMIC_RELAXED);
	loader::g_cache = new loader::Cache({.idle = std::max(frames / 16 * 4096, loader::kIdleLeast)});
	loader::g_volumes = new loader::Volumes(loader::g_lock, *loader::g_cache, loader::g_images);
	for (uint32_t i = 0; i < loader::kReceivers; i++) {
		if (!spawn(loader::receive, i, loader::kPriority, "loader.receiver")) {
			return 2;
		}
	}
	ready();
	wait_for_stop();
	return 0;
}
