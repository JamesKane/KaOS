// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The threads that call drivers and start them (LLD-05.1 §4.5 to §4.7, §7).
#include "manager.hpp"

#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>
#include <stdlib.h>
#include <string.h>

namespace kaos::devices {

namespace {

constexpr kstd::StrView kLoader = "application/x-vnd.kaos-loader";

Manager* g_self = nullptr;

// §4.5 step 1: regulators first, then domains, pins, clocks, resets and the rest.
uint32_t group_of(uint8_t kind)
{
	return kind >= KAOS_INPUT_REGULATOR && kind <= KAOS_INPUT_RESET ? kind : 9;
}
bool is_gone(uint64_t status)
{
	return status == KAOS_REVOKED || status == KAOS_CANCELED || status == KAOS_BAD_HANDLE;
}

} // namespace

void Manager::wake_workers()
{
	__atomic_fetch_add(&work_, 1, __ATOMIC_RELEASE);
	(void)kcall(KAOS_SYS_ADDR_WAKE, reinterpret_cast<uint64_t>(&work_), 0);
}
void Manager::ask_for(uint32_t part, Job job)
{
	drivers_[part].job = job;
	drivers_[part].asked = ++queue_;
	wake_workers();
}

void Manager::worker(uint64_t i)
{
	g_self->work(static_cast<uint32_t>(i));
}
void Manager::prober(uint64_t)
{
	g_self->probe();
}

void Manager::work(uint32_t i)
{
	Calling& c = calling_[i];
	for (;;) {
		const uint32_t seen = __atomic_load_n(&work_, __ATOMIC_ACQUIRE);
		uint32_t part = kNone;
		Job job = Job::None;
		{
			const Hold hold(lock_);
			for (uint32_t p = 0; p <= graph_.parts(); p++) {
				const Driver& d = drivers_[p];
				part = d.job != Job::None && !d.working &&
				               (part == kNone || d.asked < drivers_[part].asked)
				           ? p
				           : part;
			}
			if (part != kNone) {
				job = drivers_[part].job;
				drivers_[part].job = Job::None;
				drivers_[part].working = true;
			}
		}
		if (part == kNone) {
			(void)kcall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<uint64_t>(&work_), seen);
			continue;
		}
		switch (job) {
		case Job::Start:
			start(part, c);
			break;
		case Job::Adopt:
			adopt(part, c);
			break;
		case Job::Time:
			read_time(part, c);
			break;
		default:
			power(c);
			break;
		}
		{
			const Hold hold(lock_);
			drivers_[part].working = false;
			if (drivers_[part].job != Job::None) {
				wake_workers();
			}
		}
		(void)kcall(KAOS_SYS_SIGNAL_RAISE, posted_, 1); // the main thread looks at the states
	}
}

// A call to a driver, whose words are in this thread's page. The main thread sees how long it
// takes.
kaos_sysret Manager::call(uint32_t part, uint64_t tag, uint32_t words, Calling& c, uint64_t until,
                          bool exempt)
{
	kaos_handle_t badge = 0;
	{
		const Hold hold(lock_);
		badge = drivers_[part].badge;
		c.part = part;
		c.since = now();
		c.number = ++calls_;
		c.tries = 0;
		c.exempt = exempt;
	}
	(void)kcall(KAOS_SYS_SIGNAL_RAISE, posted_, 1);
	const kaos_sysret r =
	    kaos_syscall_short(KAOS_SYS_IPC_CALL, badge, tag, kaos_meta(words, 0), until, 0);
	const Hold hold(lock_);
	c.since = 0;
	c.part = kNone;
	return r;
}

// ---- Feeds ----

