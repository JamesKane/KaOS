// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The main thread (LLD-05.1 §4.4, §4.6, §4.7, §4.10).
#include "manager.hpp"

#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/version.h>
#include <kaos/bootfs/bootfs.hpp>
#include <stdlib.h>
#include <string.h>

#if !defined(__riscv)
#include <kaos/syshost/mmio.h>
#endif

namespace kaos::devices {

namespace {

std::span<const uint8_t> map(kaos_handle_t memory)
{
	kaos_cap_info i{};
	if (memory == 0 ||
	    kcall(KAOS_SYS_CAP_INFO, memory, reinterpret_cast<uint64_t>(&i)).status != KAOS_OK) {
		return {};
	}
	const uint64_t at = kcall(KAOS_SYS_VM_MAP, service::self().startup.slot(KAOS_SLOT_DOMAIN),
	                          memory, 0, i.aux0, 0, KAOS_PROT_READ)
	                        .r1;
	return {reinterpret_cast<const uint8_t*>(at), at != 0 ? i.aux0 * 4096 : 0};
}

// §4.2: what is behind a virtio-mmio page. Reading these words changes nothing.
uint32_t look_at_virtio(void* root, uint64_t page)
{
	const kaos_handle_t lease = *static_cast<kaos_handle_t*>(root);
	kaos_handle_t w = kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_WINDOW, lease, page, 1).r1;
	const kaos_handle_t domain = service::self().startup.slot(KAOS_SLOT_DOMAIN);
	const uint64_t at = kcall(KAOS_SYS_VM_MAP, domain, w, 0, 1, 0, KAOS_PROT_READ).r1;
	service::close(w);
	uint32_t id = 0;
	if (at != 0) {
		const auto word = [at](uint32_t offset) {
#if defined(__riscv)
			return *reinterpret_cast<const volatile uint32_t*>(at + offset);
#else
			return static_cast<uint32_t>(kaos_host_mmio_read(at + offset, 4));
#endif
		};
		id = word(0) == 0x7472'6976 && word(4) == 2 ? word(8) : 0;
		(void)kcall(KAOS_SYS_VM_UNMAP, domain, at, 1);
	}
	return id;
}

// NOLINTNEXTLINE(bugprone-throwing-static-initialization): constinit: nothing runs
constinit Manager g_manager;

} // namespace

uint64_t now()
{
	return service::now(*service::self().support);
}

// ---- Words for the log ------------------------------------------------------------------------

void Manager::name_part(service::Text& to, uint32_t part) const
{
	const Part& p = graph_.part(part);
	to << table_.name(p.driver) << " (";
	graph_.path(p.instances[0].tree_offset, to);
	to << ")";
}
void Manager::say(uint32_t part, kstd::StrView text, uint32_t level)
{
	service::TextOf<400> t;
	if (part != kNone) {
		name_part(t, part);
		t << ": ";
	}
	t << text;
	const Hold hold(log_lock_);
	(void)log_.write(service::me(), 3U << KAOS_LOG_FACILITY_SHIFT | level, t.view());
}

// ---- The start ----------------------------------------------------------------------------------

