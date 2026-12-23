// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The device_manager's clients (LLD-05.1 §8, LLD-05.2 §8). The machine of each scenario is in
// devices_test.cpp, under the same name.
#include "service_devices.hpp"

#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>

namespace scenario {

using namespace kaos;
using devices::DriverRecord;
using devices::NodeRecord;
using devices::TrustedRecord;

namespace {
kaos_handle_t g_manager = 0; // once it has started again
}

devices::Client manager()
{
	return devices::Client(g_manager != 0 ? g_manager : self().named("service:device_manager"));
}
void find_manager(uint64_t& generation)
{
	kaos_handle_t h = 0;
	while (lookup("application/x-vnd.kaos-device_manager", h, generation) != KAOS_INIT_DONE) {
		pause_ms(20);
	}
	service::close(g_manager);
	g_manager = h;
}
DriverRecord driver(kstd::StrView path)
{
	DriverRecord d;
	uint64_t at = 0;
	do {
		NEED(manager().drivers(service::me(), at, d) == KAOS_DEV_DONE, at);
		if (d.path_view() == path) {
			return d;
		}
	} while (at != 0);
	Line() << "no driver for " << path;
	NEED(false, 0);
	return d;
}
DriverRecord wait_for(kstd::StrView path, uint32_t state, uint32_t start, uint64_t seconds)
{
	for (const uint64_t until = now() + seconds * kSecond;; pause_ms(20)) {
		const DriverRecord d = driver(path);
		if (d.state == state && d.start_number >= start) {
			return d;
		}
		if (now() > until || d.state == KAOS_PART_FAILED) {
			Line() << path << " is in state " << d.state << ", why " << d.why << ", start "
			       << d.start_number;
			NEED(false, state);
		}
	}
}
void running(std::initializer_list<const char*> paths)
{
	for (const char* p : paths) {
		(void)wait_for(p, KAOS_PART_RUNNING);
	}
}

Open::Open(kstd::StrView name, uint32_t access)
{
	for (const uint64_t until = now() + 100 * kSecond;; pause_ms(20)) {
		NodeRecord n;
		uint32_t tag = manager().find(service::me(), name, n);
		tag = tag == KAOS_DEV_DONE ? manager().open(service::me(), n.id, access, handle_) : tag;
		if (tag == KAOS_DEV_DONE) {
			return;
		}
		if ((tag != KAOS_DEV_NOT_READY && tag != KAOS_DEV_NOT_FOUND) || now() > until) {
			Line() << name << " does not open: " << tag;
			NEED(false, tag);
		}
	}
}
kaos_sysret Open::raw(uint64_t tag, uint64_t a, uint64_t b) const
{
	words()[0] = a;
	words()[1] = b;
	return call(handle_, tag, 2);
}
uint64_t Open::ask(uint64_t tag, uint64_t a, uint64_t b)
{
	const kaos_sysret r = raw(tag, a, b);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_DEV_DONE, r.status * 1000 + r.r1);
	one = words()[1];
	two = words()[2];
	return words()[0];
}
uint64_t Open::state(uint64_t word)
{
	NEED(ask(fake::kState, word) == KAOS_DEV_DONE, 0);
	return one;
}
void Open::die() const
{
	const kaos_sysret r = raw(fake::kDie);
	NEED(r.status == KAOS_CANCELED, r.status);
}

