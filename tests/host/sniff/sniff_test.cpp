// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/ktest/ktest.hpp>
#include <kaos/sniff/sniff.hpp>

using namespace kaos::sniff;

namespace {

std::span<const std::byte> bytes(std::string_view text)
{
	return std::as_bytes(std::span(text.data(), text.size()));
}
bool says(std::string_view rule, std::string_view file)
{
	Rule r;
	Error e;
	return parse(rule, r, e) && matches(r, bytes(file));
}
// Where the error is, or -1 for a good rule.
int wrong(std::string_view rule)
{
	Rule r;
	Error e;
	return parse(rule, r, e) ? -1 : e.text == nullptr || !r.groups.empty() ? -2 : int(e.place);
}

} // namespace

KTEST_CASE(sniff, rules)
{
	Rule r;
	Error e;
	CHECK(parse("0.8 [0:64] (-i \"<html\" | \"<!doctype html\")", r, e));
	CHECK(r.priority == 0.8 && r.groups.size() == 1 && r.groups[0].size() == 2);
	CHECK(r.groups[0][1].to == 64 && r.groups[0][1].fold);
	CHECK(says("0.8 [0:64] (-i \"<html\")", "\n\n <HTML lang=en>"));
	CHECK(!says("0.8 [0:64] (\"<html\")", "\n\n <HTML lang=en>"));
	CHECK(!says("0.8 (-i '<html')", "\n <html>")); // no range: the start alone
	CHECK(says("1.0 (\"RIFF\") ([8] \"WAVE\" | [8]'AVI ')", "RIFF\x01\x02\x03\x04"
	                                                        "AVI LIST"));
	CHECK(!says("1.0 (\"RIFF\") ([8] \"WAVE\")", "RIFF\x01\x02\x03\x04"
	                                             "AVI LIST"));
	CHECK(says("0.5 (0xffd8 & 0xfff0)", "\xff\xdf"));
	CHECK(!says("0.5 (0xffd8 & 0xfff0)", "\xff\xcf"));
	CHECK(says("0.5 ('a\\n\\x00\\101')", std::string_view("a\n\0A", 4)));
	CHECK(says("1 ('it\\'s')", "it's"));
}

KTEST_CASE(sniff, ends)
{
	CHECK(!says("1 ('abcd')", "abc"));
	CHECK(!says("1 ('a')", ""));
	CHECK(says("1 [0:4000] ('yz')", "xyz"));
	CHECK(!says("1 [2:4000] ('yz')", "xyz"));
	CHECK(says("1 [1:1] ('yz')", "xyz"));
	CHECK(!says("1 [4000] ('z')", "xyz"));
}

KTEST_CASE(sniff, errors)
{
	CHECK(wrong("") == 0);
	CHECK(wrong("1.1 ('a')") == 0);
	CHECK(wrong("-0.1 ('a')") == 0);
	CHECK(wrong("nan ('a')") == 0);
	CHECK(wrong("0.5") == 3);
	CHECK(wrong("0.5 'a'") == 4);
	CHECK(wrong("0.5 ()") == 5);
	CHECK(wrong("0.5 ('')") == 7);
	CHECK(wrong("0.5 ('a'") == 8);
	CHECK(wrong("0.5 ('a)") == 8);
	CHECK(wrong("0.5 ('a' & 'bc')") == 15);
	CHECK(wrong("0.5 [4:2] ('a')") == 8);
	CHECK(wrong("0.5 [4096] ('a')") == 5);
	CHECK(wrong("0.5 [99999999999] ('a')") == 5);
	CHECK(wrong("0.5 [1] ([2] 'a')") == 12);
	CHECK(wrong("0.5 (0xabc)") == 9);
	CHECK(wrong("0.5 ('\\400')") >= 0);
	CHECK(wrong("0.5 ('\\xg0')") >= 0);
	CHECK(wrong("0.5 ('a') b") == 10);
}

// What a rule may cost is known when it is read.
KTEST_CASE(sniff, bounds)
{
	const std::string long_one(1000, 'a');
	CHECK(wrong("1 [0:4000] ('" + long_one + "')") >= 0);
	std::string many = "1 ('a'";
	for (size_t i = 1; i < kPatternsMax; i++) {
		many += "|'a'";
	}
	CHECK(wrong(many + ")") == -1);
	CHECK(wrong(many + "|'a')") >= 0);
	CHECK(wrong("1 ('" + std::string(kTextMax, 'a') + "')") == 0);
}

KTEST_CASE(sniff, text)
{
	const auto text = [](std::string_view s) { return is_text(bytes(s)); };
	CHECK(text("a line\n\tand another\r\n"));
	CHECK(text("gr\xc3\xbc\xc3\x9f"));
	CHECK(text("cut \xe2\x82"));
	CHECK(!text(""));
	CHECK(!text(std::string_view("a\0b", 3)));
	CHECK(!text("\xff\xfe"));
	CHECK(!text("\xc0\x80"));         // longer than it needs to be
	CHECK(!text("\xed\xa0\x80"));     // half a surrogate pair
	CHECK(!text("\xf4\x90\x80\x80")); // beyond Unicode
}
