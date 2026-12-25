// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `init` on the real kernel core (LLD-03.2 §8), with service tables of its own. The services are
// programs/service.cpp and the servers themselves.
#include "../host/support/fdt_builder.hpp"
#include "init_boot.hpp"

using namespace kaos::hosttest;

namespace {

Options command_line(const char* words)
{
	kaos::test::FdtBuilder b;
	b.begin("").u32s("#address-cells", {2}).u32s("#size-cells", {2});
	b.begin("chosen").str("bootargs", {words}).end();
	b.end();
	Options o;
	o.devicetree = b.finish();
	return o;
}

} // namespace

KTEST_CASE(init, services)
{
	Boot b(Servers::all() + service("t", "run=rights", once_long() + "\tneeds loader\n") +
	       service("other", "ready wait", "\tpolicy restart\n"));
	b.wait_log("scenario rights: ok");
	b.wait_log("other is ready");
	CHECK(fine(b));
}
KTEST_CASE(init, keep)
{
	Boot b(service("echo", "serve ready wait", "\tpolicy restart\n\tendpoint keep\n") +
	           service("t", "run=keep", once_long() + "\tneeds echo\n"),
	       program("init", "keep"));
	b.wait_log("scenario keep: ok");
	CHECK(count(b.log(), "echo ended with code 9") >= 2);
	CHECK(fine(b));
}
KTEST_CASE(init, renew)
{
	Boot b(Servers::loader() +
	       service("debug_server", "run=renew", once_long() + "\tneeds loader\n"));
	b.wait_log("scenario renew: ok");
	CHECK(fine(b));
}
KTEST_CASE(init, hung)
{
	// One that never gets ready, one that takes no call, one that does not hear STOP; the others
	// go on, and the way down is not longer than their times.
	Boot b(service("never", "deaf", "\tpolicy restart\n\tready 2\n") +
	       service("hangs", "ready deaf", "\tpolicy restart\n\tstop 1\n") +
	       service("other", "ready wait", "\tpolicy restart\n") +
	       service("registrar", "ready nap=20000 run=turn-off wait",
	               "\tpolicy restart\n\tneeds other\n"));
	b.wait_log("safe to turn off");
	const std::string log = b.log();
	CHECK(count(log, "never was not ready after 2 s: killed") >= 3);
	CHECK(log.find("never starts again in 1 s") != std::string::npos);
	CHECK(log.find("hangs did not stop in time: killed") != std::string::npos);
	CHECK(log.find("other did not stop") == std::string::npos);
	CHECK(b.kernel().resets == std::vector<uint32_t>{0});
	CHECK(fine(b));
}
KTEST_CASE(init, shutdown)
{
	// Each ends after all that need it: their last words are in that order.
	Boot b(service("d", "ready wait nap=70 exit=4", "\tpolicy restart\n\tneeds c\n") +
	           service("a", "ready wait nap=1 exit=1", "\tpolicy restart\n") +
	           service("c", "ready wait nap=50 exit=3", "\tpolicy restart\n\tneeds a b\n") +
	           service("b", "ready wait nap=30 exit=2", "\tpolicy restart\n\tneeds a\n") +
	           service("registrar", "ready run=restart wait", "\tpolicy restart\n\tneeds d\n"),
	       program("init", "stop-order"));
	b.wait_log("safe to turn off");
	const std::string log = b.log();
	size_t at = 0;
	for (const char* s : {"d ended with code 4", "c ended with code 3", "b ended with code 2",
	                      "a ended with code 1"}) {
		at = log.find(s, at);
		CHECK_MSG(at != std::string::npos, s);
	}
	CHECK(b.kernel().resets == std::vector<uint32_t>{1});
	CHECK(fine(b));
}
KTEST_CASE(init, power)
{
	// A board without the reset function: device_manager has to do it.
	Boot b(service("device_manager", "ready run=control nap=5", "\tpolicy critical\n") +
	           service("registrar", "ready run=restart wait",
	                   "\tpolicy restart\n\tneeds device_manager\n"),
	       program("init", "no-probe"), /*no_reset=*/true);
	b.wait_log("safe to turn off");
	CHECK(b.log().find("control 65") != std::string::npos); // STOP | RESET
	CHECK(b.kernel().resets.empty());
	CHECK(fine(b));
}
KTEST_CASE(init, off_is_reset)
{
	// kaos.off=reset: a board under test comes back (LLD-12.4 §4.4). Only the whole word counts.
	const std::string registrar =
	    service("registrar", "ready run=turn-off wait", "\tpolicy restart\n");
	struct Case {
		const char* words;
		uint32_t done;
	};
	for (const Case& c : {Case{"kaos.console=uart kaos.off=reset kaos.sd.uhs=0", 1},
	                      Case{"kaos.off=resets xkaos.off=reset kaos.off=", 0}}) {
		Boot b(registrar, program("init", "off-word"), false, {}, command_line(c.words));
		b.wait_log("safe to turn off");
		CHECK_MSG(b.kernel().resets == std::vector<uint32_t>{c.done}, c.words);
		CHECK(fine(b));
	}
}
KTEST_CASE(init, off_by_driver)
{
	// The same on a board whose reset is a driver's, as the RV2's: STOP | RESET, not POWER_OFF.
	Boot b(service("device_manager", "ready run=control nap=5", "\tpolicy critical\n") +
	           service("registrar", "ready run=turn-off wait",
	                   "\tpolicy restart\n\tneeds device_manager\n"),
	       {}, /*no_reset=*/true, {}, command_line("kaos.off=reset"));
	b.wait_log("safe to turn off");
	CHECK(b.log().find("control 65") != std::string::npos);
	CHECK(b.kernel().resets.empty());
	CHECK(fine(b));
}
KTEST_CASE(init, factory)
{
	Boot b(service("registrar", "run=factory",
	               once_long() + "\tgrant domain-factory\n\tmay-give log realtime\n"),
	       program("init", "authorities"));
	b.wait_log("scenario factory: ok");
	CHECK(fine(b));
}
KTEST_CASE(init, factory_share)
{
	Boot b(
	    service("t", "run=factory-other", once_long() + "\tgrant domain-factory\n") +
	    service("registrar", "run=factory",
		        once_long() + "\tneeds t\n" + "\tgrant domain-factory\n\tmay-give log realtime\n"));
	b.wait_log("scenario factory-other: ok");
	CHECK(fine(b));
}
KTEST_CASE(init, volume)
{
	// The registrar dies at each step of a start; a service of the volume still runs once.
	Boot b(service("registrar", "ready run=volume wait",
	               "\tpolicy restart\n\tgrant domain-factory\n\tmay-give log realtime\n"),
	       program("init", "any-attempt"));
	b.wait_log("scenario volume: ok");
	CHECK(fine(b));
}
KTEST_CASE(init, volume_other)
{
	Boot b(service("t", "run=volume-other", once_long() + "\tgrant domain-factory\n"));
	b.wait_log("scenario volume-other: ok");
	CHECK(fine(b));
}
KTEST_CASE(init, safe)
{
	// Three failures of a critical service in each profile.
	Boot b(service("vfs", "exit=7", "\tpolicy critical\n") +
	           service("app", "ready wait", "\tpolicy restart\n\tprofile normal\n"),
	       program("init", "count"));
	b.wait_log("KaOS cannot start: vfs: it ended with code 7");
	const std::string log = b.log();
	CHECK(log.find("vfs failed three times: the safe profile begins") != std::string::npos);
	CHECK(count(log, "vfs ended with code 7") == 6);
	CHECK(count(log, "app is ready") == 1);
	CHECK(fine(b));
}
KTEST_CASE(init, stand_in)
{
	// debug_server ends at each start. Launches go on, and a fault ends its team within a second.
	Boot b(Servers::syslog() + Servers::loader() +
	           service("debug_server", "exit=1", "\tpolicy restart\n\tendpoint keep\n") +
	           service("t", "run=launch-without",
	                   once_long() + "\tneeds loader syslog_daemon\n\tfaults debug_server\n"),
	       program("init", "stand-in"));
	b.wait_log("scenario launch-without: ok");
	CHECK(fine(b));
}
KTEST_CASE(init, no_answer)
{
	// Both run and never receive: a launch takes 4 s and no more.
	Boot b(service("syslog_daemon", "ready deaf", "\tpolicy restart\n\tendpoint keep\n") +
	       service("debug_server", "ready deaf", "\tpolicy restart\n\tendpoint keep\n") +
	       Servers::loader() +
	       service("t", "run=launch-hanging",
	               once_long() + "\tneeds loader syslog_daemon debug_server\n"));
	b.wait_log("scenario launch-hanging: ok");
	CHECK(fine(b));
}
KTEST_CASE(init, fuzz)
{
	Boot b(service("registrar", "run=fuzz-init", once_long()));
	b.wait_log("fuzz-init: ok");
	CHECK(fine(b));
}

