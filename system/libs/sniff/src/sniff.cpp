// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <algorithm>
#include <charconv>
#include <kaos/sniff/sniff.hpp>

namespace kaos::sniff {

namespace {

int hex_digit(char c)
{
	return c >= '0' && c <= '9'   ? c - '0'
	       : c >= 'a' && c <= 'f' ? c - 'a' + 10
	       : c >= 'A' && c <= 'F' ? c - 'A' + 10
	                              : -1;
}
uint8_t folded(uint8_t c)
{
	return c >= 'A' && c <= 'Z' ? uint8_t(c - 'A' + 'a') : c;
}

class Reader
{
  public:
	Reader(std::string_view text, Error& error) : text_(text), error_(error) {}

	bool rule(Rule& out)
	{
		if (text_.size() > kTextMax) {
			return bad("the rule is too long");
		}
		if (!priority(out.priority)) {
			return false;
		}
		blanks();
		while (at_ < text_.size()) {
			if (!group(out.groups.emplace_back())) {
				return false;
			}
			blanks();
		}
		return !out.groups.empty() || bad("a rule needs a pattern in parentheses");
	}

  private:
	bool bad(const char* text)
	{
		error_ = {.place = at_, .text = text};
		return false;
	}
	void blanks()
	{
		while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t' ||
		                              text_[at_] == '\n' || text_[at_] == '\r')) {
			at_++;
		}
	}
	bool take(char c)
	{
		blanks();
		if (at_ < text_.size() && text_[at_] == c) {
			at_++;
			return true;
		}
		return false;
	}
	bool flag()
	{
		blanks();
		if (text_.substr(at_, 2) == "-i") {
			at_ += 2;
			return true;
		}
		return false;
	}

	bool priority(double& out)
	{
		blanks();
		const char* const from = text_.data() + at_;
		const auto [end, e] = std::from_chars(from, text_.data() + text_.size(), out);
		if (e != std::errc() || !(out >= 0.0 && out <= 1.0)) {
			return bad("a rule begins with its priority, from 0.0 to 1.0");
		}
		at_ += size_t(end - from);
		return true;
	}

	bool number(uint32_t& out)
	{
		blanks();
		const char* const from = text_.data() + at_;
		const auto [end, e] = std::from_chars(from, text_.data() + text_.size(), out);
		if (e != std::errc() || out >= kReach) {
			return bad("a place is a number below 4096");
		}
		at_ += size_t(end - from);
		return true;
	}
	// `there`: whether there is one.
	bool range(uint32_t& from, uint32_t& to, bool& there)
	{
		there = take('[');
		if (!there) {
			return true;
		}
		if (!number(from)) {
			return false;
		}
		to = from;
		if (take(':') && !number(to)) {
			return false;
		}
		if (to < from) {
			return bad("a range ends before it begins");
		}
		return take(']') || bad("`]` is missing");
	}

	bool escape(char& out) // behind the backslash
	{
		if (at_ == text_.size()) {
			return bad("the text ends in an escape");
		}
		const char c = text_[at_++];
		if (c == 'x') {
			const int high = at_ < text_.size() ? hex_digit(text_[at_]) : -1;
			const int low = at_ + 1 < text_.size() ? hex_digit(text_[at_ + 1]) : -1;
			if (high < 0 || low < 0) {
				return bad("`\\x` needs two digits");
			}
			out = char(high * 16 + low);
			at_ += 2;
			return true;
		}
		if (c >= '0' && c <= '7') {
			uint32_t value = uint32_t(c - '0');
			for (uint32_t i = 0;
			     i < 2 && at_ < text_.size() && text_[at_] >= '0' && text_[at_] <= '7'; i++) {
				value = value * 8 + uint32_t(text_[at_++] - '0');
			}
			if (value > 255) {
				return bad("a byte is at most \\377");
			}
			out = char(value);
			return true;
		}
		constexpr std::string_view kNames = "abfnrtv", kValues = "\a\b\f\n\r\t\v";
		const size_t known = kNames.find(c);
		out = known != std::string_view::npos ? kValues[known] : c;
		return true;
	}
	bool bytes(std::string& out)
	{
		blanks();
		const char quote = at_ < text_.size() ? text_[at_] : '\0';
		if (quote == '"' || quote == '\'') {
			at_++;
			for (;;) {
				if (at_ == text_.size()) {
					return bad("the closing quote is missing");
				}
				char c = text_[at_++];
				if (c == quote) {
					break;
				}
				if (c == '\\' && !escape(c)) {
					return false;
				}
				out.push_back(c);
			}
		} else if (text_.substr(at_, 2) == "0x") {
			at_ += 2;
			while (at_ + 1 < text_.size() && hex_digit(text_[at_]) >= 0 &&
			       hex_digit(text_[at_ + 1]) >= 0) {
				out.push_back(char(hex_digit(text_[at_]) * 16 + hex_digit(text_[at_ + 1])));
				at_ += 2;
			}
			if (at_ < text_.size() && hex_digit(text_[at_]) >= 0) {
				return bad("a byte has two digits");
			}
		} else {
			return bad("bytes are in quotes, or begin with 0x");
		}
		return !out.empty() || bad("a pattern has one byte at least");
	}