namespace {

// ---- manager.* ----------------------------------------------------------------------------------

// `a` provides; `b` has one of its clocks and dies as often as it is told.
void restart()
{
	running({"/soc/a@20000000", "/soc/b@20001000"});
	const auto die = [] {
		const uint32_t start = driver("/soc/b@20001000").start_number;
		const uint64_t before = now();
		Open("gpio/b/0").die();
		if (wait_for("/soc/b@20001000", KAOS_PART_RUNNING, start + 1).start_number != start + 1) {
			NEED(false, start);
		}
		return now() - before;
	};
	const uint64_t first = die(), second = die();
	NEED(first >= kSecond / 10 && first < kSecond / 2, first);
	NEED(second >= kSecond / 2 && second < 2 * kSecond, second);
	pause_ms(61'000); // that is forgotten
	NEED(die() < kSecond / 2, 0);
	(void)die();
	// The third in a minute is the last; `c`, which needs `b`, goes on with what it has.
	running({"/soc/c@20002000"});
	Open("gpio/b/0").die();
	NEED(wait_for("/soc/b@20001000", KAOS_PART_FAILED).why == KAOS_WHY_ENDS, 0);
	Open c("gpio/c/0");
	NEED(driver("/soc/c@20002000").state == KAOS_PART_RUNNING, 0);
	NEED(c.ask(fake::kRate, 0) == KAOS_DEV_GONE, 0); // and does not wait for `b` for ever
	c.die();
	NEED(wait_for("/soc/c@20002000", KAOS_PART_STUCK).why == KAOS_WHY_PROVIDER_FAILED, 0);
}

void refeed()
{
	running({"/soc/b@20001000"});
	Open a("gpio/a/0");
	NEED(a.state(3) == 1, 0);
	{
		Open b("gpio/b/0");
		NEED(b.ask(fake::kSwitch, 0, 0) == KAOS_DEV_DONE, 0);
		NEED(a.state(3) == 0, 0);
		b.die();
	}
	(void)wait_for("/soc/b@20001000", KAOS_PART_RUNNING, 2);
	NEED(a.state(3) == 1, 0); // its driver finds it on
}

// `low` starts again for 25 s, under `mid`, which `top` asks all the time.
void slow_provider()
{
	running({"/soc/top@20002000"});
	Open top("gpio/top/0");
	NEED(top.ask(fake::kRate, 0) == KAOS_DEV_DONE, 0);
	Open("gpio/low/0").die();
	// It takes as long as it takes, for `top` asks again.
	NEED(top.ask(fake::kRate, 0) == KAOS_DEV_DONE, 0);
	NEED(driver("/soc/low@20000000").start_number == 2, 0);
	NEED(driver("/soc/mid@20001000").start_number == 1, 0);
	NEED(driver("/soc/top@20002000").start_number == 1, 0);
}

// In its first start `low` never answers: a FEED, or a call that `mid` makes in the middle of its
// own answer to one.
void hang()
{
	running({"/soc/top@20002000"});
	NEED(driver("/soc/low@20000000").start_number == 2, 0);
	NEED(driver("/soc/mid@20001000").start_number == 1, 0);
	NEED(driver("/soc/top@20002000").start_number == 1, 0);
}
// In a call that the manager does not see: the prober's round finds it.
void hang_unseen()
{
	running({"/soc/top@20002000"});
	const uint64_t before = now();
	const kaos_sysret r = Open("gpio/low/0").raw(fake::kHang); // until it is killed
	NEED(r.status == KAOS_CANCELED, r.status);
	NEED(now() - before < 40 * kSecond, now() - before);
	(void)wait_for("/soc/low@20000000", KAOS_PART_RUNNING, 2);
	NEED(Open("gpio/top/0").ask(fake::kRate, 0) == KAOS_DEV_DONE, 0);
	NEED(driver("/soc/mid@20001000").start_number == 1, 0);
}

void ready_late()
{
	// `init` has seen the manager's READY, or this would not run.
	NEED(driver("/soc/disk@20000000").state == KAOS_PART_STARTING, 0);
}

void classes()
{
	NodeRecord n;
	kaos_handle_t h = 0;
	running({"/soc/disk@20000000", "/soc/net@20001000"});
	NEED(manager().find(service::me(), "disk/disk/0/raw", n) == KAOS_DEV_DONE, 0);
	NEED(n.device_class == KAOS_DEVICE_BLOCK && n.vendor() == "KaOS" && n.model() == "Fake", 0);
	NEED(manager().open(service::me(), n.id, KAOS_ACCESS_READ, h) == KAOS_DEV_NOT_ALLOWED, 0);
	NEED(manager().find(service::me(), "net/net/0", n) == KAOS_DEV_DONE, 0);
	NEED(manager().open(service::me(), n.id, KAOS_ACCESS_READ, h) == KAOS_DEV_DONE, 0);
	NEED(manager().open(service::me(), n.id + 100, KAOS_ACCESS_READ, h) == KAOS_DEV_NOT_FOUND, 0);
	// A session has no more than was asked for.
	kaos_handle_t less = 0;
	NEED(manager().session(service::me(), 1 << KAOS_DEVICE_NETWORK, KAOS_ACCESS_READ, less) ==
	         KAOS_DEV_DONE,
	     0);
	const devices::Client poor(less);
	NEED(poor.open(service::me(), n.id, KAOS_ACCESS_WRITE, h) == KAOS_DEV_NOT_ALLOWED, 0);
	NEED(poor.open(service::me(), n.id, KAOS_ACCESS_READ, h) == KAOS_DEV_DONE, 0);
	NEED(poor.session(service::me(), 1, 1, h) == KAOS_DEV_NOT_ALLOWED, 0);
}

void stale()
{
	Open old("disk/disk/0/n0");
	Open other("disk/disk/0/n1"); // the driver's word with us
	const kaos_handle_t signal = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	const kaos_sysret bell = kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, signal, 1);
	uint64_t generation = 0, after = 0;
	NEED(manager().watch(service::me(), 1, bell.r2, generation) == KAOS_DEV_DONE, 0);
	NEED(other.ask(fake::kWithdraw, 0) == KAOS_DEV_DONE, 0);
	NEED(other.ask(fake::kPublish, 0) == KAOS_DEV_DONE, 0);
	NEED(other.ask(fake::kPublish, 0) == KAOS_DEV_EXISTS, 0);
	NEED(kcall(KAOS_SYS_SIGNAL_WAIT, signal, 1, now() + 5 * kSecond).status == KAOS_OK, 0);
	NEED(manager().watch(service::me(), 1, bell.r2, after) == KAOS_DEV_DONE, 0);
	NEED(after == generation + 2, after);
	// Its first message, after its device is gone and another is in its place.
	const kaos_sysret r = old.raw(fake::kWho);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_DEV_GONE, r.r1);
	Open fresh("disk/disk/0/again");
	NEED(fresh.ask(fake::kWho) == KAOS_DEV_DONE && fresh.two == 0, fresh.two);
}