bool Manager::open()
{
	const service::Self& self = service::self();
	loader_ = self.startup.slot(KAOS_SLOT_LOADER);
	log_ = log::Writer(self.startup.slot(KAOS_SLOT_SYSLOG));
	devicetree_ = self.named("devicetree");
	platform_ = self.named("platform-report");
	log_ring_ = self.named("log-ring");
	root_ = kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_ROOT).r1;
	set_ = kcall(KAOS_SYS_WAITSET_CREATE).r1;
	posted_ = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	sched_ = kcall(KAOS_SYS_SCHED_CREATE, KAOS_SCHED_TIMESHARE, 37).r1; // until it sets its own
	clock_ = kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_TRAP, root_, 1u << KAOS_TRAP_FN_CLOCK_SET).r1;
	if (root_ == 0 || set_ == 0 || posted_ == 0 || sched_ == 0) {
		say(kNone, "not enough memory, or no right to the hardware", kError);
		return false;
	}
	watch(self.endpoint, KAOS_WS_READABLE, kEndpoint, 0);
	watch(self.control, uint32_t{KAOS_CONTROL_STOP} | KAOS_CONTROL_POWER_OFF | KAOS_CONTROL_RESET,
	      kControl, 0);
	watch(posted_, 1, kPosted, 0);

	loader::Image runtime_loader; // it stays loaded as long as the launcher is used
	loader::ErrorDetail detail;
	if (loader::load_boot(loader_, service::me(), "system/runtime_loader", 0, runtime_loader,
	                      detail) != 0) {
		say(kNone, "system/runtime_loader does not load", kError);
		return false;
	}
	launcher_.open(self.support, self.startup.slot(KAOS_SLOT_DOMAIN), runtime_loader,
	               self.startup.header().random);

	bootfs::Bootfs files;
	const std::span<const uint8_t> image = map(self.named("bootfs"));
	const char* wrong = "the boot image is damaged";
	if (!image.empty() && bootfs::Bootfs::open(image, files) == bootfs::BootfsError::Ok) {
		const auto file = files.find("system/boot/drivers");
		wrong = !file ? "there is no table of drivers"
		        : !files.digest_ok(*file)
		            ? "the table of drivers is damaged"
		            : drivertable::DriverTable::open(std::as_bytes(files.data(*file)), table_);
	}
	if (wrong == nullptr) {
		const std::span<const uint8_t> tree = map(devicetree_);
		wrong = tree.empty() || fdt::Blob::open(tree, tree_) != fdt::Error::Ok ||
		                tree_.validate() != fdt::Error::Ok
		            ? "the devicetree is wrong"
		            : nullptr;
	}
	if (wrong == nullptr) {
		const size_t size = Graph::space(tree_);
		auto* const memory = static_cast<std::byte*>(calloc(1, size));
		wrong = memory == nullptr || graph_.build(tree_, table_, {look_at_virtio, &root_},
		                                          {memory, size}) != GraphError::Ok
		            ? "the devicetree does not become a graph"
		            : nullptr;
	}
	if (wrong != nullptr) { // §6: ready, with no devices
		graph_ = Graph{};
		say(kNone, wrong, kError);
	}
	drivers_ = static_cast<Driver*>(calloc(graph_.parts() + 1, sizeof(Driver)));
	if (drivers_ == nullptr) {
		return false;
	}
	open_log();
	const Hold hold(lock_);
	report_stuck();
	return true;
}

// The part that drives the kernel's console, which gets the log.
void Manager::open_log()
{
	uint32_t node = 0;
	fdt::Prop p;
	kstd::StrView path;
	if (graph_.parts() == 0 || tree_.by_path("/chosen", node) != fdt::Error::Ok ||
	    tree_.prop(node, "stdout-path", p) != fdt::Error::Ok || !fdt::as_string(p, path)) {
		return;
	}
	path = path.substr(0, path.find(':'));
	if (!path.starts_with("/")) {
		if (tree_.by_path("/aliases", node) != fdt::Error::Ok ||
		    tree_.prop(node, path, p) != fdt::Error::Ok || !fdt::as_string(p, path)) {
			return;
		}
	}
	if (tree_.by_path(path, node) != fdt::Error::Ok) {
		return;
	}
	for (uint32_t i = 0; i < graph_.parts(); i++) {
		for (const kaos_device_instance& n : graph_.part(i).instances) {
			console_ = n.tree_offset == node ? i : console_;
		}
	}
}

void Manager::report_stuck()
{
	for (uint32_t i = 0; i < graph_.parts(); i++) {
		const Part& p = graph_.part(i);
		if ((p.state != State::Stuck && p.state != State::Failed) || drivers_[i].why != 0) {
			continue; // or it was said
		}
		drivers_[i].why = p.why;
		service::TextOf<240> t;
		t << (p.state == State::Stuck ? "it cannot start: " : "failed: ") << why_text(p.why);
		if (p.culprit != kNone) {
			t << ", ";
			graph_.path(p.culprit, t);
		}
		say(i, t.view(), kError);
	}
}

void Manager::watch(kaos_handle_t source, uint64_t bits, uint32_t what, uint32_t part)
{
	(void)kcall(KAOS_SYS_WAITSET_WATCH, set_, source, bits, cookie(what, part));
}

// ---- States. The lock is held. ------------------------------------------------------------------

