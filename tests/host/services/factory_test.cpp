// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `init.pressure` (LLD-03.2 §4.7, §8): whom `init` ends when memory is short, and what the factory
// forgets.
#include "init/factory.hpp"

#include <kaos/ktest/ktest.hpp>
#include <map>
#include <memory>
#include <vector>

using namespace kaos::init;

namespace {

struct Kernel {
	std::map<kaos_handle_t, kaos_domain_info> domains;
	std::vector<kaos_handle_t> killed, closed;

	bool info(kaos_handle_t h, kaos_domain_info& out) const
	{
		const auto at = domains.find(h);
		if (at != domains.end()) {
			out = at->second;
		}
		return at != domains.end();
	}
	void kill(kaos_handle_t h, std::uint64_t /*code*/)
	{
		killed.push_back(h);
		domains[h].state = KAOS_DOMAIN_DEAD;
	}
	void close(kaos_handle_t h) { closed.push_back(h); }
};

struct World {
	Kernel kernel;
	std::unique_ptr<Factory<Kernel>> factory = std::make_unique<Factory<Kernel>>(kernel);

	void add(kaos_koid_t koid, std::uint8_t kind, std::uint64_t frames, std::uint32_t threads = 1)
	{
		kaos_domain_info i{};
		i.state = KAOS_DOMAIN_LIVE;
		i.live_threads = threads;
		i.frames_used = frames;
		kernel.domains[koid] = i;
		Record r;
		r.koid = koid;
		r.domain = koid;
		r.kind = kind;
		(void)factory->add(r);
	}
	kaos_koid_t victim()
	{
		std::uint64_t frames = 0;
		const Record* const r = factory->victim(frames);
		return r != nullptr ? r->koid : 0;
	}
};

} // namespace

KTEST_CASE(init_pressure, victim)
{
	World w;
	CHECK(w.victim() == 0);
	w.add(1, KAOS_CLASS_HELPER, 9000); // a service's, never
	CHECK(w.victim() == 0);
	w.add(2, KAOS_CLASS_TOOL, 500);
	CHECK(w.victim() == 2);
	w.add(3, KAOS_CLASS_APPLICATION, 100);
	w.add(4, KAOS_CLASS_APPLICATION, 300);
	w.add(5, KAOS_CLASS_APPLICATION, 200);
	CHECK(w.victim() == 4); // the largest of its class
	w.add(6, KAOS_CLASS_BACKGROUND, 1);
	CHECK(w.victim() == 6); // before every application
	w.kernel.domains[6].state = KAOS_DOMAIN_DEAD;
	CHECK(w.victim() == 4);
}
KTEST_CASE(init_pressure, forgets)
{
	World w;
	w.add(10, KAOS_CLASS_APPLICATION, 1);
	w.add(11, KAOS_CLASS_APPLICATION, 1, 0); // no thread yet
	w.add(12, KAOS_CLASS_APPLICATION, 1);
	w.kernel.domains[12].state = KAOS_DOMAIN_DEAD;
	for (std::uint32_t i = 0; i < Factory<Kernel>::kDomainsMax; i++) {
		CHECK(w.factory->room(true, 0, Factory<Kernel>::kThreadWait - 1));
	}
	CHECK(w.factory->count() == 2 && w.kernel.closed == std::vector<kaos_handle_t>{12});
	for (std::uint32_t i = 0; i < Factory<Kernel>::kDomainsMax; i++) {
		CHECK(w.factory->room(true, 0, Factory<Kernel>::kThreadWait));
	}
	CHECK(w.factory->count() == 1 && w.kernel.killed == std::vector<kaos_handle_t>{11});
	CHECK(!w.factory->kill_all()); // it still ends
	CHECK(w.factory->kill_all());
}
