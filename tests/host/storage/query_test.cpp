// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// lib/query on the host (LLD-06.5 §8): `query.parse` with the forms that BeOS's and Haiku's
// documentation show and each error's place, the types of §4.3, the patterns of §4.4 with
// `query.fold`'s names, and the plan's ranges.
#include <cstring>
#include <kaos/kfs/key.hpp>
#include <kaos/ktest/ktest.hpp>
#include <kaos/query/query.hpp>
#include <map>

using namespace kaos::query;
namespace kfs = kaos::kfs;

namespace {

struct Attr {
	uint32_t type = 0;
	std::string value;
};
template <class T> Attr number(uint32_t type, T v)
{
	return {type, std::string(reinterpret_cast<const char*>(&v), sizeof v)};
}
Attr text(const std::string& s)
{
	return {kfs::kTypeString, s + '\0'};
}

struct File final : Entry {
	std::string its_name = "file";
	uint64_t size = 0;
	int64_t modified = 0, created = 0;
	std::map<std::string, Attr> attrs;
	std::string_view name() override { return its_name; }
	Got stat(u64& s, i64& m, i64& c) override
	{
		s = size;
		m = modified;
		c = created;
		return Have;
	}
	Got attribute(std::string_view name, u32& type, std::string& value) override
	{
		const auto it = attrs.find(std::string(name));
		if (it == attrs.end()) {
			return Absent;
		}
		type = it->second.type;
		value = it->second.value;
		return Have;
	}
};

// True, false, or -1 for a text that does not parse.
int ask(const std::string& query, File& f)
{
	Predicate p;
	if (parse(query, p).error != kNone) {
		return -1;
	}
	return evaluate(p, f) == Truth::True ? 1 : 0;
}
int named(const std::string& query, const std::string& name)
{
	File f;
	f.its_name = name;
	return ask(query, f);
}

struct NoIndexes final : Indexes {
	std::map<std::string, std::pair<uint32_t, bool>> have;
	bool index(std::string_view name, u32& type, bool& ready) override
	{
		const auto it = have.find(std::string(name));
		if (it == have.end()) {
			return false;
		}
		type = it->second.first;
		ready = it->second.second;
		return true;
	}
};

} // namespace