Manager::End Manager::feed(uint32_t part, uint32_t f, bool adopt, Calling& c)
{
	const Part& p = graph_.part(part);
	const uint32_t from = p.providers[f];
	const kaos_device_feed& feed = p.feeds[f];
	uint64_t* const words = service::me().words;
	for (uint32_t sent = 0; sent < feed.inputs;) {
		{
			const Hold hold(lock_);
			const State s = graph_.part(from).state;
			if (adopt ? s != State::Adopting : s != State::Running || stopping_ != 0) {
				return End::Back;
			}
		}
		const uint32_t left = feed.inputs - sent,
		               n = left < KAOS_FEED_ITEMS ? left : KAOS_FEED_ITEMS;
		words[0] = p.first_feed + f + 1;
		words[1] =
		    (adopt ? uint32_t{KAOS_FEED_ADOPT} : 0) | (n < left ? uint32_t{KAOS_FEED_MORE} : 0);
		for (uint32_t i = 0; i < n; i++) {
			const kaos_device_input& in = p.inputs[feed.first_input + sent + i];
			words[2 + 2 * i] = in.cells[0] | uint64_t{in.kind} << KAOS_ITEM_KIND_SHIFT |
			                   uint64_t{in.instance} << KAOS_ITEM_INSTANCE_SHIFT |
			                   uint64_t{in.cell_count} << KAOS_ITEM_CELLS_SHIFT;
			words[3 + 2 * i] = in.cells[1] | uint64_t{in.cells[2]} << 32;
		}
		const kaos_sysret r = call(from, KAOS_PROVIDER_FEED, 2 + 2 * n, c);
		if (r.status != KAOS_OK) {
			return End::Back; // the provider ended: its own trouble
		}
		if (r.r1 == KAOS_DEV_NOT_READY) { // one further down starts again
			service::sleep_until(now() + kAskAgain);
			continue;
		}
		if (r.r1 != KAOS_DEV_DONE) {
			const Hold hold(lock_);
			drivers_[part].detail = static_cast<uint32_t>(r.r1);
			return End::Refused;
		}
		sent += n;
	}
	const Hold hold(lock_);
	drivers_[part].fed |= uint32_t{1} << f;
	return End::Done;
}

Manager::End Manager::feeds(uint32_t part, Calling& c)
{
	const Part& p = graph_.part(part);
	for (uint32_t group = 1; group <= 9; group++) {
		for (uint32_t f = 0; f < p.feeds.size(); f++) {
			uint32_t first = 9;
			for (uint32_t i = 0; i < p.feeds[f].inputs; i++) {
				const uint32_t g = group_of(p.inputs[p.feeds[f].first_input + i].kind);
				first = g < first ? g : first;
			}
#ifdef KAOS_DEVICES_FLAW_NO_FEED
			if (drivers_[part].start_number != 0) {
				continue; // it was on once
			}
#endif
			if (first != group) {
				continue;
			}
			if (const End e = feed(part, f, false, c); e != End::Done) {
				return e;
			}
		}
	}
	return End::Done;
}

// §4.7: a provider that started again learns who uses it, and touches nothing.
void Manager::adopt(uint32_t part, [[maybe_unused]] Calling& c)
{
#ifndef KAOS_DEVICES_FLAW_NO_ADOPT
	for (uint32_t i = 0; i < graph_.parts(); i++) {
		const Part& p = graph_.part(i);
		for (uint32_t f = 0; f < p.feeds.size(); f++) {
			bool on = false;
			{
				const Hold hold(lock_);
				on = (drivers_[i].fed >> f & 1) != 0;
			}
			if (p.providers[f] == part && on && feed(i, f, true, c) == End::Back) {
				return; // it ended again
			}
		}
	}
#endif
	const Hold hold(lock_);
	if (graph_.part(part).state == State::Adopting) {
		graph_.set(part, State::Running);
	}
}

// ---- A driver's start (§4.5) ------------------------------------------------------------------

Manager::End Manager::claim(uint32_t part, kaos_handle_t& lease)
{
	const Part& p = graph_.part(part);
	Driver& d = drivers_[part];
	const uint64_t flags = (table_.driver(p.driver).flags & KAOS_DRIVER_DMA) != 0
	                           ? uint64_t{KAOS_LEASE_DIVIDE_PASS_DMA_DIRECT}
	                           : 0;
	// A manager before this one may have been here: its leases take a moment to end.
	for (const uint64_t until = now() + 2 * kSecond;;) {
		kaos_sysret r{};
		if (d.claim == 0) {
			r = kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_PART_OFFER, root_,
			          reinterpret_cast<uint64_t>(&p.spec), 0, 0, flags);
			d.claim = r.r1;
		}
		if (d.claim != 0) {
			r = kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_PART_CLAIM, d.claim);
			if (r.status == KAOS_OK) {
				lease = r.r1;
				return End::Done;
			}
		}
		if ((r.status != KAOS_BUSY && r.status != KAOS_CONFLICT) || now() >= until) {
			const Hold hold(lock_);
			d.detail = static_cast<uint32_t>(r.status);
			return End::Refused;
		}
		service::sleep_until(now() + 20 * kMs);
	}
}