// `b` and `c` have clock 1 of `a`.
void adopt()
{
	running({"/soc/b@20001000", "/soc/c@20002000"});
	Open b("gpio/b/0"), c("gpio/c/0");
	Open("gpio/a/0").die();
	(void)wait_for("/soc/a@20000000", KAOS_PART_RUNNING, 2);
	Open a("gpio/a/0");
	NEED(a.state(1) == 1, 0);
	for (uint32_t twice = 0; twice < 2; twice++) {
		NEED(b.ask(fake::kSwitch, 0, 0) == KAOS_DEV_DONE, 0);
		NEED(a.state(1) == 1, 0); // `c` has it
	}
	Open("gpio/a/0").die();
	NEED(b.ask(fake::kSwitch, 0, 0) == KAOS_DEV_DONE, 0); // said again, to the next one
	Open again("gpio/a/0");
	NEED(again.state(1) == 1, 0);
	NEED(b.ask(fake::kSwitch, 0, 1) == KAOS_DEV_DONE, 0);
	NEED(c.ask(fake::kSwitch, 0, 0) == KAOS_DEV_DONE && again.state(1) == 1, 0);
	NEED(b.ask(fake::kSwitch, 0, 0) == KAOS_DEV_DONE && again.state(1) == 0, 0);
	NEED(driver("/soc/b@20001000").start_number == 1, 0); // nobody else ended
}

void badge()
{
	Open reader("disk/disk/0/n1", KAOS_ACCESS_READ);
	NEED(reader.ask(fake::kWho) == KAOS_DEV_DONE && reader.one == 1 && reader.two == 1, reader.two);
	kaos_sysret r = reader.raw(fake::kDie);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_DEV_NOT_ALLOWED, r.r1);
	Open("disk/disk/0/n0").die();
	(void)wait_for("/soc/disk@20000000", KAOS_PART_RUNNING, 2);
	r = reader.raw(fake::kWho);
	NEED(r.status == KAOS_REVOKED, r.status);
	NodeRecord n; // a node that may only be read
	kaos_handle_t h = 0;
	NEED(manager().find(service::me(), "gpio/poor/0", n) == KAOS_DEV_DONE, 0);
	NEED(manager().open(service::me(), n.id, KAOS_ACCESS_WRITE, h) == KAOS_DEV_NOT_ALLOWED, 0);
}