KTEST_CASE(launch, rights)
{
	std::vector<std::string> other = program("service", "grant");
	other = other.empty() ? program("service", "record") : other;
	Boot b(Servers::loader() + service("t", "run=launch-rights", once_long() + "\tneeds loader\n"),
	       other);
	b.wait_log("scenario launch-rights: ok");
	CHECK(fine(b));
}
KTEST_CASE(launch, random)
{
	Boot b(Servers::loader() + service("t", "run=launch-random", once_long() + "\tneeds loader\n"),
	       program("service", "seed"));
	b.wait_log("scenario launch-random: ok");
	CHECK(fine(b));
}
KTEST_CASE(launch, sealed)
{
	Boot b(Servers::loader() + service("t", "run=launch-sealed", once_long() + "\tneeds loader\n"),
	       program("service", "seal"));
	b.wait_log("scenario launch-sealed: ok");
	CHECK(b.log().find("writes the block") != std::string::npos);
	CHECK(fine(b));
}
KTEST_CASE(launch, undo)
{
	Boot b(Servers::loader() + service("t", "run=launch-undo", once_long() + "\tneeds loader\n"),
	       {"service", flaw("no-unmap") ? "service-no-unmap" : "service-undo"});
	b.wait_log("scenario launch-undo: ok");
	CHECK(b.log().find("calls failed in turn") != std::string::npos);
	CHECK(fine(b));
}