kaos_handle_t Manager::device_block(uint32_t part, uint32_t start_number)
{
	constexpr uint64_t kPages = 4;
	const kaos_handle_t domain = service::self().startup.slot(KAOS_SLOT_DOMAIN);
	kaos_handle_t m = kcall(KAOS_SYS_MEM_CREATE, kPages, KAOS_MEM_EAGER).r1;
	const uint64_t at =
	    kcall(KAOS_SYS_VM_MAP, domain, m, 0, kPages, 0, uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)
	        .r1;
	const size_t size = at != 0 ? graph_.block(part, start_number,
	                                           {reinterpret_cast<std::byte*>(at), kPages * 4096})
	                            : 0;
	if (at != 0) {
		(void)kcall(KAOS_SYS_VM_UNMAP, domain, at, kPages);
	}
	if (size == 0 || kcall(KAOS_SYS_MEM, KAOS_MEM_OP_SEAL, m).status != KAOS_OK) {
		service::close(m);
	}
	return m;
}

// The image. A loader that has started again has other badges: `init` gives one.
uint32_t Manager::load(launch::Request& r, launch::Prepared& exe, uint32_t& detail)
{
	const Caller me = service::me();
	for (uint32_t tries = 0;; tries++) {
		{
			const Hold hold(lock_);
			r.loader.badge = loader_;
		}
		loader::ErrorDetail why;
		const uint32_t e = launch::Launcher::prepare(r, me, exe, why);
		detail = e;
		if (e != KAOS_LOADER_IO || !is_gone(why.word[0]) || tries == 50) {
			return e;
		}
		me.words[0] = kLoader.size();
		me.words[(kLoader.size() + 7) / 8] = 0;
		memcpy(&me.words[1], kLoader.data(), kLoader.size());
		const kaos_sysret l = kaos_syscall_short(
		    KAOS_SYS_IPC_CALL, service::self().init, KAOS_INIT_LOOKUP,
		    kaos_meta(1 + static_cast<uint32_t>((kLoader.size() + 7) / 8), 0), 0, 0);
		if (l.status == KAOS_OK && l.r1 == KAOS_INIT_DONE && kaos_meta_recv_caps(l.r2) == 1) {
			const Hold hold(lock_);
			loader_ = me.words[kaos_meta_words(l.r2) - 1]; // the old one may be in use
		} else {
			service::sleep_until(now() + kAskAgain);
		}
	}
}