// Three devices of one driver: the first is slow and the second is disabled.
void names()
{
	running({"/soc/x@20000000", "/soc/x@20002000"});
	NodeRecord n;
	NEED(manager().find(service::me(), "gpio/x/0", n) == KAOS_DEV_DONE, 0);
	NEED(manager().find(service::me(), "gpio/x/1", n) == KAOS_DEV_NOT_FOUND, 0);
	NEED(manager().find(service::me(), "gpio/x/2", n) == KAOS_DEV_DONE, 0);
	NEED(driver("/soc/x@20001000").state == KAOS_PART_DISABLED, 0);
}

void all_up()
{
	running({"/soc/top@20002000"});
}

// The driver ends once and starts again, while the loader is gone.
void loader_dies()
{
	kaos_handle_t badge = 0;
	uint64_t before = 0, after = 0;
	NEED(lookup("application/x-vnd.kaos-loader", badge, before) == KAOS_INIT_DONE, 0);
	words()[0] = 1; // the second in the table
	const kaos_sysret r = call(self().init, KAOS_INIT_SERVICE_DOMAIN, 1);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_INIT_DONE, r.r1);
	const kaos_handle_t domain = words()[kaos_meta_words(r.r2) - 1];
	(void)wait_for("/soc/a@20000000", KAOS_PART_STARTING);
	NEED(kcall(KAOS_SYS_DOMAIN_KILL, domain, 3).status == KAOS_OK, 0);
	(void)wait_for("/soc/a@20000000", KAOS_PART_RUNNING, 2);
	while (lookup("application/x-vnd.kaos-loader", badge, after) != KAOS_INIT_DONE) {
		pause_ms(20);
	}
	NEED(after == before + 1, after);
}

// ---- driver.* and provider.* --------------------------------------------------------------------

void shared_memory()
{
	constexpr uint32_t kUserOrKernel = 1;
	running({"/soc/plain@20000000", "/soc/strange@20001000"});
	Open plain("gpio/plain/0"), strange("gpio/strange/0");
	NEED(plain.ask(fake::kMemory, 1) == KAOS_DEV_DONE, 0);
	NEED((plain.one & KAOS_MEM_ATTR_UNCACHED) == 0 && plain.two == 0, plain.two);
	NEED(strange.ask(fake::kMemory, 1) == KAOS_DEV_DONE, 0);
	NEED((strange.one & KAOS_MEM_ATTR_UNCACHED) != 0, strange.one);
	const uint64_t lent = strange.ask(fake::kMemory, 0); // cached, and kept so
	NEED(lent == KAOS_DEV_DONE, lent);
	NEED((strange.one & KAOS_MEM_ATTR_UNCACHED) == 0 && strange.two >= kUserOrKernel, strange.two);
}
void shared_memory_without()
{
	running({"/soc/plain@20000000", "/soc/strange@20001000"});
	NEED(Open("gpio/plain/0").ask(fake::kMemory, 1) == KAOS_DEV_DONE, 0);
	NEED(Open("gpio/strange/0").ask(fake::kMemory, 1) == KAOS_DEV_UNSUPPORTED, 0);
}

