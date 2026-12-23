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

} // namespace

const Scenario kInitScenarios[] = {{"keep", keep},
                                   {"renew", renew},
                                   {"rights", rights},
                                   {"factory", factory},
                                   {"factory-other", factory_other},
                                   {"turn-off", turn_off},
                                   {"restart", restart},
                                   {"control", control},
                                   {nullptr, nullptr}};

} // namespace scenario
