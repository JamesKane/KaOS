// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The registrar in a system that `init` started, with its clients (LLD-03.4 §8).
#include "init_boot.hpp"

namespace {

using namespace kaos::hosttest;

std::string own() // the registrar, or the control's
{
	for (const char* const f : {"one-worker", "old-badge"}) {
		if (flaw(f)) {
			return std::string("registrar-") + f;
		}
	}
	return "registrar";
}
std::string registrar()
{
	return "service registrar\n\timage system/servers/" + own() +
	       "\n\tsignature application/x-vnd.kaos-registrar\n\tpolicy restart\n\tendpoint keep\n"
	       "\tfaults init\n\tauthority log realtime\n\tgrant domain-factory\n"
	       "\tneeds syslog_daemon loader\n";
}
std::string asker(const std::string& name, const std::string& arguments, const std::string& more)
{
	std::string t = service(name, arguments, more);
	const std::string from = "system/test/service";
	return t.replace(t.find(from), from.size(), "system/test/asker");
}
std::string client(const std::string& name, const std::string& arguments)
{
	return asker(name, arguments, once_long() + "\tneeds syslog_daemon registrar\n");
}
void run(kaos::ktest::Context& kt_, const std::string& more)
{
	Options o;
	o.bootfs = {"file system/servers/" + own() + " " + own() + " exec",
	            "file system/test/asker asker exec"};
	Boot b(Servers::syslog() + Servers::loader("\tneeds syslog_daemon\n") + registrar() + more, {},
	       false, {}, o);
	b.wait_log("init: t ended with code 0");
	CHECK(fine(b));
}
// The app_server's place, taken by a program of the test's.
std::string stand_in()
{
	std::string t = asker("app_server", "run=stand-in", "\tpolicy restart\n");
	const std::string from = "kaos-test-app_server";
	return t.replace(t.find(from), from.size(), "kaos-app_server");
}

} // namespace

KTEST_CASE(reg, lookup)
{
	run(kt_, client("t", "run=lookups run=limit"));
}
KTEST_CASE(reg, messages)
{
	run(kt_, client("t", "run=messages run=messages"));
}
// `init` keeps the endpoint: who calls while there is no registrar waits for the next one.
KTEST_CASE(reg, restart)
{
	run(kt_, client("t", "run=restart run=restart"));
}
// A service's badge is of its present life; and one that hangs holds up nobody who wants another.
KTEST_CASE(reg, renewed)
{
	run(kt_, stand_in() + client("t", "run=renewed"));
}
KTEST_CASE(reg, hanging)
{
	run(kt_, stand_in() + client("first", "run=takes") + client("t", "run=hanging"));
}