	bool group(std::vector<Pattern>& out)
	{
		Pattern all;
		bool outside = false;
		if (!range(all.from, all.to, outside)) {
			return false;
		}
		if (!take('(')) {
			return bad("`(` is missing");
		}
		all.fold = flag();
		do {
			Pattern p = all;
			bool inside = false;
			if (!range(p.from, p.to, inside)) {
				return false;
			}
			if (inside && outside) {
				return bad("the group has a range already");
			}
			p.fold = flag() || p.fold;
			if (!bytes(p.bytes) || (take('&') && !bytes(p.mask))) {
				return false;
			}
			if (!p.mask.empty() && p.mask.size() != p.bytes.size()) {
				return bad("a mask is as long as its bytes");
			}
			work_ += (size_t{p.to} - p.from + 1) * p.bytes.size();
			if (++patterns_ > kPatternsMax || work_ > kWork) {
				return bad("the rule needs too much work");
			}
			out.push_back(std::move(p));
		} while (take('|'));
		return take(')') || bad("`)` or `|` is missing");
	}

	std::string_view text_;
	Error& error_;
	size_t at_ = 0, patterns_ = 0, work_ = 0;
};

bool at(const Pattern& p, std::span<const std::byte> start, size_t place)
{
	for (size_t i = 0; i < p.bytes.size(); i++) {
		const uint8_t mask = p.mask.empty() ? uint8_t{0xff} : uint8_t(p.mask[i]);
		uint8_t is = uint8_t(start[place + i]), wants = uint8_t(p.bytes[i]);
		if (p.fold) {
			is = folded(is);
			wants = folded(wants);
		}
		if ((is & mask) != (wants & mask)) {
			return false;
		}
	}
	return true;
}

bool matches(const Pattern& p, std::span<const std::byte> start)
{
#ifndef KAOS_SNIFF_FLAW_NO_END
	if (start.size() < p.bytes.size()) {
		return false;
	}
	const size_t last = std::min<size_t>(p.to, start.size() - p.bytes.size());
#else
	const size_t last = p.to;
#endif
	for (size_t place = p.from; place <= last; place++) {
		if (at(p, start, place)) {
			return true;
		}
	}
	return false;
}

} // namespace

bool parse(std::string_view text, Rule& out, Error& error)
{
	out = {};
	error = {};
	if (Reader(text, error).rule(out)) {
		return true;
	}
	out = {};
	return false;
}

bool matches(const Rule& rule, std::span<const std::byte> start)
{
	return !rule.groups.empty() && std::ranges::all_of(rule.groups, [&](const auto& group) {
		return std::ranges::any_of(group, [&](const Pattern& p) { return matches(p, start); });
	});
}

bool is_text(std::span<const std::byte> start)
{
	for (size_t i = 0; i < start.size();) {
		const auto c = uint8_t(start[i]);
		if (c < 0x80) {
			const bool control = c < 0x20 || c == 0x7f;
			if (control && c != '\t' && c != '\n' && c != '\r' && c != '\f' && c != 0x1b) {
				return false;
			}
			i++;
			continue;
		}
		const size_t more = c >= 0xc2 && c <= 0xdf   ? 1
		                    : c >= 0xe0 && c <= 0xef ? 2
		                    : c >= 0xf0 && c <= 0xf4 ? 3
		                                             : 0;
		if (more == 0) {
			return false;
		}
		for (size_t k = 1; k <= more; k++) {
			if (i + k == start.size()) {
				return true; // cut
			}
			const auto next = uint8_t(start[i + k]);
			const bool first = k == 1;
			if ((next & 0xc0) != 0x80 || (first && c == 0xe0 && next < 0xa0) ||
			    (first && c == 0xed && next > 0x9f) || (first && c == 0xf0 && next < 0x90) ||
			    (first && c == 0xf4 && next > 0x8f)) {
				return false;
			}
		}
		i += more + 1;
	}
	return !start.empty();
}

} // namespace kaos::sniff
