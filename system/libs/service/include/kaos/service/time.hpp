// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `2026-12-23T14:02:11Z` (LLD-03.7 §3.2, §3.5).
#pragma once

#include <kaos/service/text.hpp>

namespace kaos::service {

struct Date {
	uint64_t year;
	uint32_t month, day; // from 1
};

// The proleptic Gregorian calendar; days since 1970-01-01, not before it.
constexpr Date date_of(uint64_t days)
{
	const uint64_t z = days + 719468; // from 0000-03-01
	const uint64_t era = z / 146097, in_era = z % 146097;
	const uint64_t y = (in_era - in_era / 1460 + in_era / 36524 - in_era / 146096) / 365;
	const auto in_year = static_cast<uint32_t>(in_era - (365 * y + y / 4 - y / 100));
	const uint32_t m = (5 * in_year + 2) / 153;
	const uint32_t month = m < 10 ? m + 3 : m - 9;
	return {.year = era * 400 + y + (month <= 2 ? 1 : 0),
	        .month = month,
	        .day = in_year - (153 * m + 2) / 5 + 1};
}

// Milliseconds only if there are any to write: 1000 leaves them out.
inline void write_utc(Text& out, uint64_t seconds, uint32_t ms = 1000)
{
	const Date d = date_of(seconds / 86400);
	const uint64_t s = seconds % 86400;
	out.number(d.year, 4) << "-";
	out.number(d.month, 2) << "-";
	out.number(d.day, 2) << "T";
	out.number(s / 3600, 2) << ":";
	out.number(s / 60 % 60, 2) << ":";
	out.number(s % 60, 2);
	if (ms < 1000) {
		out << ".";
		out.number(ms, 3);
	}
	out << "Z";
}

} // namespace kaos::service
