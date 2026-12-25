// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A date in words, as BQuery::PushDate() and a predicate's %…% have it (LLD-06.5 §4.3).
#pragma once

#include <ctime>
#include <string>
#include <string_view>

namespace BPrivate::Storage {

// Seconds since 1970, by the program's time zone:
//   a number;  `now`;
//   `today`, `yesterday`, `tomorrow`, `monday` … `sunday` (the last such day before today), or
//   `2026-12-24`: 0:00 of that day, or the time behind it (`yesterday 14:30`, `T14:30:05`);
//   `3 days ago`, `last week`: from now on back, in seconds, minutes, hours, days, weeks, months
//   or years. Capitals do not matter. False: it is none of these.
bool parse_date(std::string_view text, std::time_t now, std::time_t& out);

// A predicate with numbers for the `%…%` that are such dates in words, outside quotes. A `%` that
// is something else stays: a value may have one.
std::string with_dates(std::string_view predicate, std::time_t now);

} // namespace BPrivate::Storage