Manager::End Manager::launch_driver(uint32_t part, kaos_handle_t lease)
{
	const Part& p = graph_.part(part);
	const kaos_driver_record& driver = table_.driver(p.driver);
	Driver& d = drivers_[part];
	const service::Self& self = service::self();
	const kstd::StrView name = table_.name(p.driver);

	service::TextOf<200> path;
	service::TextOf<64> plain, signature;
	path << "/" << table_.image(p.driver);
	path.put(0);
	plain << name;
	plain.put(0);
	signature << "application/x-vnd.kaos-" << name;
	signature.put(0);
	const char* const argv[] = {path.data()};
	launch::Request r;
	r.boot_name = table_.image(p.driver);
	r.path = path.data();
	r.name = plain.data();
	r.signature = signature.data();
	r.argv = argv;
	r.argc = 1;
	r.flags = KAOS_STARTUP_BOOT;
	// And FIXED_HIGH, once the kernel has it (D-124).
	r.authorities = (driver.flags & KAOS_DRIVER_REALTIME) != 0 ? uint32_t{KAOS_AUTH_REALTIME} : 0;
	r.syslog.badge = self.startup.slot(KAOS_SLOT_SYSLOG);
	r.debug.badge = self.startup.slot(KAOS_SLOT_DEBUG);
	r.sched = sched_;

	launch::Prepared exe;
	uint32_t detail = 0;
	if (load(r, exe, detail) != 0) {
		const Hold hold(lock_);
		d.detail = detail;
		d.why = KAOS_WHY_IMAGE;
		return End::Refused;
	}

	uint32_t start_number = 0;
	kaos_handle_t control = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	{
		const Hold hold(lock_);
		if (stopping_ != 0) {
			service::close(control);
			return End::Back;
		}
		start_number = ++d.start_number;
		d.control = control;
		d.detail = 0;
		graph_.set(part, State::Starting);
	}
	kaos_handle_t block = device_block(part, start_number);
	kaos_handle_t badge =
	    kcall(KAOS_SYS_BADGE_MINT, self.endpoint,
		      uint64_t{KAOS_DEVICES_BADGE_DRIVER} << 56 | uint64_t{part} << 32 | start_number)
	        .r1;
	kaos_handle_t watched =
	    lease != 0 ? kcall(KAOS_SYS_CAP_COPY, lease, KAOS_RIGHT_INSPECT, 0).r1 : 0;
	launch::Grant grants[8];
	const auto grant = [&](const char* what, kaos_handle_t h, uint32_t rights, uint8_t kind) {
		if (h != 0) {
			grants[r.grant_count++] = {what, h, rights, kind};
		}
	};
	const uint32_t direct =
	    (driver.flags & KAOS_DRIVER_DMA) != 0 ? uint32_t{KAOS_RIGHT_DMA_DIRECT} : 0;
	grant("device", block, uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_INSPECT, KAOS_KIND_MEMORY);
	grant("devicetree", devicetree_, uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_INSPECT,
	      KAOS_KIND_MEMORY);
	grant("platform", platform_, uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_INSPECT,
	      KAOS_KIND_MEMORY);
	grant("lease", lease, uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_INSPECT | direct,
	      KAOS_KIND_LEASE);
	grant("control", control, KAOS_RIGHT_WAIT, KAOS_KIND_SIGNAL);
	grant("manager", badge, KAOS_RIGHT_CALL, KAOS_KIND_BADGE);
	if (part == console_) {
		grant("log-ring", log_ring_, uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_INSPECT,
		      KAOS_KIND_MEMORY);
	}
	r.grants = grants;

	launch::Team team;
	uint64_t status = block == 0 || badge == 0 || control == 0 || (lease != 0 && watched == 0)
	                      ? uint64_t{KAOS_NO_MEMORY}
	                      : launcher_.start(r, service::me(), exe, team);
	service::close(block);
	service::close(badge);
	const Hold hold(lock_);
	d.team = team;
	d.lease = watched;
	if (status == KAOS_OK) {
		const uint64_t seconds = driver.attach_seconds;
		if (graph_.part(part).state == State::Starting) { // it may be further already
			d.attach_by = now() + (seconds != 0 ? seconds * kSecond : kAttachDefault);
		}
		status =
		    kcall(KAOS_SYS_WAITSET_WATCH, set_, team.domain, KAOS_WS_ENDED, cookie(kEnded, part))
		        .status;
		if (status == KAOS_OK) {
			return End::Done;
		}
		(void)kcall(KAOS_SYS_DOMAIN_KILL, team.domain, static_cast<uint64_t>(int64_t{-9}));
		launch::Launcher::close(d.team);
		d.team = {};
	}
	service::close(d.control);
	d.control = 0;
	if (d.lease != 0) {
		watch(d.lease, KAOS_WS_CLEAR, kLease, part); // when the caller has closed its handle
	}
	d.detail = static_cast<uint32_t>(status);
	return End::Refused;
}

void Manager::start(uint32_t part, Calling& c)
{
	const End fed = feeds(part, c);
	uint8_t why = KAOS_WHY_FEED;
	End e = fed;
	kaos_handle_t lease = 0;
	if (e == End::Done && graph_.part(part).leases()) {
		e = claim(part, lease);
		why = KAOS_WHY_KERNEL;
		if (e == End::Refused) { // the tree is wrong: another try would not help
			const Hold hold(lock_);
			return fail(part, why, drivers_[part].detail);
		}
	}
	if (e == End::Done) {
		e = launch_driver(part, lease);
		why = KAOS_WHY_KERNEL;
	}
	service::close(lease);
	const Hold hold(lock_);
	Driver& d = drivers_[part];
	if (e == End::Back) {
		graph_.set(part, State::Waiting);
	} else if (e == End::Refused && d.why != 0) {
		fail(part, d.why, d.detail);
	} else if (e == End::Refused) {
		count_end(part, why, d.detail);
	}
}

// ---- The time, and the end of it ----------------------------------------------------------------

void Manager::read_time(uint32_t part, Calling& c)
{
	uint64_t* const words = service::me().words;
	words[0] = words[1] = 0;
	const kaos_sysret r = call(part, KAOS_PROVIDER_TIME, 2, c);
	if (r.status == KAOS_OK && r.r1 == KAOS_DEV_DONE && clock_ != 0) {
		(void)kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_TRAP_CALL, clock_, KAOS_TRAP_FN_CLOCK_SET,
		            words[0], 0);
	}
}

