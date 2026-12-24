// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The file protocol between teams on the real kernel core (LLD-06.2 §8): the server library's
// transport and the client library's session. The teams are programs/service_files.cpp.
#include "init_boot.hpp"

using namespace kaos::hosttest;

namespace {

std::string table(const std::string& scenario)
{
	return service("fs", "ready run=files-serve", "\tpolicy restart\n\tendpoint keep\n") +
	       service("t", "run=" + scenario, once_long() + "\tneeds fs\n");
}

} // namespace

KTEST_CASE(fs, rings)
{
	Boot b(table("files-rings"));
	b.wait_log("t ended with code 0");
	CHECK(count(b.log(), "fs ended") == 0);
	CHECK(fine(b));
}
// A client that writes rubbish in its cursors, slots and areas hurts itself alone.
KTEST_CASE(fs, rubbish)
{
	Boot b(table("files-rubbish"), program("service", "slot-twice"));
	b.wait_log("t ended with code 0");
	CHECK_MSG(count(b.log(), "fs ended") == 0, "the server ended");
	CHECK(fine(b));
}
// The server ends four times: fids and badges go on, rings are opened again.
KTEST_CASE(fs, restart)
{
	Boot b(table("files-restart"));
	b.wait_log("t ended with code 0");
	CHECK(count(b.log(), "fs ended with code 9") == 4);
	CHECK(fine(b));
}