uint32_t Manager::live() const
{
	uint32_t n = 0;
	for (uint32_t i = 0; i < graph_.parts(); i++) {
		const State s = graph_.part(i).state;
		n += counts_as_live(s) || s == State::Cleaning ? 1 : 0;
	}
	return n;
}

void Manager::kill(uint32_t part, const char* why)
{
	Driver& d = drivers_[part];
	d.attach_by = d.stop_by = 0;
	if (d.team.domain != 0) {
		say(part, why, kError);
		(void)kcall(KAOS_SYS_DOMAIN_KILL, d.team.domain, static_cast<uint64_t>(int64_t{-9}));
	}
}

void Manager::fail(uint32_t part, uint8_t why, uint32_t detail)
{
	service::TextOf<160> t;
	t << "failed: " << why_text(why);
	if (detail != 0) {
		t << " (" << detail << ")";
	}
	say(part, t.view(), kError);
	drivers_[part].why = why;
	drivers_[part].detail = detail;
	graph_.set(part, State::Failed, why);
	report_stuck();
}

// It ended, or did not even begin: another try, or none.
void Manager::count_end(uint32_t part, [[maybe_unused]] uint8_t why,
                        [[maybe_unused]] uint32_t detail)
{
	Driver& d = drivers_[part];
	const uint64_t t = now();
	if (stopping_ != 0) {
		return graph_.set(part, State::Waiting);
	}
	uint32_t before = 0;
	for (uint64_t& e : d.ends) {
		e = e != 0 && t - e < kFailureWindow ? e : 0;
		before += e != 0 ? 1 : 0;
	}
	d.failures++;
#ifndef KAOS_DEVICES_FLAW_NO_COUNT
	if (before + 1 >= kFailures) {
		return fail(part, why, detail);
	}
#endif
	(d.ends[0] == 0 ? d.ends[0] : d.ends[1]) = t;
	d.start_at = t + (before == 0 ? 100 : 500) * kMs;
	graph_.set(part, State::Cleaning);
}

void Manager::ended(uint32_t part)
{
	Driver& d = drivers_[part];
	kaos_domain_info i{};
	if (d.team.domain == 0 ||
	    kcall(KAOS_SYS_DOMAIN_INFO, d.team.domain, reinterpret_cast<uint64_t>(&i)).status !=
	        KAOS_OK ||
	    i.state != KAOS_DOMAIN_DEAD) {
		return;
	}
	const bool planned = graph_.part(part).state == State::Stopping;
	launch::Failure why;
	service::TextOf<320> t;
	if (!planned && launcher_.read_failure(d.team, why)) {
		t << "it did not begin: ";
		t.escaped(why.text);
		say(part, t.view(), kError);
	} else if (!planned) {
		t << "ended, " << static_cast<int64_t>(i.exit_code);
		say(part, t.view(), kError);
	}
	watch(d.team.domain, 0, 0, 0);
	launch::Launcher::close(d.team);
	d.team = {};
	drop_nodes(part);
	service::close(d.endpoint);
	service::close(d.badge);
	service::close(d.control);
	d.endpoint = d.badge = d.control = 0;
	d.attach_by = d.stop_by = 0;
	d.misses = 0;
	if (planned) {
		graph_.set(part, State::Waiting); // which it stays
	} else if (d.why != 0 && d.why != KAOS_WHY_NO_MEMORY) {
		fail(part, d.why, d.detail);
	} else {
		const uint8_t said = d.why;
		d.why = 0;
		count_end(part, said != 0 ? said : uint8_t{KAOS_WHY_ENDS}, d.detail);
	}
	if (d.lease != 0) {
		watch(d.lease, KAOS_WS_CLEAR, kLease, part);
	}
}

// Its windows are gone, its lines quiet, and what its device may still write is in quarantine.
void Manager::cleared(uint32_t part)
{
	Driver& d = drivers_[part];
	if (d.lease == 0 || d.team.domain != 0) {
		return;
	}
	watch(d.lease, 0, 0, 0);
	service::close(d.lease);
	d.lease = 0;
}

void Manager::start_ready(uint64_t t)
{
	for (uint32_t i = graph_.next_ready(kNone); i != kNone; i = graph_.next_ready(i)) {
		if (live() >= KAOS_DEVICES_DRIVERS_MAX) {
			return;
		}
		if (drivers_[i].start_at > t || drivers_[i].working || drivers_[i].job != Job::None) {
			continue;
		}
		drivers_[i].start_at = 0;
		graph_.set(i, State::Feeding);
		ask_for(i, Job::Start);
	}
}