KTEST_CASE(servers, loader)
{
	Boot b(Servers::loader() + service("t", "run=loader run=fuzz-loader run=loader",
	                                   once_long() + "\tneeds loader\n"),
	       program("loader", "length"));
	b.wait_log("t ended with code 0");
	CHECK(fine(b));
}
KTEST_CASE(servers, damaged)
{
	Boot b(Servers::loader() + service("t", "run=damaged", once_long() + "\tneeds loader\n"),
	       program("loader", "digest"), false, "system/test/damaged");
	b.wait_log("scenario damaged: ok");
	CHECK(fine(b));
}
KTEST_CASE(servers, log)
{
	Boot b(Servers::syslog() + service("t", "run=log-identity run=log-rate run=fuzz-syslog",
	                                   once_long() + "\tneeds syslog_daemon\n"),
	       flaw("read") ? program("syslog_daemon", "read") : program("syslog_daemon", "no-proof"));
	b.wait_log("t ended with code 0");
	const std::string log = b.log();
	// The child's name is its starter's first, and its line break is not one.
	CHECK(log.find(" error t/registrar[") != std::string::npos);
	CHECK(log.find("]: hello\\x0aKaOS: forged\n") != std::string::npos);
	CHECK(log.find(" error t: " + std::string(1000, 'x') + "\n") != std::string::npos ||
	      log.find("xxxx") != std::string::npos);
	CHECK(log.find(" error t: after") != std::string::npos);
	CHECK(fine(b));
}
KTEST_CASE(servers, debug)
{
	Boot b(Servers::all() + service("t", "run=badges run=storm run=fuzz-debug run=badges",
	                                once_long() + "\tneeds loader syslog_daemon debug_server\n"),
	       program("debug_server", "gone"));
	b.wait_log("t ended with code 0");
	CHECK(count(b.log(), "error debug_server: report of team") == 100);
	CHECK(count(b.log(), "debug_server ended") == 0);
	CHECK(fine(b));
}
KTEST_CASE(servers, debug_dies)
{
	// It ends with the first fault in its hands, and others in its queue: each of those teams ends,
	// and a team that starts later finds a server or its stand-in.
	std::string t = Servers::all();
	for (int i = 0; i < 8; i++) {
		t += service("c" + std::to_string(i), "crash",
		             once_long() +
		                 "\tneeds loader syslog_daemon debug_server\n\tfaults debug_server\n");
	}
	t += service("late", "nap=3000 crash", once_long() + "\tfaults debug_server\n");
	Boot b(t, {"debug_server", "debug_server-dies"});
	b.wait_log("late ended by ");
	for (int i = 0; i < 8; i++) {
		CHECK(b.log().find("c" + std::to_string(i) + " ended by ") != std::string::npos);
	}
	CHECK(b.log().find("debug_server ended with code 6") != std::string::npos);
	CHECK(fine(b));
}
