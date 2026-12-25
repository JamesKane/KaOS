// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// watch_node(), watch_volume(), stop_watching(), and the thread that reads the notices of all
// sessions and posts them as messages (LLD-06.6 §4.2 to §4.4).
#include "private/monitor.hpp"

#include "../app/message/caps.hpp"

#include <AppDefs.h>
#include <Entry.h>
#include <Looper.h>
#include <Message.h>
#include <MessageQueue.h>
#include <Node.h>
#include <NodeMonitor.h>
#include <OS.h>
#include <algorithm>
#include <kaos/abi/calls.h>
#include <kaos/service/call.hpp>
#include <vector>

using namespace BPrivate::Storage;
using kaos::service::kcall;

namespace BPrivate::Monitor {

namespace {

// A target of this team whose looper has so many messages waiting is behind: its notices are
// left out until it has room, and then it is told once (§4.3).
#if defined(KAOS_STORAGE_FLAW_NO_BOUND)
constexpr int32 kBacklog = INT32_MAX; // the control: a looper that does not read is filled
#else
constexpr int32 kBacklog = 1000;
#endif
constexpr uint64 kMountCookie = 1;
constexpr uint32 kMounts = 0; // no volume has this number: the vfs's ring of mounts
constexpr bigtime_t kRetry = 50'000;

struct Target {
	BMessenger to;
	uint64 cookie = 0;
	bool mounts = false;
	std::vector<uint32> behind; // volumes of which it was not told something
};
struct Watch {
	uint64 cookie = 0;
	uint32 volume = 0, fid = 0, flags = 0;
	uint64 ino = 0;
};
struct Ring { // a session's, or the vfs's
	uint32 volume = 0;
	bool gone = false; // its server has ended: to be opened again
	uint32 epoch = 0;  // which of its bells is watched: an older one's end says nothing
};

struct Hub {
	kaos::service::Lock lock;
	std::vector<Target> targets;
	std::vector<Watch> watches;
	std::vector<Live*> queries;
	std::vector<Ring> rings;
	uint64 next_cookie = 2;
	kaos_handle_t set = 0, signal = 0;
	thread_id thread = -1;
};

Hub& hub()
{
	static auto* const h = new Hub; // never ends: the thread uses it as long as the team lives
	return *h;
}

kaos::fs::NoticePort* port_of(uint32 volume)
{
	if (volume == kMounts) {
		return &names()->mount_notices();
	}
	kaos::fs::Session* const s = session(volume);
	return s != nullptr ? &s->notices() : nullptr;
}

// Cookies in the hub's wait set: 0 the hub's own signal, else a ring's signal or (odd) its bell.
uint64 set_cookie(const Ring& ring, bool bell)
{
	return (uint64{ring.epoch} << 32 | (uint64{ring.volume} + 1)) * 2 + (bell ? 1 : 0);
}

bool valid_utf8(std::string_view text)
{
	for (size_t i = 0; i < text.size();) {
		const auto c = static_cast<unsigned char>(text[i]);
		const size_t more = c < 0x80              ? 0
		                    : (c & 0xE0U) == 0xC0 ? 1
		                    : (c & 0xF0U) == 0xE0 ? 2
		                    : (c & 0xF8U) == 0xF0 ? 3
		                                          : 4;
		if (more == 4 || i + more >= text.size() + (more == 0 ? 1 : 0)) {
			return false;
		}
		uint32 point = more == 0 ? c : c & (0x3FU >> more);
		for (size_t k = 1; k <= more; k++) {
			const auto next = static_cast<unsigned char>(text[i + k]);
			if ((next & 0xC0U) != 0x80) {
				return false;
			}
			point = point << 6 | (next & 0x3FU);
		}
		constexpr uint32 kLeast[4] = {0, 0x80, 0x800, 0x10000};
		if (point < kLeast[more] || point > 0x10FFFF || (point >= 0xD800 && point <= 0xDFFF)) {
			return false;
		}
		i += more + 1;
	}
	return true;
}

// ---- Posting ----

bool has_room(const BMessenger& to)
{
	BLooper* looper = nullptr;
	if (to.IsTargetLocal()) {
		(void)to.Target(&looper);
	}
	return looper == nullptr || looper->MessageQueue()->CountMessages() < kBacklog;
}

// False: the target has no room. A target that is gone takes everything.
bool post(const BMessenger& to, BMessage& message)
{
	return has_room(to) && to.SendMessage(&message, BMessenger(), 0) != B_WOULD_BLOCK;
}

bool post_overflow(const BMessenger& to, uint32 what, uint32 volume)
{
	BMessage m(what);
	(void)m.AddInt32("opcode", B_WATCH_OVERFLOW);
	(void)m.AddInt32("device", int32(volume));
	return post(to, m);
}

bool is_behind(const Target& t, uint32 volume)
{
	return std::find(t.behind.begin(), t.behind.end(), volume) != t.behind.end();
}

// To a watch's target: left out while it is behind for this volume.
void tell(Target& t, uint32 volume, BMessage& message)
{
	if (is_behind(t, volume)) {
		return;
	}
	if (!post(t.to, message)) {
		t.behind.push_back(volume);
	}
}

void tell_overflow(Target& t, uint32 volume)
{
	if (!is_behind(t, volume) && !post_overflow(t.to, B_NODE_MONITOR, volume)) {
		t.behind.push_back(volume);
	}
}

// Those that were behind are told so, once they have room.
void catch_up(Hub& h)
{
	for (Target& t : h.targets) {
		std::erase_if(t.behind,
		              [&t](uint32 volume) { return post_overflow(t.to, B_NODE_MONITOR, volume); });
	}
}

bool anyone_behind(const Hub& h)
{
	return std::any_of(h.targets.begin(), h.targets.end(),
	                   [](const Target& t) { return !t.behind.empty(); });
}

Target* target_of(Hub& h, uint64 cookie)
{
	for (Target& t : h.targets) {
		if (t.cookie == cookie) {
			return &t;
		}
	}
	return nullptr;
}
Target* target_of(Hub& h, const BMessenger& to)
{
	for (Target& t : h.targets) {
		if (t.to == to) {
			return &t;
		}
	}
	return nullptr;
}

// ---- A notice as a message (§4.4) ----

// What a live query found, with what opens it: from the token that the notice has.
void add_ref(BMessage& m, const Live& live, const kaos::fs::Notice& n)
{
	kaos::fs::Session* const s = session(live.volume);
	uint32 number = 0;
	if (s == nullptr || names()->take_number(me(), live.volume, number) != B_OK) {
		return;
	}
	kaos_node_info info{};
	if (s->redeem_token(me(), live.number, n.head.ino, n.head.to, number, 0, &info) != B_OK) {
		names()->give_number(live.volume, number);
		return;
	}
	entry_ref ref(dev_t(live.volume), ino_t(n.head.directory), n.name);
	kaos_handle_t badge = 0;
	if ((info.rights & KAOS_FS_EXPORT) != 0 &&
	    s->export_node(me(), number, info.rights & kRefRights, badge) == B_OK) {
		ref.cap = new (std::nothrow) BPrivate::SharedHandle(badge);
		if (ref.cap == nullptr) {
			BPrivate::close_handle(badge);
		}
	}
	close({live.volume, number});
	(void)m.AddRef("ref", &ref);
}

void fill(BMessage& m, uint32 volume, const kaos::fs::Notice& n)
{
	const kaos_fs_notice& h = n.head;
	(void)m.AddInt32("opcode", h.opcode);
	(void)m.AddInt64("be:txn", int64(h.txn));
	switch (h.opcode) {
	case KAOS_FS_NOTE_CREATED:
	case KAOS_FS_NOTE_REMOVED:
		(void)m.AddInt32("device", int32(volume));
		(void)m.AddInt64("directory", int64(h.directory));
		(void)m.AddInt64("node", int64(h.ino));
		(void)m.AddString("name", n.name);
		break;
	case KAOS_FS_NOTE_MOVED:
		(void)m.AddInt32("device", int32(volume));
		(void)m.AddInt64("from directory", int64(h.directory));
		(void)m.AddInt64("to directory", int64(h.to));
		(void)m.AddInt64("node", int64(h.ino));
		(void)m.AddString("name", n.name);
		break;
	case KAOS_FS_NOTE_STAT:
		(void)m.AddInt32("device", int32(volume));
		(void)m.AddInt64("node", int64(h.ino));
		(void)m.AddInt32("fields", int32(h.fields));
		break;
	case KAOS_FS_NOTE_ATTR:
		(void)m.AddInt32("device", int32(volume));
		(void)m.AddInt64("node", int64(h.ino));
		(void)m.AddString("attr", n.name);
		(void)m.AddInt32("cause", int32(h.fields));
		break;
	case KAOS_FS_NOTE_MOUNTED:
		(void)m.AddInt32("new device", int32(h.to));
		(void)m.AddInt32("device", int32(h.volume));
		(void)m.AddInt64("directory", int64(h.directory));
		(void)m.AddString("name", n.name);
		break;
	case KAOS_FS_NOTE_UNMOUNTED:
		(void)m.AddInt32("device", int32(h.to));
		(void)m.AddBool("lost", h.fields != 0);
		break;
	default: // an overflow, or a query's end
		(void)m.AddInt32("device", int32(volume));
		break;
	}
}

// A watch whose node has lost its last name has ended in the server: its fid goes too.
void forget_removed(Hub& h, uint32 volume, const kaos::fs::Notice& n)
{
	std::erase_if(h.watches, [&](const Watch& w) {
		if (w.volume != volume || w.cookie != n.head.cookie || w.ino != n.head.ino) {
			return false;
		}
		kaos_node_info info{};
		if (stat({w.volume, w.fid}, info) == B_OK && info.links != 0) {
			return false;
		}
		close({w.volume, w.fid});
		return true;
	});
}

void dispatch(Hub& h, uint32 volume, const kaos::fs::Notice& n)
{
	const kaos_fs_notice& head = n.head;
	if (head.kind == KAOS_FS_NOTE_VOLUMES) {
		if (head.opcode == KAOS_FS_NOTE_OVERFLOW) {
			return; // of the mounts: who watches them looks at the volumes again anyway
		}
		BMessage m(B_NODE_MONITOR);
		fill(m, volume, n);
		for (Target& t : h.targets) {
			if (t.mounts) {
				tell(t, kMounts, m);
			}
		}
		return;
	}
	if (head.kind == KAOS_FS_NOTE_QUERY) {
		for (Live* live : h.queries) {
			if (live->cookie != head.cookie || live->volume != volume) {
				continue;
			}
			const std::pair<uint64, std::string> key(head.directory, n.name);
			if (head.opcode == KAOS_FS_NOTE_CREATED && live->reading &&
			    !live->given.insert(key).second) {
				return; // the answer had it already
			}
			if (head.opcode == KAOS_FS_NOTE_REMOVED) {
				live->given.erase(key);
			}
			BMessage m(B_QUERY_UPDATE);
			fill(m, volume, n);
			if (head.opcode == KAOS_FS_NOTE_CREATED) {
				add_ref(m, *live, n);
			}
			(void)post(live->target, m); // a query's target that is full asks again some day
			return;
		}
		return;
	}
	if (head.opcode == KAOS_FS_NOTE_OVERFLOW) {
		// The ring was full: every target of this volume.
		for (Target& t : h.targets) {
			const bool here = std::any_of(h.watches.begin(), h.watches.end(), [&](const Watch& w) {
				return w.cookie == t.cookie && w.volume == volume;
			});
			if (here) {
				tell_overflow(t, volume);
			}
		}
		for (Live* live : h.queries) {
			if (live->volume == volume) {
				(void)post_overflow(live->target, B_QUERY_UPDATE, volume);
			}
		}
		return;
	}
	Target* const t = target_of(h, head.cookie);
	if (t == nullptr) {
		return; // stopped meanwhile
	}
	BMessage m(B_NODE_MONITOR);
	fill(m, volume, n);
	tell(*t, volume, m);
	if (head.opcode == KAOS_FS_NOTE_REMOVED) {
		forget_removed(h, volume, n);
	}
}

// ---- The thread ----

void watch_bell(Hub& h, Ring& ring)
{
	ring.epoch++;
	if (kaos::fs::NoticePort* const p = port_of(ring.volume); p != nullptr && p->is_open()) {
		(void)kcall(KAOS_SYS_WAITSET_WATCH, h.set, p->bell(), KAOS_WS_PEER_GONE,
		            set_cookie(ring, true));
	}
}

// After the server was started again (§4.3): the ring anew, the watches again, and then every
// target of the volume is told that it may have missed something. False: not yet.
bool again(Hub& h, Ring& ring)
{
	const uint32 volume = ring.volume;
	if (volume == kMounts) {
		if (names()->watch_mounts(me(), kMountCookie) != B_OK) {
			return false;
		}
	} else {
		kaos::fs::Session* const s = session(volume);
		if (s == nullptr || s->open_notices(me()) != B_OK) {
			return false;
		}
#if !defined(KAOS_STORAGE_FLAW_NO_REWATCH) // the control: the new server is told of no watch
		for (const Watch& w : h.watches) {
			if (w.volume == volume) {
				(void)s->watch(me(), w.fid, w.flags, w.cookie); // a node that is gone has none
			}
		}
#endif
	}
	ring.gone = false;
	watch_bell(h, ring);
	kaos::fs::Notice overflow;
	overflow.head.opcode = KAOS_FS_NOTE_OVERFLOW;
	overflow.head.kind = volume == kMounts ? KAOS_FS_NOTE_VOLUMES : KAOS_FS_NOTE_MONITOR;
	dispatch(h, volume, overflow);
	return true;
}

void drain(Hub& h, Ring& ring)
{
	kaos::fs::NoticePort* const p = port_of(ring.volume);
	if (p == nullptr || ring.gone) {
		return;
	}
	kaos::fs::Notice n;
	for (;;) {
		const auto got = p->next(n);
		if (got == kaos::fs::NoticeReader::None) {
			return;
		}
		if (got == kaos::fs::NoticeReader::Broken || !valid_utf8(n.text())) {
			ring.gone = true; // nonsense in it: as after a crash (§4.2)
			return;
		}
		dispatch(h, ring.volume, n);
	}
}

int32 run(void*)
{
	Hub& h = hub();
	for (;;) {
		bool sleep = true, retry = false;
		{
			const kaos::service::Hold hold(h.lock);
			for (size_t i = 0; i < h.rings.size(); i++) { // by index: none is added meanwhile
				drain(h, h.rings[i]);
				if (h.rings[i].gone && !again(h, h.rings[i])) {
					retry = true;
				}
			}
			catch_up(h);
			retry = retry || anyone_behind(h);
			for (const Ring& ring : h.rings) {
				kaos::fs::NoticePort* const p = port_of(ring.volume);
				if (p == nullptr || ring.gone) {
					continue;
				}
				// A bell that rang since the last look, or a notice that is there.
				const bool rang =
				    kcall(KAOS_SYS_SIGNAL_WAIT, p->signal(), 1, 1 /* no wait */).status == KAOS_OK;
				if (!p->prepare_wait() || rang) {
					sleep = false;
				}
				(void)kcall(KAOS_SYS_WAITSET_WATCH, h.set, p->signal(), 1, set_cookie(ring, false));
			}
			(void)kcall(KAOS_SYS_WAITSET_WATCH, h.set, h.signal, 1, 0);
			if (kcall(KAOS_SYS_SIGNAL_WAIT, h.signal, 1, 1 /* no wait */).status == KAOS_OK) {
				sleep = false; // a ring was added
			}
		}
		kaos_wait_event events[8]{};
		uint64 count = 0;
		if (sleep) {
			const uint64 until =
			    retry ? kaos::service::now(*me().support) + uint64{kRetry} * 1000 : 0;
			const kaos_sysret r =
			    kcall(KAOS_SYS_WAITSET_WAIT, h.set, reinterpret_cast<uint64>(events), 8, until);
			count = r.status == KAOS_OK ? r.r1 : 0;
		}
		const kaos::service::Hold hold(h.lock);
		for (Ring& ring : h.rings) {
			if (kaos::fs::NoticePort* const p = port_of(ring.volume); p != nullptr) {
				p->end_wait();
			}
			for (uint64 i = 0; i < count; i++) {
				if (events[i].cookie == set_cookie(ring, true)) {
					ring.gone = true; // the server's ringer has gone with it
				}
			}
		}
	}
}

// With the hub's lock. The thread, at the first ring.
status_t begin(Hub& h)
{
	if (h.thread >= 0) {
		return B_OK;
	}
	if (names() == nullptr) {
		return B_NO_INIT;
	}
	h.signal = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	h.set = kcall(KAOS_SYS_WAITSET_CREATE).r1;
	if (h.signal == 0 || h.set == 0) {
		return B_NO_MEMORY;
	}
	h.thread = spawn_thread(run, "notices", B_DISPLAY_PRIORITY, nullptr);
	if (h.thread < 0) {
		return B_NO_MORE_THREADS;
	}
	return resume_thread(h.thread);
}

// With the hub's lock.
status_t ring_locked(Hub& h, uint32 volume)
{
	if (const status_t s = begin(h); s != B_OK) {
		return s;
	}
	for (const Ring& ring : h.rings) {
		if (ring.volume == volume) {
			return B_OK;
		}
	}
	if (volume == kMounts) {
		if (const status_t s = names()->watch_mounts(me(), kMountCookie); s != B_OK) {
			return s;
		}
	} else {
		kaos::fs::Session* const s = session(volume);
		if (s == nullptr) {
			return B_BAD_VALUE;
		}
		if (const status_t opened = s->open_notices(me()); opened != B_OK) {
			return opened;
		}
	}
	h.rings.push_back({.volume = volume, .gone = false, .epoch = 0});
	watch_bell(h, h.rings.back());
	(void)kcall(KAOS_SYS_SIGNAL_RAISE, h.signal, 1); // the thread waits for this one too now
	return B_OK;
}

Target& target_for(Hub& h, const BMessenger& to)
{
	if (Target* const t = target_of(h, to); t != nullptr) {
		return *t;
	}
	Target made;
	made.to = to;
	made.cookie = h.next_cookie++;
	h.targets.push_back(std::move(made));
	return h.targets.back();
}

void drop_if_idle(Hub& h, uint64 cookie)
{
	std::erase_if(h.targets, [&](const Target& t) {
		return t.cookie == cookie && !t.mounts &&
		       std::none_of(h.watches.begin(), h.watches.end(),
		                    [&](const Watch& w) { return w.cookie == cookie; });
	});
}

} // namespace

namespace {

// The numbers of a node grant nothing; but this program may have it open, with the right to watch
// it, only not with the right to hand it on.
status_t open_already(uint32 volume, uint64 ino, Fid& out, kaos_node_info& info)
{
	for (uint32 n = names()->next_number(volume, 0); n != 0; n = names()->next_number(volume, n)) {
		if (stat({volume, n}, info) != B_OK || info.ino != ino ||
		    (info.rights & KAOS_FS_WATCH) == 0 || dup({volume, n}, out) != B_OK) {
			continue;
		}
		// Another thread may have closed it, and the number may be another node's by now.
		if (stat(out, info) == B_OK && info.ino == ino) {
			return B_OK;
		}
		close(out);
	}
	return B_NOT_ALLOWED;
}

} // namespace

status_t ring_for(uint32 volume)
{
	Hub& h = hub();
	const kaos::service::Hold hold(h.lock);
	return ring_locked(h, volume);
}

status_t watch(const node_ref& node, uint32 flags, const BMessenger& target)
{
	Hub& h = hub();
	const auto volume = uint32(node.device);
	const kaos::service::Hold hold(h.lock);
	if (const status_t s = ring_locked(h, volume); s != B_OK) {
		return s;
	}
	// The node, open for as long as it is watched: after the server was started again the
	// watch is made anew with it.
	Fid fid;
	kaos_node_info info{};
	const status_t opened = node.cap != nullptr
	                            ? redeem(node.cap->handle(), volume, false, fid, &info)
	                            : open_already(volume, uint64(node.node), fid, info);
	if (opened != B_OK) {
		return opened;
	}
	const uint64 cookie = target_for(h, target).cookie;
	Watch* known = nullptr;
	for (Watch& w : h.watches) {
		if (w.cookie == cookie && w.volume == volume && w.ino == info.ino) {
			known = &w;
		}
	}
	const uint32 number = known != nullptr ? known->fid : fid.number;
	const status_t s = session(volume)->watch(me(), number, flags, cookie);
	if (known != nullptr || s != B_OK) {
		close(fid);
	}
	if (s != B_OK) {
		drop_if_idle(h, cookie);
		return s;
	}
	if (known != nullptr) {
		known->flags = flags;
	} else {
		h.watches.push_back({.cookie = cookie,
		                     .volume = volume,
		                     .fid = fid.number,
		                     .flags = flags,
		                     .ino = info.ino});
	}
	return B_OK;
}

status_t stop_one(const node_ref& node, const BMessenger& target)
{
	Hub& h = hub();
	const kaos::service::Hold hold(h.lock);
	Target* const t = target_of(h, target);
	if (t == nullptr) {
		return B_BAD_VALUE;
	}
	const uint64 cookie = t->cookie;
	const size_t ended = std::erase_if(h.watches, [&](const Watch& w) {
		if (w.cookie != cookie || w.volume != uint32(node.device) || w.ino != uint64(node.node)) {
			return false;
		}
		uint64 count = 0;
		(void)session(w.volume)->unwatch(me(), cookie, w.ino, count);
		close({w.volume, w.fid});
		return true;
	});
	drop_if_idle(h, cookie);
	return ended != 0 ? B_OK : B_BAD_VALUE;
}

status_t watch_mounts(dev_t, const BMessenger& target)
{
	Hub& h = hub();
	const kaos::service::Hold hold(h.lock);
	if (const status_t s = ring_locked(h, kMounts); s != B_OK) {
		return s;
	}
	target_for(h, target).mounts = true;
	return B_OK;
}

status_t stop(const BMessenger& target)
{
	Hub& h = hub();
	const kaos::service::Hold hold(h.lock);
	Target* const t = target_of(h, target);
	if (t == nullptr) {
		return B_BAD_VALUE;
	}
	const uint64 cookie = t->cookie;
#if defined(KAOS_STORAGE_FLAW_STOP_LATE)
	return B_OK; // the control: the watches and the target stay
#endif
	std::erase_if(h.watches, [&](const Watch& w) {
		if (w.cookie != cookie) {
			return false;
		}
		uint64 count = 0;
		(void)session(w.volume)->unwatch(me(), cookie, 0, count);
		close({w.volume, w.fid});
		return true;
	});
	// The table has it no more: the thread, which posts under this lock, sends it nothing now.
	std::erase_if(h.targets, [&](const Target& one) { return one.cookie == cookie; });
	return B_OK;
}

Held::Held()
{
	hub().lock.acquire();
}
Held::~Held()
{
	hub().lock.release();
}
uint64 Held::new_cookie()
{
	return hub().next_cookie++;
}
void Held::add(Live* live)
{
	hub().queries.push_back(live);
}

void remove(Live* live)
{
	Hub& h = hub();
	const kaos::service::Hold hold(h.lock);
	std::erase(h.queries, live);
}

bool first_time(Live* live, uint64 directory, const char* name)
{
	Hub& h = hub();
	const kaos::service::Hold hold(h.lock);
	return !live->reading || live->given.insert({directory, name}).second;
}

void end_of_answer(Live* live)
{
	Hub& h = hub();
	const kaos::service::Hold hold(h.lock);
	live->reading = false;
	live->given.clear();
}

} // namespace BPrivate::Monitor