// What is due; the time of what comes next, 0 for nothing.
uint64_t Manager::tick()
{
	const Hold hold(lock_);
	const uint64_t t = now();
	uint64_t next = 0;
	const auto later = [&next](uint64_t when) {
		next = when != 0 && (next == 0 || when < next) ? when : next;
	};
	for (uint32_t i = 0; i < graph_.parts(); i++) {
		Driver& d = drivers_[i];
		if (d.attach_by != 0 && t >= d.attach_by) {
			kill(i, "it did not get ready in time, and is ended");
		}
		if (d.stop_by != 0 && t >= d.stop_by) {
			kill(i, "it did not stop in time, and is ended");
		}
		if (graph_.part(i).state == State::Cleaning && d.lease == 0 && t >= d.start_at) {
			d.start_at = 0;
			graph_.set(i, State::Waiting); // it starts with all that it needs, or is Stuck
			report_stuck();
		}
		later(d.attach_by);
		later(d.stop_by);
		later(d.lease == 0 ? d.start_at : 0);
	}
	if (stopping_ == 0) {
		start_ready(t);
	}
	look_at_calls(t, next);
	if (!ready_ && stopping_ == 0) {
#ifdef KAOS_DEVICES_FLAW_NO_READY_MAX
		const bool over = false;
#else
		const bool over = t >= ready_by_;
#endif
		if (graph_.storage_settled() || over) {
			ready_ = true;
			service::ready(); // `init` calls nobody, so this comes back
		} else {
			later(ready_by_);
		}
	}
	return next;
}

// §4.6: a call to a driver that takes long. The main thread only looks at the time.
void Manager::look_at_calls(uint64_t t, uint64_t& next)
{
	const auto later = [&next](uint64_t when) { next = next == 0 || when < next ? when : next; };
	Calling& own = calling_[kWorkers];
	if (own.since != 0) {
		if (t - own.since >= kCallMax) {
			own.since = 0;
			kill(own.part, "it took a PROBE and does not answer; it is ended");
		} else {
			later(own.since + kCallMax);
		}
	}
	for (uint32_t i = 0; i < kWorkers; i++) {
		Calling& c = calling_[i];
		if (c.since == 0 || c.exempt) {
			continue;
		}
		if (t - c.since < kCallMax) {
			later(c.since + kCallMax);
			continue;
		}
#ifdef KAOS_DEVICES_FLAW_KILLS_CALLED
		kill(c.part, "it does not answer, and is ended");
		c.since = t;
#else
		if (c.tries >= kHangTries - 1) {
			kill(c.part, "it does not answer, and is ended");
			c.since = t;
		} else if (suspect_ == kNone) {
			suspect_ = c.part;
			suspect_call_ = i;
			__atomic_fetch_add(&probe_word_, 1, __ATOMIC_RELEASE);
			(void)kcall(KAOS_SYS_ADDR_WAKE, reinterpret_cast<uint64_t>(&probe_word_), 0);
		}
#endif
	}
}

// ---- §4.10 --------------------------------------------------------------------------------------

void Manager::begin_stop(uint64_t bits)
{
	const Hold hold(lock_);
	stopping_ = stopping_ != 0 || (bits & KAOS_CONTROL_STOP) == 0 ? stopping_ : bits;
}