// Its driver ends at each of its calls, and leaves the device running for the next one.
void life()
{
	uint32_t start = 0;
	for (uint32_t lived = 0; lived < 3;) { // through all its calls
		(void)wait_for("/soc/dev@20000000", KAOS_PART_RUNNING, start + 1, 36'000);
		const Open dev("gpio/dev/0"); // of a later start, if that one has ended by now
		start = driver("/soc/dev@20000000").start_number;
		const kaos_sysret r = dev.raw(fake::kDie);
		// Its own end may come first, after it was opened: that one did not live.
		NEED(r.status == KAOS_CANCELED || r.status == KAOS_REVOKED, r.status);
		lived += r.status == KAOS_CANCELED ? 1 : 0;
	}
	NEED(start > 15, start);
	Line() << "life: " << start << " starts";
}

void quiet()
{
	(void)wait_for("/soc/dev@20000000", KAOS_PART_RUNNING);
	{
		Open dev("gpio/dev/0");
		NEED(dev.ask(fake::kRun) == KAOS_DEV_DONE, 0);
		(void)dev.raw(fake::kSetState, 0, 1); // from here on it does not stop
		(void)dev.raw(fake::kDie);
	}
	const DriverRecord d = wait_for("/soc/dev@20000000", KAOS_PART_FAILED);
	NEED(d.why == KAOS_WHY_NO_ANSWER, d.why);
	uint64_t at = 0;
	TrustedRecord t;
	NEED(manager().trusted(service::me(), at, t) == KAOS_DEV_DONE, 0);
	NEED(t.quarantined && !t.live && t.pages == 3, t.pages);
	NEED(t.driver() == "dev" && t.path() == "/soc/dev@20000000", 0);
}

void peer()
{
	running({"/soc/b@20001000"});
	Open b("gpio/b/0");
	NEED(b.ask(fake::kRate, 0) == KAOS_DEV_DONE && b.one == 4'000'000, b.one); // clock 3
	NEED(driver("/soc/a@20000000").start_number == 2, 0);
	NEED(b.ask(fake::kRate, 0) == KAOS_DEV_DONE, 0);
}

// `b` watches line 2 of `a`, which ends while the card is taken out.
void events()
{
	running({"/soc/b@20001000"});
	Open b("gpio/b/0");
	const auto wait_level = [&b](uint64_t level) {
		for (const uint64_t until = now() + 20 * kSecond;; pause_ms(5)) {
			NEED(b.ask(fake::kCard) == KAOS_DEV_DONE, 0);
			if (b.one != 0 && b.two == level) {
				return;
			}
			NEED(now() < until, b.two);
		}
	};
	(void)Open("gpio/a/0").raw(fake::kSetState, 2, 1); // the device raises its interrupt
	wait_level(1);
	{
		Open a("gpio/a/0");
		(void)a.raw(fake::kSetState, 14, 1); // the next change makes no interrupt
		(void)a.raw(fake::kSetState, 2, 0);
		a.die();
	}
	wait_level(0);
	Open a("gpio/a/0");
	(void)a.raw(fake::kSetState, 14, 0);
	(void)a.raw(fake::kSetState, 2, 1); // and the next one's bell rings too
	wait_level(1);
}

void clock_set()
{
	running({"/soc/clock@20000000"});
	for (const uint64_t until = now() + 5 * kSecond;; pause_ms(5)) {
		if (__atomic_load_n(&self().support->utc_seconds, __ATOMIC_ACQUIRE) != 0) {
			return;
		}
		NEED(now() < until, 0);
	}
}

// QEMU's own clock, which the test has set to 2026-01-02 03:04:05.
void clock_qemu()
{
	constexpr uint64_t kStart = 1'767'323'045;
	running({"/soc/rtc@101000"});
	uint64_t seconds = 0;
	for (const uint64_t until = now() + 5 * kSecond; seconds == 0; pause_ms(5)) {
		seconds = __atomic_load_n(&self().support->utc_seconds, __ATOMIC_ACQUIRE);
		NEED(now() < until, 0);
	}
	NEED(seconds >= kStart && seconds < kStart + 60, seconds);
}

} // namespace

const Scenario kDeviceScenarios[] = {{"restart-driver", restart},
                                     {"refeed", refeed},
                                     {"slow-provider", slow_provider},
                                     {"hang", hang},
                                     {"hang-unseen", hang_unseen},
                                     {"ready-late", ready_late},
                                     {"classes", classes},
                                     {"stale", stale},
                                     {"adopt", adopt},
                                     {"badge", badge},
                                     {"names", names},
                                     {"all-up", all_up},
                                     {"loader-dies", loader_dies},
                                     {"shared", shared_memory},
                                     {"shared-without", shared_memory_without},
                                     {"life", life},
                                     {"quiet", quiet},
                                     {"peer", peer},
                                     {"events", events},
                                     {"clock-set", clock_set},
                                     {"clock-qemu", clock_qemu},
                                     {nullptr, nullptr}};

} // namespace scenario
