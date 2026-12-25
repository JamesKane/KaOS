// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Dates in words for BQuery (LLD-06.5 §4.3): each form, over the change of the clocks, the ends of
// months and years, and texts that are no dates.
#include "../../../system/kits/storage/private/dates.hpp"

#include <cstdlib>
#include <kaos/ktest/ktest.hpp>
#include <random>

using BPrivate::Storage::parse_date;
using BPrivate::Storage::with_dates;

namespace {

void zone(const char* name)
{
	// NOLINTNEXTLINE(concurrency-mt-unsafe): the test has one thread
	(void)setenv("TZ", name, 1);
	tzset();
}
std::time_t at(int year, int month, int day, int hour = 0, int minute = 0, int second = 0)
{
	std::tm t{};
	t.tm_year = year - 1900;
	t.tm_mon = month - 1;
	t.tm_mday = day;
	t.tm_hour = hour;
	t.tm_min = minute;
	t.tm_sec = second;
	t.tm_isdst = -1;
	return std::mktime(&t);
}

} // namespace

KTEST_CASE(dates, words)
{
	// Rules as POSIX writes them, so that no file of zones is needed: the clocks go forward on
	// 29 March 2026 and back on 25 October 2026.
	zone("CET-1CEST,M3.5.0,M10.5.0/3");
	const std::time_t now = at(2026, 12, 24, 15, 30, 7); // a Thursday
	const auto is = [&](const char* text, std::time_t want, std::time_t from) {
		std::time_t got = 0;
		return parse_date(text, from, got) && got == want;
	};
	CHECK(is("0", 0, now) && is("1798761600", 1798761600, now) && is("-5", -5, now));
	CHECK(is("now", now, now) && is(" NOW ", now, now));
	CHECK(is("today", at(2026, 12, 24), now) && is("Yesterday", at(2026, 12, 23), now));
	CHECK(is("tomorrow 8:05", at(2026, 12, 25, 8, 5), now));
	CHECK(is("monday", at(2026, 12, 21), now) && is("friday", at(2026, 12, 18), now));
	CHECK(is("thursday", at(2026, 12, 17), now)); // the one before today
	CHECK(is("2024-02-29", at(2024, 2, 29), now));
	CHECK(is("2026-07-01 23:59:58", at(2026, 7, 1, 23, 59, 58), now));
	CHECK(is("2026-07-01T06:00", at(2026, 7, 1, 6), now));
	CHECK(is("90 seconds ago", now - 90, now) && is("1 hour ago", now - 3600, now));
	CHECK(is("3 days ago", at(2026, 12, 21, 15, 30, 7), now));
	CHECK(is("last week", at(2026, 12, 17, 15, 30, 7), now));
	CHECK(is("last month", at(2026, 11, 24, 15, 30, 7), now));
	CHECK(is("2 years ago", at(2024, 12, 24, 15, 30, 7), now));
	// Over the change of the clocks a day has 23 hours or 25.
	const std::time_t spring = at(2026, 3, 30, 12), autumn = at(2026, 10, 26, 12);
	CHECK(is("yesterday", at(2026, 3, 29), spring) && is("today", at(2026, 3, 30), spring));
	CHECK(at(2026, 3, 30) - at(2026, 3, 29) == std::time_t{23} * 3600);
	CHECK(is("1 day ago", spring - std::time_t{24} * 3600, spring));
	CHECK(is("2 days ago", spring - std::time_t{47} * 3600, spring));
	CHECK(is("2 days ago", autumn - std::time_t{49} * 3600, autumn));
	CHECK(is("yesterday", at(2026, 12, 31), at(2027, 1, 1, 0, 0, 1)));
	for (const char* const text : {"",
	                               " ",
	                               "some day",
	                               "yester",
	                               "2026-13-01",
	                               "2026-02-30",
	                               "2026-1",
	                               "2026-01-01-01",
	                               "today 24:00",
	                               "today 12",
	                               "today 12:60",
	                               "today 1:2:3:4",
	                               "days ago",
	                               "x days ago",
	                               "3 fortnights ago",
	                               "last",
	                               "last monday x",
	                               "12:30",
	                               "1 2",
	                               "-",
	                               "--5",
	                               "5-",
	                               "3 days",
	                               "999999999999999999999999",
	                               "999999999 years ago",
	                               "2026-01-01 today"}) {
		std::time_t got = 0;
		CHECK_MSG(!parse_date(text, now, got), text);
	}
}

KTEST_CASE(dates, predicate)
{
	zone("UTC0");
	const std::time_t now = at(2026, 12, 24, 15);
	const std::string day = std::to_string(static_cast<long long>(at(2026, 12, 23)));
	const std::string ago = std::to_string(static_cast<long long>(at(2026, 12, 21, 15)));
	CHECK(with_dates("last_modified > %yesterday%", now) == "last_modified > " + day);
	std::string both = "a>=";
	both.append(ago).append(" && b<").append(day);
	CHECK(with_dates("a>=%3 days ago% && b<%yesterday%", now) == both);
	// What is no date, or is quoted, stays as it is.
	for (const char* const text :
	     {"name == 100%", "name == \"%yesterday%\"", "name == '%today%'", "name == *%5%*",
	      "name == \\%yesterday%", "a == %what%", "", "%", "%%", "x == '%today"}) {
		CHECK_MSG(with_dates(text, now) == text, text);
	}
}

// Any text at all: no crash, and what is taken is one time.
KTEST_CASE(dates, any)
{
	zone("UTC0");
	std::mt19937_64 rng(kt_.seed);
	constexpr const char* kPieces[] = {"today", "last",  "ago", "3",  "-",  ":", " ",    "2026",
	                                   "12",    "month", "%",   "\\", "\"", "t", "days", "99999"};
	for (unsigned i = 0; i < 20'000; i++) {
		std::string text;
		for (unsigned n = unsigned(rng() % 8); n != 0; n--) {
			text += kPieces[rng() % std::size(kPieces)];
		}
		std::time_t a = 0, b = 0;
		const bool one = parse_date(text, 1'798'000'000, a),
		           two = parse_date(text, 1'798'000'000, b);
		CHECK(one == two && a == b);
		(void)with_dates(text, 1'798'000'000);
	}
}