status_t watch_node(const node_ref* node, uint32 flags,
                    BMessenger target) // NOLINT(performance-unnecessary-value-param): as in BeOS
{
	constexpr uint32 kNode = B_WATCH_ALL | B_WATCH_INTERIM_STAT | B_WATCH_CHILDREN;
	if (!target.IsValid() || (flags & ~(kNode | B_WATCH_MOUNT)) != 0) {
		return B_BAD_VALUE;
	}
	if (flags == B_STOP_WATCHING) {
		return node != nullptr ? BPrivate::Monitor::stop_one(*node, target) : B_BAD_VALUE;
	}
	if ((flags & B_WATCH_MOUNT) != 0) {
		if (const status_t s = BPrivate::Monitor::watch_mounts(-1, target); s != B_OK) {
			return s;
		}
	}
	if ((flags & kNode) == 0) {
		return B_OK;
	}
	return node != nullptr ? BPrivate::Monitor::watch(*node, flags & kNode, target) : B_BAD_VALUE;
}

status_t watch_node(const node_ref* node, uint32 flags, const BHandler* handler,
                    const BLooper* looper)
{
	return watch_node(node, flags, BMessenger(handler, looper));
}

status_t watch_volume(dev_t volume, uint32 flags,
                      BMessenger target) // NOLINT(performance-unnecessary-value-param): as in BeOS
{
	if (!target.IsValid() || flags != B_WATCH_MOUNT) {
		return B_BAD_VALUE;
	}
	return BPrivate::Monitor::watch_mounts(volume, target);
}

status_t stop_watching(BMessenger target) // NOLINT(performance-unnecessary-value-param): as in BeOS
{
	return target.IsValid() ? BPrivate::Monitor::stop(target) : B_BAD_VALUE;
}

status_t stop_watching(const BHandler* handler, const BLooper* looper)
{
	return stop_watching(BMessenger(handler, looper));
}