// The forms of the BeBook's and Haiku's examples, and what the grammar adds.
KTEST_CASE(query, parse)
{
	File mail;
	mail.its_name = "Re: lunch";
	mail.size = 2048;
	mail.modified = 1'000'000'500'000'000'000; // 1,000,000,500 s
	mail.attrs["MAIL:from"] = text("Joe Bloggs <joe@example.org>");
	mail.attrs["MAIL:status"] = text("New");
	mail.attrs["MAIL:when"] = number<int64_t>(kfs::kTypeTime, 1'000'000'000);
	mail.attrs["BEOS:TYPE"] = {kfs::kTypeMime, std::string("text/x-email") + '\0'};
	mail.attrs["Audio:Track"] = number<int32_t>(kfs::kTypeInt32, 7);
	mail.attrs["Rating"] = number<double>(kfs::kTypeDouble, 4.5);
	mail.attrs["flag"] = number<uint8_t>(kfs::kTypeBool, 1);
	const struct {
		const char* text;
		int want;
	} kCases[] = {
	    {"name == \"Re: lunch\"", 1},
	    {"name=\"Re: lunch\"", 1},
	    {"name = 'Re: lunch'", 1},
	    {"(name==\"*lunch\")", 1},
	    {"name==*lunch", 1},
	    {"name == \"*.mp3\"", 0},
	    {"MAIL:from == *joe*", 1},
	    {"MAIL:from == *JOE*", 0},
	    {"MAIL:from ~= *JOE*", 1},
	    {"((MAIL:status==\"New\")&&(BEOS:TYPE==\"text/x-email\"))", 1},
	    {"(MAIL:status == New) && (BEOS:TYPE == text/x-email) && MAIL:when > 999999999", 1},
	    {"MAIL:status == Read || Audio:Track >= 7", 1},
	    {"MAIL:status == Read || Audio:Track > 7", 0},
	    {"!(MAIL:status == Read)", 1},
	    {"!(MAIL:status == New && Audio:Track == 7)", 0},
	    {"!(MAIL:status == New && Audio:Track == 8)", 1},
	    {"! ! (MAIL:status == New)", 1},
	    {"\"MAIL:status\" == New", 1},
	    {"size > 1024", 1},
	    {"size>=0x800 && size<=0x800", 1},
	    {"size < 2048.5", 1},
	    {"size > 2048.5", 0},
	    {"size == 2.048e3", 1},
	    {"size == -1", 0},
	    {"last_modified == 1000000500", 1},
	    {"last_modified > 1000000500", 0},
	    {"last_modified >= 1000000500 && last_modified < 1000000501", 1},
	    {"Rating > 4", 1},
	    {"Rating == 4.5", 1},
	    {"Rating != 4.5", 0},
	    {"flag == true", 1},
	    {"flag == 0", 0},
	    {"Audio:Track == seven", 0},
	    {"Audio:Track != seven", 0}, // a text is no number: never true
		// A node without the attribute makes a term false, and its negation too (§4.3).
	    {"Nothing == 1", 0},
	    {"Nothing != 1", 0},
	    {"!(Nothing == 1)", 0},
	    {"BEOS:TYPE != \"text/plain\"", 1},
	    {"  name\t==\n\"Re: lunch\"  ", 1},
	    {"name == \"Re: l\\unch\"", 1},
	    {"name == \"Re\\: l*\"", 1},
	};
	for (const auto& c : kCases) {
		CHECK_MSG(ask(c.text, mail) == c.want, c.text);
	}
	// Each error and its place.
	const struct {
		const char* text;
		Error error;
		uint32_t place;
	} kErrors[] = {
	    {"name == a b", kEndExpected, 10},
	    {"name == a)", kEndExpected, 9},
	    {"", kAttributeExpected, 0},
	    {"name == a && ", kAttributeExpected, 13},
	    {"(== 3)", kAttributeExpected, 1},
	    {"name 3", kOperatorExpected, 5},
	    {"name", kOperatorExpected, 4},
	    {"name ==", kValueExpected, 7},
	    {"name == && size > 1", kValueExpected, 8},
	    {"(name == a", kParenMissing, 10},
	    {"((name == a) || size > 1", kParenMissing, 24},
	    {"name == \"abc", kQuoteOpen, 8},
	    {"'name == abc", kQuoteOpen, 0},
	    {"name == \"a[bc\"", kBadClass, 10},
	    {"name == a[]", kBadClass, 9},
	    {"name == \"[z-a]\"", kBadClass, 9},
	    {"size ~= 3", kBadOperator, 0},
	    {"name == a || created !~= 3", kBadOperator, 13},
	};
	for (const auto& c : kErrors) {
		Predicate p;
		const Fault f = parse(c.text, p);
		CHECK_MSG(f.error == c.error && f.place == c.place, c.text);
	}
	// Too long, too deep, too many terms.
	Predicate p;
	CHECK(parse(std::string(kQueryMax + 1, ' '), p).error == kTooLong);
	const std::string deep = std::string(kDepth + 1, '(') + "a==1" + std::string(kDepth + 1, ')');
	CHECK(parse(deep, p).error == kTooLong);
	CHECK(parse(deep.substr(1, deep.size() - 2), p).error == kNone);
	std::string many = "a==1";
	for (size_t i = 1; i < kTerms; i++) {
		many += "||a==1";
	}
	CHECK(parse(many, p).error == kNone && p.terms.size() == kTerms);
	CHECK(parse(many + "||a==1", p).error == kTooLong);
	CHECK(parse("name == \"\xff\"", p).error == kValueExpected);
	// `!` has gone inwards.
	REQUIRE(parse("!(a == 1 && b < 2)", p).error == kNone);
	CHECK(p.root.kind == Node::Or && p.terms[0].op == Op::Ne && p.terms[1].op == Op::Ge);
}

// §4.3: each type, and a value outside of its range.
KTEST_CASE(query, types)
{
	File f;
	f.attrs["i8"] = number<int8_t>(kfs::kTypeInt8, -5);
	f.attrs["u8"] = number<uint8_t>(kfs::kTypeUInt8, 200);
	f.attrs["i16"] = number<int16_t>(kfs::kTypeInt16, -300);
	f.attrs["u32"] = number<uint32_t>(kfs::kTypeUInt32, 4'000'000'000U);
	f.attrs["i64"] = number<int64_t>(kfs::kTypeInt64, INT64_MIN);
	f.attrs["u64"] = number<uint64_t>(kfs::kTypeUInt64, UINT64_MAX);
	f.attrs["f"] = number<float>(kfs::kTypeFloat, 0.5F);
	f.attrs["raw"] = {0x52415754, "abc"};
	f.attrs["short"] = {kfs::kTypeInt32, "ab"}; // not the type's size
	f.attrs["s"] = text("b");
	const struct {
		const char* text;
		int want;
	} kCases[] = {
	    {"i8 == -5", 1},
	    {"i8 < 0", 1},
	    {"i8 == 251", 0},
	    {"u8 == 200", 1},
	    {"u8 == 456", 0}, // outside: never for ==
	    {"u8 < 456", 1},  // and as arithmetic says for the others
	    {"u8 > -1", 1},
	    {"u8 != 456", 1},
	    {"i16 <= -300", 1},
	    {"u32 == 4000000000", 1},
	    {"u32 == 4e9", 1},
	    {"i64 == -9223372036854775808", 1},
	    {"i64 < -9223372036854775807", 1},
	    {"i64 > -1e30", 1},
	    {"u64 == 18446744073709551615", 1},
	    {"u64 == 0xffffffffffffffff", 1},
	    {"u64 < 18446744073709551616", 1},
	    {"u64 > 1e19", 1},
	    {"u64 > 1e20", 0},
	    {"f == 0.5", 1},
	    {"f < 0.50001", 1},
	    {"raw == abc", 0},
	    {"raw != abc", 0},
	    {"short == 0", 0},
	    {"short != 0", 0},
	    {"s == b", 1},
	    {"s < c", 1},
	    {"s > a", 1},
	    {"s >= b", 1},
	    {"s < \"*\"", 0}, // a sign is a character here
	    {"s > \"*\"", 1},
	};
	for (const auto& c : kCases) {
		CHECK_MSG(ask(c.text, f) == c.want, c.text);
	}
	// With an index of another type, the attribute is not this term's (§6).
	Predicate p;
	NoIndexes indexes;
	indexes.have["s"] = {kfs::kTypeInt32, true};
	REQUIRE(parse("s == b", p).error == kNone);
	REQUIRE(annotate(p, indexes).error == kNone);
	CHECK(evaluate(p, f) == Truth::False);
	REQUIRE(parse("s ~= b", p).error == kNone);
	CHECK(annotate(p, indexes).error == kBadOperator);
}

// §4.4, and `query.fold`: names whose folding changes their length.
KTEST_CASE(query, patterns)
{
	const struct {
		const char* text;
		const char* name;
		int want;
	} kCases[] = {
	    {"name == \"*.mp3\"", "song.mp3", 1},
	    {"name == \"*.mp3\"", "song.MP3", 0},
	    {"name ~= \"*.mp3\"", "song.MP3", 1},
	    {"name == \"s?ng*\"", "song.mp3", 1},
	    {"name == \"s?ng\"", "song.mp3", 0},
	    {"name == \"*\"", "", 1},
	    {"name == \"?\"", "", 0},
	    {"name == \"[a-c]*\"", "beta", 1},
	    {"name == \"[a-c]*\"", "delta", 0},
	    {"name == \"[^a-c]*\"", "delta", 1},
	    {"name == \"[abc][e][t-u]a\"", "beta", 1},
	    {"name ~= \"[A-C]eta\"", "beta", 1},
	    {"name == \"[A-C]eta\"", "beta", 0},
	    {"name == \"a\\*b\"", "a*b", 1},
	    {"name == \"a\\*b\"", "axb", 0},
	    {"name == \"a\\?b\"", "a?b", 1},
	    {"name == \"a\\[b\"", "a[b", 1},
	    {"name == \"[\\]]\"", "]", 1},
	    {"name == \"[a\\-c]\"", "-", 1},
	    {"name == \"[a\\-c]\"", "b", 0},
	    {"name == \"*a*b*c*\"", "xxaxxbxxcxx", 1},
	    {"name == \"*a*b*c*\"", "xxaxxcxxbxx", 0},
	    {"name == \"*ab\"", "aab", 1},
	    {"name == \"a*a*a\"", "aa", 0},
	    {"name != \"*.mp3\"", "song.ogg", 1},
	    {"name !~= \"*.MP3\"", "song.mp3", 0},
	    // One code point for `?`, also above U+007F and above the BMP.
	    {"name == \"?\"", "\xc3\xa9", 1},
	    {"name == \"?\"", "\xf0\x9f\x98\x80", 1},
	    {"name == \"??\"", "\xc3\xa9", 0},
	    // NFC on both sides: e with a combining acute is é.
	    {"name == \"caf\xc3\xa9\"", "cafe\xcc\x81", 1},
	    {"name == \"cafe\xcc\x81\"", "caf\xc3\xa9", 1},
	    {"name == \"caf?\"", "cafe\xcc\x81", 1},
	    // ß folds to ss: the pattern's pieces are folded, and matching is by the folded text.
	    {"name ~= \"STRASSE\"",
		 "Stra\xc3\x9f"
		 "e",
		 1},
	    {"name ~= \"stra\xc3\x9f"
		 "e\"",
		 "STRASSE", 1},
	    {"name ~= \"stra?e\"",
		 "Stra\xc3\x9f"
		 "e",
		 0}, // two code points when folded
	    {"name ~= \"stra??e\"",
		 "Stra\xc3\x9f"
		 "e",
		 1},
	    {"name ~= \"*SS*\"",
		 "Stra\xc3\x9f"
		 "e",
		 1},
	    {"name == \"*ss*\"",
		 "Stra\xc3\x9f"
		 "e",
		 0},
	    // The fi ligature folds to two letters.
	    {"name ~= \"FILE\"", "\xef\xac\x81le", 1},
	    {"name ~= \"\xc3\x89t\xc3\xa9\"", "\xc3\xa9T\xc3\x89", 1},
	};
	for (const auto& c : kCases) {
		CHECK_MSG(named(c.text, c.name) == c.want, c.text);
	}
	// No pattern can keep the server busy: the work is bounded by the two lengths.
	Predicate p;
	std::string stars;
	for (int i = 0; i < 1000; i++) {
		stars += "*a";
	}
	REQUIRE(parse("name == \"" + stars + "b\"", p).error == kNone);
	File f;
	f.its_name = std::string(3000, 'a');
	CHECK(evaluate(p, f) == Truth::False);
}

// §4.5: the driver of each branch and its keys.
KTEST_CASE(query, plan)
{
	NoIndexes indexes;
	indexes.have = {
	    {"name", {kfs::kTypeString, true}},        {"size", {kfs::kTypeOff, true}},
	    {"last_modified", {kfs::kTypeTime, true}}, {"MAIL:from", {kfs::kTypeString, true}},
	    {"Track", {kfs::kTypeInt32, true}},        {"Building", {kfs::kTypeInt32, false}}};
	const auto planned = [&](const std::string& text, Plan& plan, Predicate& p, bool scan = false) {
		if (parse(text, p).error != kNone || annotate(p, indexes).error != kNone) {
			return Fault{kEndExpected, 9999};
		}
		return kaos::query::plan(p, indexes, scan, plan);
	};
	Plan plan;
	Predicate p;
	// The cheapest term drives.
	REQUIRE(planned("size > 5 && name == \"a.txt\" && Track != 3", plan, p).error == kNone);
	REQUIRE(plan.branches.size() == 1 && !plan.scan);
	CHECK(p.terms[size_t(plan.branches[0].driver)].attribute == "name");
	CHECK(plan.branches[0].range.from == name_key("a.txt") && !plan.branches[0].range.open);
	// A prefix: the folded piece before the first sign.
	REQUIRE(planned("name ~= \"Re: *\" && size > 5", plan, p).error == kNone);
	CHECK(plan.branches[0].range.from == std::string("re: "));
	CHECK(plan.branches[0].range.has(name_key("RE: lunch")));
	CHECK(!plan.branches[0].range.has(name_key("Fwd: lunch")));
	// Numbers: one value, from, to.
	REQUIRE(planned("Track == 7", plan, p).error == kNone);
	const int32_t seven = 7, eight = 8;
	const auto key = [](int32_t v) {
		return index_key(kfs::kTypeInt32, kfs::kTypeInt32,
		                 {reinterpret_cast<const uint8_t*>(&v), 4});
	};
	CHECK(plan.branches[0].range.has(key(seven)) && !plan.branches[0].range.has(key(eight)));
	REQUIRE(planned("Track < 7.5", plan, p).error == kNone);
	CHECK(plan.branches[0].range.has(key(seven)) && !plan.branches[0].range.has(key(eight)));
	CHECK(plan.branches[0].range.has(key(-1'000'000)));
	REQUIRE(planned("Track >= 8", plan, p).error == kNone);
	CHECK(!plan.branches[0].range.has(key(seven)) && plan.branches[0].range.has(key(eight)));
	REQUIRE(planned("Track == 7.5", plan, p).error == kNone);
	CHECK(plan.branches[0].range.never);
	// Whole seconds over keys in ns.
	REQUIRE(planned("last_modified == 100", plan, p).error == kNone);
	const auto ns = [](int64_t v) {
		uint8_t out[8];
		(void)kfs::encode_int(v, out);
		return std::string(reinterpret_cast<const char*>(out), 8);
	};
	CHECK(plan.branches[0].range.has(ns(100'000'000'000)));
	CHECK(plan.branches[0].range.has(ns(100'999'999'999)));
	CHECK(!plan.branches[0].range.has(ns(101'000'000'000)));
	CHECK(!plan.branches[0].range.has(ns(99'999'999'999)));
	// An "or" has a branch for each side; an "and" over "or"s is multiplied out.
	REQUIRE(planned("(Track == 1 || Track == 2) && (size > 1 || name == x)", plan, p).error ==
	        kNone);
	CHECK(plan.branches.size() == 4);
	// No index for a branch: error 9 at its first term, or a scan if that is allowed.
	const Fault none = planned("Track == 1 || Other == 2", plan, p);
	CHECK(none.error == kNoIndex && none.place == 14 && !plan.busy);
	REQUIRE(planned("Track == 1 || Other == 2", plan, p, true).error == kNone);
	CHECK(plan.scan && plan.branches.empty());
	// One that is being built: busy.
	CHECK(planned("Building == 1", plan, p).error == kNoIndex && plan.busy);
	// More than 64 branches: one driver for all, if every match must meet it.
	std::string wide = "name == a";
	for (int i = 0; i < 7; i++) {
		wide += " && (Other == 1 || Other == 2)";
	}
	REQUIRE(planned(wide, plan, p).error == kNone);
	REQUIRE(plan.branches.size() == 1);
	CHECK(p.terms[size_t(plan.branches[0].driver)].attribute == "name");
}