bool Manager::stop_step(uint64_t t)
{
	const Hold hold(lock_);
	const uint32_t wanted =
	    ((stopping_ & KAOS_CONTROL_POWER_OFF) != 0 ? uint32_t{KAOS_PROVIDES_POWER_OFF} : 0) |
	    ((stopping_ & KAOS_CONTROL_RESET) != 0 ? uint32_t{KAOS_PROVIDES_RESET} : 0);
	// Who can turn the machine off, and all that they need.
	uint32_t keep[KAOS_DEVICES_DRIVERS_MAX * 2], kept = 0;
	for (uint32_t i = 0; i < graph_.parts() && !powered_; i++) {
		const Part& p = graph_.part(i);
		if (p.state == State::Running && (table_.driver(p.driver).provides & wanted) != 0) {
			below(i, keep, kept);
		}
	}
	const auto is_kept = [&](uint32_t part) {
		for (uint32_t k = 0; k < kept; k++) {
			if (keep[k] == part) {
				return true;
			}
		}
		return false;
	};
	bool others = false;
	for (uint32_t i = 0; i < graph_.parts(); i++) {
		const State s = graph_.part(i).state;
		if (s == State::Feeding && drivers_[i].job == Job::Start) {
			drivers_[i].job = Job::None; // no worker has begun
			graph_.set(i, State::Waiting);
			continue;
		}
		if (!counts_as_live(s) || is_kept(i)) {
			continue;
		}
		others = true;
#ifdef KAOS_DEVICES_FLAW_STOP_ALL
		const bool needed = false;
#else
		const bool needed = graph_.needed(i, counts_as_live);
#endif
		if (s == State::Stopping || s == State::Feeding || drivers_[i].team.domain == 0 || needed) {
			continue; // a worker's start is over soon, one way or the other
		}
		graph_.set(i, State::Stopping);
		drivers_[i].attach_by = 0;
		drivers_[i].stop_by = t + kStopDriver;
		(void)kcall(KAOS_SYS_SIGNAL_RAISE, drivers_[i].control, KAOS_CONTROL_STOP);
	}
	if (others) {
		return false;
	}
	if (kept != 0 && !powering_) {
		powering_ = true;
		ask_for(graph_.parts(), Job::Power); // the place behind the last part's
	}
	return kept == 0 || powered_;
}

// ---- The loop -----------------------------------------------------------------------------------

int Manager::run()
{
	(void)service::set_priority(kMainPriority);
	if (!open()) {
		return 1;
	}
	ready_by_ = now() + kReadyMax;
	probe_at_ = now() + kProbeEvery;
	for (uint32_t i = 0; i < kWorkers; i++) {
		if (!service::spawn(worker, i, kWorkerPriority, "worker")) {
			return 1;
		}
	}
	if (!service::spawn(prober, 0, kWorkerPriority, "prober")) {
		return 1;
	}
	const Caller me = service::me();
	const kaos_handle_t endpoint = service::self().endpoint, control = service::self().control;
	for (bool more = true;;) {
		for (uint32_t i = 0; i < 16 && more; i++) {
			const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_RECV, endpoint, 1, 0, 0, 0);
			more = r.status == KAOS_OK;
			if (more) {
				Ask ask(me.words, r, KAOS_DEV_BAD_REQUEST);
				answer(ask);
			}
		}
		const uint64_t next = tick();
		if (stopping_ != 0 && stop_step(now())) {
			return 0;
		}
		// A stop may have set a time of its own.
		const uint64_t until = more ? 1 : stopping_ != 0 ? now() + 100 * kMs : next;
		kaos_wait_event e[KAOS_WAITSET_MAX_EVENTS]{};
		const kaos_sysret r = kcall(KAOS_SYS_WAITSET_WAIT, set_, reinterpret_cast<uint64_t>(e),
		                            KAOS_WAITSET_MAX_EVENTS, until);
		for (uint64_t i = 0; r.status == KAOS_OK && i < r.r1; i++) {
			const auto part = static_cast<uint32_t>(e[i].cookie);
			switch (e[i].cookie >> 32) {
			case kEndpoint:
				more = true;
				break;
			case kControl: {
				const kaos_sysret s = kcall(
				    KAOS_SYS_SIGNAL_WAIT, control,
				    uint32_t{KAOS_CONTROL_STOP} | KAOS_CONTROL_POWER_OFF | KAOS_CONTROL_RESET, 1);
				begin_stop(s.status == KAOS_OK ? s.r1 : 0);
				break;
			}
			case kPosted:
				(void)kcall(KAOS_SYS_SIGNAL_WAIT, posted_, 1, 1);
				break;
			case kEnded: {
				const Hold hold(lock_);
				ended(part);
				break;
			}
			case kLease: {
				const Hold hold(lock_);
				cleared(part);
				break;
			}
			default:
				break;
			}
		}
	}
}

int run_manager()
{
	set_manager(&g_manager);
	return g_manager.run();
}

} // namespace kaos::devices

int kaos::service::service_main()
{
	return devices::run_manager();
}
