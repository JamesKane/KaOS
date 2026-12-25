// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Dates in words for BQuery (LLD-06.5 §4.3).
#include "private/dates.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <vector>

namespace BPrivate::Storage {

namespace {

bool digit(char c)
{
	return c >= '0' && c <= '9';
}

// All of `text` as a number that is not negative.
bool number(std::string_view text, int64_t& out)
{
	const auto r = std::from_chars(text.data(), text.data() + text.size(), out);
	return !text.empty() && digit(text[0]) && r.ec == std::errc() &&
	       r.ptr == text.data() + text.size();
}

// `count` numbers with `sign` between them.
template <size_t N>
bool parts(std::string_view text, char sign, std::array<int64_t, N>& out, size_t& count)
{
	for (count = 0; count < N;) {
		const size_t end = text.find(sign);
		if (!number(text.substr(0, end), out[count])) {
			return false;
		}
		count++;
		if (end == std::string_view::npos) {
			return true;
		}
		text.remove_prefix(end + 1);
	}
	return false;
}

bool time_of_day(std::string_view text, std::tm& day)
{
	std::array<int64_t, 3> t{};
	size_t count = 0;
	if (!parts(text, ':', t, count) || count < 2 || t[0] > 23 || t[1] > 59 || t[2] > 59) {
		return false;
	}
	day.tm_hour = int(t[0]);
	day.tm_min = int(t[1]);
	day.tm_sec = int(t[2]);
	return true;
}

bool to_time(std::tm& day, std::time_t& out)
{
	day.tm_isdst = -1; // the zone knows
	day.tm_wday = -1;  // mktime() sets it, unless it fails
	const std::time_t made = std::mktime(&day);
	if (made == std::time_t(-1) && day.tm_wday < 0) {
		return false;
	}
	out = made;
	return true;
}

// The first word is a day. `day`: that day at 0:00.
bool day_of(std::string_view word, std::tm& day)
{
	if (word == "today" || word == "yesterday" || word == "tomorrow") {
		day.tm_mday += word == "today" ? 0 : word == "tomorrow" ? 1 : -1;
		return true;
	}
	constexpr std::string_view kDays[] = {"sunday",   "monday", "tuesday", "wednesday",
	                                      "thursday", "friday", "saturday"};
	for (int i = 0; i < 7; i++) {
		if (word == kDays[i]) {
			const int back = (day.tm_wday - i + 7) % 7;
			day.tm_mday -= back == 0 ? 7 : back;
			return true;
		}
	}
	std::array<int64_t, 3> d{};
	size_t count = 0;
	if (!parts(word, '-', d, count) || count != 3 || d[0] < 1900 || d[0] > 9999 || d[1] < 1 ||
	    d[1] > 12 || d[2] < 1 || d[2] > 31) {
		return false;
	}
	day.tm_year = int(d[0]) - 1900;
	day.tm_mon = int(d[1]) - 1;
	day.tm_mday = int(d[2]);
	std::tm same = day;
	std::time_t made = 0;
	return to_time(same, made) && same.tm_mday == day.tm_mday; // there is no 30th of February
}

// `count` of a unit, back from now. Days and longer go by the calendar: the same time of the day.
bool back_by(int64_t count, std::string_view unit, std::time_t now, std::tm at, std::time_t& out)
{
	if (unit.ends_with('s')) {
		unit.remove_suffix(1);
	}
	if (count > 100'000) {
		return false;
	}
	const int n = int(count);
	if (unit == "second" || unit == "minute" || unit == "hour") {
		out = now - std::time_t{n} * (unit == "second" ? 1 : unit == "minute" ? 60 : 3600);
		return true;
	}
	if (unit == "day" || unit == "week") {
		at.tm_mday -= unit == "day" ? n : 7 * n;
	} else if (unit == "month") {
		at.tm_mon -= n;
	} else if (unit == "year") {
		at.tm_year -= n;
	} else {
		return false;
	}
	return to_time(at, out);
}

} // namespace

bool parse_date(std::string_view text, std::time_t now, std::time_t& out)
{
	std::string low;
	std::vector<std::string_view> words;
	for (const char c : text) {
		low += c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c == '\t' ? ' ' : c;
	}
	// `2026-12-24t14:30`: two words.
	if (low.size() > 10 && low[10] == 't' && digit(low[0]) && low[4] == '-') {
		low[10] = ' ';
	}
	for (size_t at = 0; at < low.size();) {
		const size_t end = std::min(low.find(' ', at), low.size());
		if (end != at) {
			words.push_back(std::string_view(low).substr(at, end - at));
		}
		at = end + 1;
	}
	int64_t count = 0;
	if (words.empty()) {
		return false;
	}
	if (words.size() == 1) {
		const bool below = words[0].starts_with('-');
		if (number(words[0].substr(below ? 1 : 0), count)) {
			out = std::time_t(below ? -count : count);
			return true;
		}
		if (words[0] == "now") {
			out = now;
			return true;
		}
	}
	std::tm at{};
	if (localtime_r(&now, &at) == nullptr) {
		return false;
	}
	if (words.size() == 3 && words[2] == "ago") {
		return number(words[0], count) && back_by(count, words[1], now, at, out);
	}
	if (words.size() == 2 && words[0] == "last") {
		return !words[1].ends_with('s') && back_by(1, words[1], now, at, out);
	}
	at.tm_hour = at.tm_min = at.tm_sec = 0;
	return words.size() <= 2 && day_of(words[0], at) &&
	       (words.size() == 1 || time_of_day(words[1], at)) && to_time(at, out);
}

std::string with_dates(std::string_view predicate, std::time_t now)
{
	std::string out;
	char quote = 0;
	for (size_t i = 0; i < predicate.size(); i++) {
		const char c = predicate[i];
		if (c == '\\' && i + 1 < predicate.size()) {
			out += c;
			out += predicate[++i];
			continue;
		}
		if (quote != 0) {
			quote = c == quote ? char(0) : quote;
		} else if (c == '"' || c == '\'') {
			quote = c;
		} else if (c == '%') {
			const size_t end = predicate.find('%', i + 1);
			const std::string_view words = end != std::string_view::npos
			                                   ? predicate.substr(i + 1, end - i - 1)
			                                   : std::string_view{};
			std::time_t made = 0;
			int64_t plain = 0;
			if (!number(words, plain) && parse_date(words, now, made)) {
				out += std::to_string(static_cast<long long>(made));
				i = end;
				continue;
			}
		}
		out += c;
	}
	return out;
}

} // namespace BPrivate::Storage
