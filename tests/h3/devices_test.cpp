// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The device_manager and libdriver on the real kernel core (LLD-05.1 §8, LLD-05.2 §8, LLD-05.8 §8).
// The scenarios are in programs/service_devices.cpp, and the devices in devices_boot.hpp.
#include "devices_boot.hpp"

using namespace kaos::hosttest;

namespace {

constexpr const char* kClocks = "\tclass gpio\n\tprovides clocks gpio\n";

// `top` has a clock of `mid`, and `mid` one of `low`.
std::vector<FakeDevice> chain(std::vector<std::string> low, const std::string& low_extra = {},
                              std::vector<std::string> mid = {"class=8", "uses"})
{
	return {
	    {.name = "top", .page = 2, .words = {"class=8"}, .clocks = {{1, 1}}, .extra = kClocks},
	    {.name = "mid", .page = 1, .words = std::move(mid), .clocks = {{0, 1}}, .extra = kClocks},
	    {.name = "low", .page = 0, .words = std::move(low), .extra = kClocks + low_extra}};
}
// `b` and `c` have clocks of `a`.
std::vector<FakeDevice> pair(uint32_t b_clock, uint32_t c_clock)
{
	return {
	    {.name = "a", .page = 0, .words = {"class=8"}, .extra = kClocks},
	    {.name = "b", .page = 1, .words = {"class=8"}, .clocks = {{0, b_clock}}, .extra = kClocks},
	    {.name = "c", .page = 2, .words = {"class=8"}, .clocks = {{0, c_clock}}, .extra = kClocks}};
}
constexpr const char* kDisk = "\tclass block\n\tdma yes\n";

} // namespace

KTEST_CASE(manager, restart)
{
	std::vector<FakeDevice> d = pair(1, 1);
	d[2].clocks = {{1, 1}}; // `c` needs `b`
	DeviceBoot b(d, DeviceBoot::client("restart-driver"),
	             {{"device_manager", "no-count"}, {"device_manager", "gone-not-ready"}});
	CHECK(b.passes("restart-driver"));
}
KTEST_CASE(manager, refeed)
{
	std::vector<FakeDevice> d = pair(3, 1);
	d.pop_back();
	DeviceBoot b(d, DeviceBoot::client("refeed"), {{"device_manager", "no-feed"}});
	CHECK(b.passes("refeed"));
}
KTEST_CASE(manager, slow_provider)
{
	DeviceBoot b(chain({"class=8", "slow=25000"}, "\tattach 60\n"),
	             DeviceBoot::client("slow-provider"), {{"fake", "waits"}});
	CHECK(b.passes("slow-provider"));
}
KTEST_CASE(manager, hang)
{
	DeviceBoot b(chain({"class=8", "hangs=1"}), DeviceBoot::client("hang"));
	CHECK(b.passes("hang"));
}
KTEST_CASE(manager, hang_below)
{
	DeviceBoot b(chain({"class=8", "hangs-rate=1"}), DeviceBoot::client("hang"),
	             {{"device_manager", "kills-called"}});
	CHECK(b.passes("hang"));
}
KTEST_CASE(manager, hang_unseen)
{
	DeviceBoot b(chain({"class=8"}), DeviceBoot::client("hang-unseen"));
	CHECK(b.passes("hang-unseen"));
}
KTEST_CASE(manager, ready)
{
	DeviceBoot b({{.name = "disk",
	               .words = {"slow-first=70000"},
	               .extra = std::string(kDisk) + "\tattach 60\n"}},
	             DeviceBoot::client("ready-late"), {{"device_manager", "no-ready-max"}});
	b.host().wait_log("scenario ready-late: ok");
	CHECK(b.host().log().find("device_manager was not ready") == std::string::npos);
	CHECK(b.ends());
}
KTEST_CASE(manager, classes)
{
	DeviceBoot b({{.name = "disk", .page = 0, .words = {"class=1"}, .extra = kDisk},
	              {.name = "net", .page = 1, .words = {"class=2"}, .extra = "\tclass network\n"}},
	             DeviceBoot::client("classes", "net_server"), {{"device_manager", "classes"}});
	CHECK(b.passes("classes"));
}
KTEST_CASE(manager, stale)
{
	DeviceBoot b({{.name = "disk", .words = {"class=1", "nodes=2"}, .extra = kDisk}},
	             DeviceBoot::client("stale"), {{"fake", "stale"}});
	CHECK(b.passes("stale"));
}
KTEST_CASE(manager, adopt)
{
	DeviceBoot b(pair(1, 1), DeviceBoot::client("adopt"), {{"device_manager", "no-adopt"}});
	CHECK(b.passes("adopt"));
}
KTEST_CASE(manager, badge)
{
	DeviceBoot b({{.name = "disk", .page = 0, .words = {"class=1", "nodes=2"}, .extra = kDisk},
	              {.name = "poor", .page = 1, .words = {"class=8", "access=1"}, .extra = kClocks}},
	             DeviceBoot::client("badge"), {{"fake", "access"}});
	CHECK(b.passes("badge"));
}
KTEST_CASE(manager, names)
{
	DeviceBoot b(
	    {{.name = "x", .page = 0, .words = {"class=8", "slow-first=500"}, .extra = kClocks},
		 {.name = "x", .page = 1, .words = {"class=8"}, .extra = kClocks, .disabled = true},
		 {.name = "x", .page = 2, .words = {"class=8"}, .extra = kClocks}},
	    DeviceBoot::client("names"), {{"device_manager", "names"}});
	CHECK(b.passes("names"));
}
KTEST_CASE(manager, stop)
{
	// Each ends after all that take from it; `mid` does not listen.
	std::vector<FakeDevice> d = chain({"class=8"}, {}, {"class=8", "deaf"});
	d[0].words.emplace_back("stops-in=500");
	DeviceBoot b(d,
	             service("registrar", "ready run=all-up run=turn-off wait",
	                     "\tpolicy restart\n\tneeds device_manager\n"),
	             {{"device_manager", "stop-all"}});
	b.host().wait_log("safe to turn off");
	const std::vector<FakeBoard::Note> want = {{0, fake::kNoteStart},
	                                           {1, fake::kNoteStart},
	                                           {2, fake::kNoteStart},
	                                           {2, fake::kNoteStop},
	                                           {0, fake::kNoteStop}};
	CHECK_MSG(b.board().notes() == want, "the order of the ends");
	CHECK(b.host().log().find("device_manager did not stop") == std::string::npos);
	CHECK(b.ends());
}
KTEST_CASE(manager, power)
{
	// The firmware cannot reset the machine (D-129): `mid` does, and `low`, which it needs, lives.
	std::vector<FakeDevice> d = chain({"class=8"});
	d[1].extra = "\tclass gpio\n\tprovides clocks reset power-off\n";
	DeviceBoot b(d,
	             service("registrar", "ready run=all-up run=restart wait",
	                     "\tpolicy restart\n\tneeds device_manager\n"),
	             {}, {}, /*no_reset=*/true);
	b.host().wait_log("safe to turn off");
	const std::vector<FakeBoard::Note> want = {
	    {0, fake::kNoteStart}, {1, fake::kNoteStart}, {2, fake::kNoteStart}, {2, fake::kNoteStop},
	    {1, fake::kNoteReset}, {1, fake::kNoteStop},  {0, fake::kNoteStop}}; // for it did not work
	CHECK(b.board().notes() == want);
	CHECK(b.host().kernel().resets.empty());
	CHECK(b.ends());
}
KTEST_CASE(manager, loader_dies)
{
	DeviceBoot b({{.name = "a", .words = {"slow-first=300", "dies=1"}, .extra = kClocks}},
	             DeviceBoot::client("loader-dies", "debug_server"));
	CHECK(b.passes("loader-dies"));
}
KTEST_CASE(manager, ends)
{
	// Twice, while the device runs. The next one starts a driver, which stops it, and every page is
	// back in the end.
	DeviceBoot b({{.name = "disk", .words = {"class=1", "runs"}, .extra = kDisk}},
	             DeviceBoot::client("end-manager", "debug_server"));
	CHECK(b.passes("end-manager"));
}
KTEST_CASE(manager, time)
{
	DeviceBoot b({{.name = "clock", .extra = "\tprovides time\n"}},
	             DeviceBoot::client("clock-set"));
	CHECK(b.passes("clock-set"));
}

