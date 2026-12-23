// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `init.table` (LLD-03.2 §8): every key, and every error with its line.
#include <cstring>
#include <kaos/ktest/ktest.hpp>
#include <kaos/servicetable/servicetable.hpp>
#include <string>

using namespace kaos::servicetable;

namespace {

struct Table {
	Entry entries[kServicesMax];
	uint32_t count = 0;
	Error error;
	bool read(const std::string& text, Origin origin = Origin::Boot)
	{
		return parse({text.data(), text.size()}, origin, entries, count, error);
	}
};

const char* const kAll = "# a comment\n"
                         "service log\n"
                         "\timage      system/servers/log\n"
                         "\tsignature  application/x-vnd.kaos-log\n"
                         "\tauthority  log fixed_high\n"
                         "\tgrant      log-ring   # here too\n"
                         "\tuses       disk\n"
                         "\tendpoint   keep\n"
                         "\tfaults     init\n"
                         "\n"
                         "service disk\r\n"
                         "\timage      system/servers/disk\n"
                         "\tsignature  application/x-vnd.kaos-disk\n"
                         "\tpolicy     critical\n"
                         "\tneeds      log\n"
                         "\tmay-give   realtime mint_exec\n"
                         "\tready      30\n"
                         "\tstop       5\n"
                         "\treserve    3%\n"
                         "\tlimit      64M\n"
                         "\tobjects    4000\n"
                         "\tprofile    normal\n"
                         "\targ        --one\n"
                         "\targ        two words#here\n";

} // namespace

KTEST_CASE(servicetable, every_key)
{
	Table t;
	const std::string text = kAll;
	CHECK(t.read(text));
	REQUIRE(t.count == 2);
	const Entry &log = t.entries[0], &disk = t.entries[1];
	CHECK(log.name == "log" && log.image == "system/servers/log" && log.line == 2);
	CHECK(log.signature == "application/x-vnd.kaos-log");
	CHECK(log.authority == (kLog | kFixedHigh) && log.grants == kLogRing && log.may_give == 0);
	CHECK(log.uses == 2 && log.needs == 0);
	CHECK(log.endpoint == Endpoint::Keep && log.faults == Faults::Init);
	CHECK(log.policy == Policy::Restart && log.profile == Profile::Both);
	CHECK(log.ready == kReadyDefault && log.stop == kStopDefault && log.arg_count == 0);
	CHECK(disk.needs == 1 && disk.policy == Policy::Critical && disk.endpoint == Endpoint::New);
	CHECK(disk.faults == Faults::DebugServer && disk.profile == Profile::Normal);
	CHECK(disk.may_give == (kRealtime | kMintExec) && disk.ready == 30 && disk.stop == 5);
	CHECK(disk.reserve.percent && disk.reserve.value == 3);
	CHECK(!disk.limit.percent && disk.limit.value == uint64_t{64} << 20 && disk.objects == 4000);
	REQUIRE(disk.arg_count == 2);
	CHECK(disk.args[0] == "--one" && disk.args[1] == "two words#here");
	CHECK(std::strcmp(grant_name(5), "domain-factory") == 0);
}

KTEST_CASE(servicetable, volume)
{
	Table t;
	const std::string boot = kAll;
	REQUIRE(t.read(boot));
	const std::string text = "service app\n\timage /system/servers/app\n\tsignature a/app\n"
	                         "\tneeds disk\n\tauthority realtime\n";
	CHECK(t.read(text, Origin::Volume));
	REQUIRE(t.count == 3);
	CHECK(t.entries[2].needs == 2 && t.entries[2].profile == Profile::Normal);
	CHECK(t.entries[2].origin == Origin::Volume);
	// A wrong one changes nothing.
	const std::string wrong = "service b\n\timage /b\n\tsignature a/b\n\tpolicy critical\n";
	CHECK(!t.read(wrong, Origin::Volume));
	CHECK(t.count == 3 && t.error.line == 4);
}

KTEST_CASE(servicetable, errors)
{
	const std::string a = "service a\n image a\n signature a/a\n"; // 3 lines
	const std::string b = "service b\n image b\n signature a/b\n";
	const struct {
		std::string text;
		uint32_t line;
		const char* what;
		Origin origin = Origin::Boot;
	} wrong[] = {
	    {"image a\n", 1, "before the first"},
	    {a + " colour red\n", 4, "unknown key"},
	    {a + " image c\n", 4, "twice"},
	    {a + " policy\n", 4, "without a value"},
	    {a + " policy often\n", 4, "no such value"},
	    {a + " authority log root\n", 4, "no such value"},
	    {a + " ready 0\n", 4, "seconds"},
	    {a + " stop 3601\n", 4, "seconds"},
	    {a + " limit 101%\n", 4, "amount"},
	    {a + " limit 99999999999999999999\n", 4, "amount"},
	    {a + " limit 18446744073709551615G\n", 4, "amount"},
	    {a + " reserve M\n", 4, "amount"},
	    {a + " objects -1\n", 4, "count"},
	    {a + " needs c\n", 4, "no service has that name"},
	    {a + " uses a\n", 4, "names itself"},
	    {a + a, 4, "there already"},
	    {a + "service b\n image b\n signature a/a\n", 4, "that signature"},
	    {"service a\n signature a/a\n", 1, "without an `image`"},
	    {"service a\n image a\n" + b, 1, "without a `signature`"},
	    {"service\n", 1, "one name"},
	    {"service a b\n", 1, "one name"},
	    {"service 01234567890123456789012345678901\n", 1, "one name"},
	    {"service a\n image /a\n", 2, "no `/` first"},
	    {"service a\n image a b\n", 2, "one name"},
	    {a + " arg \x1b[2J\n", 4, "printable"},
	    {a + " needs b\n" + b + " needs a\n", 1, "circle"},
	    {a + " needs b\n" + b + " profile normal\n", 4, "profile"},
	    {a + " needs b\n" + b + " endpoint none\n", 4, "no endpoint"},
	    {"service a\n image a\n", 2, "is a path", Origin::Volume},
	    {"service a\n grant bootfs\n", 2, "may not have", Origin::Volume},
	    {"service a\n may-give log\n", 2, "may not have", Origin::Volume},
	    {"service a\n faults init\n", 2, "may not have", Origin::Volume},
	    {"service a\n endpoint keep\n", 2, "may not have", Origin::Volume},
	    {"service a\n authority fixed_high\n", 2, "`realtime` alone", Origin::Volume},
	};
	for (const auto& w : wrong) {
		Table t;
		const bool ok = !t.read(w.text, w.origin) && t.error.line == w.line &&
		                std::strstr(t.error.text, w.what) != nullptr && t.count == 0;
		if (!ok) {
			std::printf("line %u, %s: %u %s\n", w.line, w.what, t.error.line,
			            t.error.text != nullptr ? t.error.text : "accepted");
		}
		CHECK(ok);
	}
	std::string many;
	for (uint32_t i = 0; i <= kServicesMax; i++) {
		const std::string n = std::to_string(i);
		many.append("service s")
		    .append(n)
		    .append("\n image ")
		    .append(n)
		    .append("\n signature a/")
		    .append(n)
		    .append("\n");
	}
	Table t;
	CHECK(!t.read(many) && t.error.line == 3 * kServicesMax + 1);
}

KTEST_CASE(servicetable, cycle)
{
	Table t;
	const std::string text = "service a\n image a\n signature a/a\n needs c\n"
	                         "service b\n image b\n signature a/b\n needs a\n"
	                         "service c\n image c\n signature a/c\n needs b\n";
	CHECK(!t.read(text)); // a circle of three
}