// §4.10 step 3, in the order of the table.
void Manager::power(Calling& c)
{
	const bool off = (stopping_ & KAOS_CONTROL_POWER_OFF) != 0;
	const uint32_t bit = off ? KAOS_PROVIDES_POWER_OFF : KAOS_PROVIDES_RESET;
	for (uint32_t driver = 0; driver < table_.count(); driver++) {
		for (uint32_t i = 0; i < graph_.parts(); i++) {
			{
				const Hold hold(lock_);
				if (graph_.part(i).driver != driver ||
				    (table_.driver(driver).provides & bit) == 0 ||
				    graph_.part(i).state != State::Running) {
					continue;
				}
			}
			const uint64_t until = now() + kPowerWait;
			service::me().words[0] = off ? uint32_t{KAOS_POWER_OFF} : uint32_t{KAOS_POWER_RESET};
			const kaos_sysret r = call(i, KAOS_PROVIDER_POWER, 1, c, until, true);
			if (r.status == KAOS_OK && r.r1 == KAOS_DEV_DONE) {
				service::sleep_until(until);
			}
		}
	}
	const Hold hold(lock_);
	powered_ = true;
}

// ---- Who hangs (§4.6) ---------------------------------------------------------------------------

// What `part` needs, the lowest first, and itself. The lock is held.
void Manager::below(uint32_t part, uint32_t* list, uint32_t& n) const
{
	for (uint32_t i = 0; i < n; i++) {
		if (list[i] == part) {
			return;
		}
	}
	for (const uint32_t from : graph_.part(part).providers) {
		if (from != kNone) {
			below(from, list, n); // no deeper than the graph, which has no circle where it runs
		}
	}
	if (n < KAOS_DEVICES_DRIVERS_MAX * 2) {
		list[n++] = part;
	}
}

void Manager::probe()
{
	static constinit uint32_t list[KAOS_DEVICES_DRIVERS_MAX * 2]{};
	Calling& c = calling_[kWorkers];
	for (;;) {
		const uint32_t seen = __atomic_load_n(&probe_word_, __ATOMIC_ACQUIRE);
		uint32_t n = 0, suspect = kNone;
		uint64_t number = 0;
		{
			const Hold hold(lock_);
			suspect = suspect_;
			if (suspect != kNone) {
				number = calling_[suspect_call_].number;
				below(suspect, list, n);
			} else if (now() >= probe_at_) { // the round of all who are taken from
				probe_at_ = now() + kProbeEvery;
				for (uint32_t i = 0; i < graph_.parts(); i++) {
					if (graph_.needed(i, [](State s) { return s == State::Running; })) {
						below(i, list, n);
					}
				}
			}
		}
		bool found = false;
		for (uint32_t i = 0; i < n && !found; i++) {
			{
				const Hold hold(lock_);
				const State s = graph_.part(list[i]).state;
				if ((s != State::Running && s != State::Adopting) || drivers_[list[i]].badge == 0) {
					continue; // its start has a deadline of its own
				}
			}
			const kaos_sysret r = call(list[i], KAOS_DEV_PROBE, 0, c, now() + kProbeWait);
			const Hold hold(lock_);
			Driver& d = drivers_[list[i]];
			d.misses = r.status == KAOS_TIMED_OUT ? static_cast<uint8_t>(d.misses + 1) : uint8_t{0};
			if (d.misses >= (suspect != kNone ? 1 : 2)) {
				d.misses = 0;
				kill(list[i], "it takes no calls, and is ended");
				found = true;
			}
		}
		if (suspect != kNone) {
			const Hold hold(lock_);
			Calling& hung = calling_[suspect_call_];
			if (hung.since != 0 && hung.number == number) {
				hung.since = now(); // those above go on; or it looks again later
				hung.tries += found ? 0 : 1;
			}
			suspect_ = kNone;
			(void)kcall(KAOS_SYS_SIGNAL_RAISE, posted_, 1);
			continue;
		}
		(void)kcall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<uint64_t>(&probe_word_), seen, probe_at_);
	}
}

void set_manager(Manager* m)
{
	g_self = m;
}

} // namespace kaos::devices