namespace {

std::vector<FakeDevice> streams()
{
	return {
	    {.name = "plain", .page = 0, .words = {"class=8"}, .extra = "\tclass gpio\n\tdma yes\n"},
	    {.name = "strange",
		 .page = 1,
		 .words = {"class=8"},
		 .extra = "\tclass gpio\n\tdma yes\n",
		 .coherent = false}};
}

} // namespace

KTEST_CASE(driver, shared)
{
	Options o;
	o.svpbmt = true;
	o.noncoherent = (fake::kFirstPage + 4096) >> 12;
	DeviceBoot b(streams(), DeviceBoot::client("shared"), {{"fake", "cached-ring"}}, o);
	CHECK(b.passes("shared"));
}
KTEST_CASE(driver, shared_without)
{
	Options o;
	o.noncoherent = (fake::kFirstPage + 4096) >> 12;
	DeviceBoot b(streams(), DeviceBoot::client("shared-without"), {}, o);
	CHECK(b.passes("shared-without"));
}
KTEST_CASE(driver, life)
{
	DeviceBoot b({{.name = "dev",
	               .words = {"class=8", "every-call"},
	               .extra = "\tclass gpio\n\tdma yes\n\tattach 60\n"}},
	             DeviceBoot::client("life"), {{"fake", "no-stop"}});
	CHECK(b.passes("life"));
}
KTEST_CASE(driver, quiet)
{
	DeviceBoot b({{.name = "dev", .words = {"class=8"}, .extra = "\tclass gpio\n\tdma yes\n"}},
	             DeviceBoot::client("quiet"), {{"fake", "proved-anyway"}});
	b.board().sticks = true;
	CHECK(b.passes("quiet"));
}
KTEST_CASE(driver, peer)
{
	std::vector<FakeDevice> d = pair(3, 1);
	d.pop_back();
	d[0].words.emplace_back("ends-in=1");
	DeviceBoot b(d, DeviceBoot::client("peer"), {{"fake", "no-second-try"}});
	CHECK(b.passes("peer"));
}
KTEST_CASE(provider, events)
{
	DeviceBoot b(
	    {{.name = "a", .page = 0, .words = {"class=8"}, .extra = kClocks, .line = true},
		 {.name = "b", .page = 1, .words = {"class=8", "card"}, .extra = kClocks, .card = 0}},
	    DeviceBoot::client("events"), {{"fake", "events-lost"}});
	CHECK(b.passes("events"));
}
