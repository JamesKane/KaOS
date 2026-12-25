// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The clients of `init` (LLD-03.2 §8).
#include "service.hpp"

#include <initializer_list>
#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>
#include <kaos/loader/protocol.h>

namespace scenario {

namespace {

constexpr uint64_t kSecond = 1'000'000'000;

// A badge minted once stays good over the server's restart, and a call made meanwhile is answered.
void keep()
{
	const kaos_handle_t echo = self().named("service:echo");
	NEED(echo != 0, 0);
	uint64_t last = 0;
	for (uint32_t i = 0; i < 3; i++) {
		kaos_sysret r{};
		do { // `init` answers NOT_READY while it waits to start it again
			r = call(echo, kPing, 0, 0, now() + 30 * kSecond);
			NEED(r.status == KAOS_OK, r.status);
			pause_ms(r.r1 != 0 ? 100 : 0);
		} while (r.r1 != 0);
		NEED(words()[0] != last, words()[0]);
		last = words()[0];
		const kaos_sysret e = call(echo, kEnd);
		NEED(e.status == KAOS_CANCELED, e.status); // the endpoint is still there
	}
}

// debug_server's place: it may have the services' domains.
uint64_t service_domain(uint32_t index, kaos_handle_t& domain)
{
	words()[0] = index;
	const kaos_sysret r = call(self().init, KAOS_INIT_SERVICE_DOMAIN, 1);
	NEED(r.status == KAOS_OK, r.status);
	domain = r.r1 == KAOS_INIT_DONE ? words()[kaos_meta_words(r.r2) - 1] : 0;
	return r.r1;
}

// A new endpoint at each start: the old badge is dead, LOOKUP gives another.
void renew()
{
	constexpr kstd::StrView kLoader = "application/x-vnd.kaos-loader";
	kaos_handle_t old = self().startup.slot(KAOS_SLOT_LOADER), badge = 0, domain = 0;
	NEED(call(old, KAOS_LOADER_PROBE).status == KAOS_OK, 0);
	uint64_t before = 0, after = 0;
	NEED(lookup(kLoader, badge, before) == KAOS_INIT_DONE, 0);
	NEED(service_domain(0, domain) == KAOS_INIT_DONE, 0);
	NEED(kcall(KAOS_SYS_DOMAIN_KILL, domain, 3).status == KAOS_OK, 0);
	uint64_t status = 0;
	while ((status = call(old, KAOS_LOADER_PROBE).status) == KAOS_OK || status == KAOS_CANCELED) {
	}
	NEED(status == KAOS_REVOKED, status);
	NEED(call(badge, KAOS_LOADER_PROBE).status == KAOS_REVOKED, 0);
	uint64_t tag = 0;
	while ((tag = lookup(kLoader, badge, after)) == KAOS_INIT_NOT_READY) {
		pause_ms(20);
	}
	NEED(tag == KAOS_INIT_DONE, tag);
	NEED(after == before + 1, after);
	const kaos_sysret r = call(badge, KAOS_LOADER_PROBE);
	NEED(r.status == KAOS_OK && r.r1 == 0, r.status);
}

// What a service may ask, and what not.
void rights()
{
	kaos_handle_t b = 0;
	uint64_t g = 0;
	NEED(lookup("application/x-vnd.nobody", b, g) == KAOS_INIT_NOT_FOUND, 0);
	NEED(lookup("application/x-vnd.kaos-test-other", b, g) == KAOS_INIT_NOT_ALLOWED, 0);
	NEED(service_domain(0, b) == KAOS_INIT_NOT_ALLOWED, 0);
	for (const uint64_t op : {KAOS_INIT_CREATE_DOMAIN, KAOS_INIT_SHUTDOWN, KAOS_INIT_LIST_DOMAINS,
	                          KAOS_INIT_FACTORY_BADGE}) {
		for (uint32_t i = 0; i < 7; i++) {
			words()[i] = 0;
		}
		const kaos_sysret r = call(self().init, op, op == KAOS_INIT_CREATE_DOMAIN ? 7 : 1);
		NEED(r.status == KAOS_OK && r.r1 == KAOS_INIT_NOT_ALLOWED, op);
	}
	NEED(call(self().init, 99).r1 == KAOS_INIT_BAD_REQUEST, 0);
	words()[0] = ~uint64_t{0};
	NEED(call(self().init, KAOS_INIT_LOOKUP, 1).r1 == KAOS_INIT_BAD_REQUEST, 0);
	words()[0] = 0;
	const kaos_sysret r = call(self().init, KAOS_INIT_SERVICE, 1);
	NEED(r.r1 == KAOS_INIT_DONE && words()[0] == KAOS_SERVICE_READY, words()[0]);
	NEED(call(self().init, KAOS_INIT_PROBE).r1 == 0 && words()[0] == KAOS_INIT_VERSION, 0);
}

uint64_t create(kaos_handle_t factory, uint32_t authorities, uint32_t kind, kaos_koid_t& koid,
                kaos_handle_t& domain)
{
	uint64_t* const w = words();
	w[0] = authorities;
	w[1] = kind;
	w[2] = w[3] = w[4] = w[5] = w[6] = 0;
	const kaos_sysret r = call(factory, KAOS_INIT_CREATE_DOMAIN, 7);
	NEED(r.status == KAOS_OK, r.status);
	if (r.r1 == KAOS_INIT_DONE) {
		koid = w[0];
		domain = w[1];
	}
	return r.r1;
}

// The registrar's place: `may-give log realtime`.
void factory()
{
	const kaos_handle_t init = self().init;
	kaos_koid_t koid = 0;
	kaos_handle_t domain = 0;
	NEED(create(init, ~0u, KAOS_CLASS_APPLICATION, koid, domain) == KAOS_INIT_DONE, 0);
	kaos_domain_info d{};
	NEED(kcall(KAOS_SYS_DOMAIN_INFO, domain, reinterpret_cast<uint64_t>(&d)).status == KAOS_OK, 0);
	NEED(d.authorities == (uint32_t{KAOS_AUTH_LOG} | KAOS_AUTH_REALTIME), d.authorities);
	NEED(koid_of(domain) == koid, koid);

	// A claim, and the list.
	words()[0] = koid;
	NEED(call(init, KAOS_INIT_CLAIM_DOMAIN, 1).r1 == KAOS_INIT_DONE, 0);
	NEED(koid_of(words()[0]) == koid, 0);
	words()[0] = 0;
	NEED(call(init, KAOS_INIT_LIST_DOMAINS, 1).r1 == KAOS_INIT_DONE, 0);
	NEED(words()[0] == 1 && words()[1] == koid, words()[0]);

	// A tool's badge makes domains without any authority, 128 at most, and does nothing else.
	words()[0] = 4711;
	NEED(call(init, KAOS_INIT_FACTORY_BADGE, 1).r1 == KAOS_INIT_DONE, 0);
	const kaos_handle_t tool = words()[0];
	NEED(call(tool, KAOS_INIT_LIST_DOMAINS, 1).r1 == KAOS_INIT_NOT_ALLOWED, 0);
	uint32_t made = 0;
	kaos_koid_t k = 0;
	kaos_handle_t t = 0;
	while (create(tool, ~0u, KAOS_CLASS_APPLICATION, k, t) == KAOS_INIT_DONE) {
		if (made++ == 0) {
			NEED(kcall(KAOS_SYS_DOMAIN_INFO, t, reinterpret_cast<uint64_t>(&d)).status == KAOS_OK,
			     0);
			NEED(d.authorities == 0, d.authorities);
		}
		kaos::service::close(t);
	}
	NEED(made == 128, made);

	// A domain that gets no thread in 30 s is ended.
	NEED(kcall(KAOS_SYS_DOMAIN_INFO, domain, reinterpret_cast<uint64_t>(&d)).r1 == 0 &&
	         d.state == KAOS_DOMAIN_LIVE,
	     d.state);
	pause_ms(31'000);
	words()[0] = 0;
	NEED(call(init, KAOS_INIT_LIST_DOMAINS, 1).r1 == KAOS_INIT_DONE && words()[0] == 0, words()[0]);
	for (uint32_t i = 0; i < 500 && d.state == KAOS_DOMAIN_LIVE; i++) {
		pause_ms(1);
		(void)kcall(KAOS_SYS_DOMAIN_INFO, domain, reinterpret_cast<uint64_t>(&d));
	}
	NEED(d.state != KAOS_DOMAIN_LIVE, d.state);

	// 1,024 altogether; then the dead make room.
	kaos_handle_t first = 0;
	for (made = 0; made < 1100 && create(init, 0, KAOS_CLASS_APPLICATION, k, t) == KAOS_INIT_DONE;
	     made++) {
		if (first == 0) {
			first = t;
		} else {
			kaos::service::close(t);
		}
	}
	NEED(made == 1024, made);
	NEED(kcall(KAOS_SYS_DOMAIN_KILL, first, 0).status == KAOS_OK, 0);
	uint64_t tag = 0;
	for (uint32_t i = 0; i < 500 && (tag = create(init, 0, 0, k, t)) != KAOS_INIT_DONE; i++) {
		pause_ms(1);
	}
	NEED(tag == KAOS_INIT_DONE, tag);
}

// Another service's: 768, so that the registrar can still start something.
void factory_other()
{
	kaos_koid_t k = 0;
	kaos_handle_t t = 0;
	uint32_t made = 0;
	while (create(self().init, ~0u, KAOS_CLASS_HELPER, k, t) == KAOS_INIT_DONE) {
		kaos::service::close(t);
		made++;
	}
	NEED(made == 768, made);
}

void shutdown(uint64_t how)
{
	words()[0] = how;
	NEED(call(self().init, KAOS_INIT_SHUTDOWN, 1).r1 == KAOS_INIT_DONE, 0);
	// A second one does not make it longer.
	words()[0] = how;
	NEED(call(self().init, KAOS_INIT_SHUTDOWN, 1).r1 == KAOS_INIT_DONE, 0);
}
void turn_off()
{
	shutdown(KAOS_INIT_POWER_OFF);
}
void restart()
{
	shutdown(KAOS_INIT_REBOOT);
}

// device_manager's place: which bits come with STOP.
void control()
{
	const kaos_sysret r =
	    kcall(KAOS_SYS_SIGNAL_WAIT, self().control,
		      uint32_t{KAOS_CONTROL_STOP} | KAOS_CONTROL_RESET | KAOS_CONTROL_POWER_OFF);
	Line() << "control " << r.r1;
}

// ---- The registrar's place, and services of the volume (§4.5) ----

uint64_t extend(kstd::StrView table)
{
	const kaos_handle_t self_domain = self().startup.slot(KAOS_SLOT_DOMAIN);
	kaos_handle_t memory = kcall(KAOS_SYS_MEM_CREATE, 1).r1;
	const uint64_t at = kcall(KAOS_SYS_VM_MAP, self_domain, memory, 0, 1, 0,
	                          uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)
	                        .r1;
	NEED(at != 0, 0);
	__builtin_memcpy(reinterpret_cast<char*>(at), table.data(), table.size());
	NEED(kcall(KAOS_SYS_VM_UNMAP, self_domain, at, 1).status == KAOS_OK, 0);
	words()[0] = table.size();
	words()[1] = memory;
	NEED(call(self().init, KAOS_INIT_EXTEND, 2, 1).r1 == KAOS_INIT_BAD_REQUEST, 0); // not sealed
	NEED(kcall(KAOS_SYS_MEM, KAOS_MEM_OP_SEAL, memory).status == KAOS_OK, 0);
	words()[0] = table.size();
	words()[1] = memory;
	const kaos_sysret r = call(self().init, KAOS_INIT_EXTEND, 2, 1);
	NEED(r.status == KAOS_OK, r.status);
	kaos::service::close(memory);
	return r.r1;
}

struct Start {
	uint64_t index, attempt, plain;
	kaos_handle_t endpoint, control, init;
};
Start take()
{
	const kaos_sysret s = kcall(KAOS_SYS_SIGNAL_WAIT, self().control, KAOS_CONTROL_START);
	NEED(s.status == KAOS_OK, s.status);
	const kaos_sysret r = call(self().init, KAOS_INIT_TAKE_START);
	NEED(r.r1 == KAOS_INIT_DONE && kaos_meta_words(r.r2) == 7, r.r1);
	const uint64_t* const w = words();
	const Start start{w[0], w[1], w[3], w[4], w[5], w[6]};
	NEED(w[2] == 0, w[2]);
	NEED(call(self().init, KAOS_INIT_TAKE_START).r1 == KAOS_INIT_NOT_FOUND, 0);
	return start;
}
uint64_t create_for(uint64_t index, uint64_t attempt, kaos_handle_t& domain)
{
	uint64_t* const w = words();
	w[0] = ~0U;
	w[1] = KAOS_CLASS_HELPER;
	w[2] = w[3] = w[4] = 0;
	w[5] = index + 1;
	w[6] = attempt;
	const kaos_sysret r = call(self().init, KAOS_INIT_CREATE_DOMAIN, 7);
	NEED(r.status == KAOS_OK, r.status);
	domain = r.r1 == KAOS_INIT_DONE ? words()[1] : 0;
	return r.r1;
}
uint64_t start_failed(const Start& s)
{
	words()[0] = s.index;
	words()[1] = 5;
	words()[2] = s.attempt;
	return call(self().init, KAOS_INIT_START_FAILED, 3).r1;
}
uint64_t service_state(uint64_t index, uint64_t& starts)
{
	words()[0] = index;
	const kaos_sysret r = call(self().init, KAOS_INIT_SERVICE, 1);
	starts = words()[3];
	return r.r1 == KAOS_INIT_DONE ? words()[0] : ~uint64_t{0};
}
void wait_state(uint64_t index, uint64_t state)
{
	uint64_t starts = 0;
	for (uint32_t i = 0; service_state(index, starts) != state; i++) {
		NEED(i < 1000, index);
		pause_ms(10);
	}
}
[[noreturn]] void die(uint64_t code)
{
	(void)kcall(KAOS_SYS_DOMAIN_KILL, self().startup.slot(KAOS_SLOT_DOMAIN), code);
	__builtin_trap();
}

#define VOLUME(name, more)                                                                         \
	"service " name "\n image /apps/" name "\n signature application/x-vnd.v-" name "\n" more

// It dies at each step in turn. Its services are domains without a thread, for which it speaks.
void volume()
{
	constexpr kstd::StrView kTable =
	    VOLUME("one", " ready 2\n") VOLUME("two", " needs one\n authority realtime\n");
	uint64_t life = 0;
	(void)service_state(0, life);
	if (life == 1) {
		NEED(extend("service one\n image one\n") == KAOS_INIT_BAD_TABLE, 0);
		NEED(extend(VOLUME("registrar", "")) == KAOS_INIT_BAD_TABLE, 0);
		NEED(extend(kTable) == KAOS_INIT_DONE, 0);
		(void)kcall(KAOS_SYS_SIGNAL_WAIT, self().control, KAOS_CONTROL_START);
		die(1); // nobody has taken it
	}
	Start s = take();
	NEED(s.index == 1 && s.attempt == life - 1, s.attempt);
	if (life == 2) {
		die(2); // taken, and nothing came of it
	}
	kaos_handle_t domain = 0, none = 0;
	if (life == 3) {
		NEED(create_for(1, 1, none) == KAOS_INIT_NOT_FOUND, 0); // an older attempt
		NEED(create_for(2, 1, none) == KAOS_INIT_NOT_FOUND, 0); // nobody asked for that one
		NEED(create_for(1, 2, domain) == KAOS_INIT_DONE, 0);
		NEED(create_for(1, 2, none) == KAOS_INIT_NOT_FOUND, 0); // it runs once
		die(3);                                                 // it will never be ready
	}
	// A launch that takes longer than `ready`.
	NEED(s.plain == 0, s.plain);
	pause_ms(2'500);
	NEED(create_for(1, s.attempt, none) == KAOS_INIT_NOT_FOUND, 0);
	const uint64_t late = s.attempt;
	s = take();
	NEED(s.index == 1 && s.attempt == late + 1 && s.plain == 1, s.attempt); // three failures
	NEED(create_for(1, late, none) == KAOS_INIT_NOT_FOUND, 0);
	NEED(create_for(1, s.attempt, domain) == KAOS_INIT_DONE, 0);
	kaos_domain_info d{};
	NEED(kcall(KAOS_SYS_DOMAIN_INFO, domain, reinterpret_cast<uint64_t>(&d)).status == KAOS_OK, 0);
	NEED(d.authorities == 0, d.authorities);
	kaos_handle_t badge = 0;
	uint64_t generation = 0;
	NEED(lookup("application/x-vnd.v-one", badge, generation) == KAOS_INIT_NOT_READY, 0);
	NEED(call(s.init, KAOS_INIT_READY).r1 == KAOS_INIT_DONE, 0);
	wait_state(1, KAOS_SERVICE_READY);
	NEED(lookup("application/x-vnd.v-one", badge, generation) == KAOS_INIT_DONE, 0);

	Start two = take(); // it needs the first one
	NEED(two.index == 2 && two.attempt == 1, two.index);
	NEED(start_failed(two) == KAOS_INIT_DONE, 0);
	two = take();
	NEED(two.index == 2 && two.attempt == 2, two.attempt);
	kaos_handle_t second = 0;
	NEED(create_for(2, 2, second) == KAOS_INIT_DONE, 0);
	NEED(kcall(KAOS_SYS_DOMAIN_INFO, second, reinterpret_cast<uint64_t>(&d)).status == KAOS_OK, 0);
	NEED(d.authorities == uint32_t{KAOS_AUTH_REALTIME}, d.authorities);
	NEED(call(two.init, KAOS_INIT_READY).r1 == KAOS_INIT_DONE, 0);
	wait_state(2, KAOS_SERVICE_READY);

	// The same table again changes nothing. Another: the first goes on, the second is told to stop.
	NEED(extend(kTable) == KAOS_INIT_DONE, 0);
	pause_ms(100);
	uint64_t starts = 0;
	NEED(service_state(1, starts) == KAOS_SERVICE_READY && starts == s.attempt, starts);
	NEED(extend(VOLUME("three", "") VOLUME("one", " ready 2\n")) == KAOS_INIT_DONE, 0);
	NEED((kcall(KAOS_SYS_SIGNAL_WAIT, two.control, KAOS_CONTROL_STOP).r1 & KAOS_CONTROL_STOP) != 0,
	     0);
	NEED(extend(kTable) == KAOS_INIT_NOT_READY, 0); // the one before is not done
	NEED(kcall(KAOS_SYS_DOMAIN_KILL, second, 0).status == KAOS_OK, 0);
	const Start three = take();
	NEED(three.index == 2 && three.attempt == two.attempt + 1, three.index); // never used twice
	NEED(service_state(1, starts) == KAOS_SERVICE_READY && starts == s.attempt, starts);
}

// The same words from a service that is not the registrar.
void volume_other()
{
	words()[0] = 0;
	NEED(call(self().init, KAOS_INIT_EXTEND, 1).r1 == KAOS_INIT_NOT_ALLOWED, 0);
	NEED(call(self().init, KAOS_INIT_TAKE_START).r1 == KAOS_INIT_NOT_ALLOWED, 0);
	NEED(call(self().init, KAOS_INIT_START_FAILED, 3).r1 == KAOS_INIT_NOT_ALLOWED, 0);
	kaos_handle_t none = 0;
	NEED(create_for(1, 1, none) == KAOS_INIT_NOT_ALLOWED, 0);
}

} // namespace

const Scenario kInitScenarios[] = {{"keep", keep},
                                   {"renew", renew},
                                   {"rights", rights},
                                   {"factory", factory},
                                   {"factory-other", factory_other},
                                   {"turn-off", turn_off},
                                   {"restart", restart},
                                   {"control", control},
                                   {"volume", volume},
                                   {"volume-other", volume_other},
                                   {nullptr, nullptr}};

} // namespace scenario
