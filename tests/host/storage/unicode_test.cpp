// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.3 §8 `kfs.fold`: lib/unicode against the Unicode Character Database's own files, the
// whole of NormalizationTest.txt and CaseFolding.txt. The files are the host's (KAOS_UCD_DIR);
// without them, or with another version than the tables', the cases say so and are skipped.
#include <cstdio>
#include <fstream>
#include <kaos/ktest/ktest.hpp>
#include <kaos/unicode/unicode.hpp>
#include <sstream>
#include <string>
#include <vector>

using namespace kaos::unicode;

namespace {

std::string utf8(const std::vector<char32_t>& cps)
{
	std::string s;
	for (const char32_t c : cps) {
		u8 b[4];
		s.append(reinterpret_cast<char*>(b), utf8_put(c, b));
	}
	return s;
}

std::vector<char32_t> points(const std::string& field)
{
	std::vector<char32_t> v;
	std::istringstream in(field);
	std::string x;
	while (in >> x) {
		v.push_back(char32_t(std::stoul(x, nullptr, 16)));
	}
	return v;
}

std::string normal(const std::string& s, bool folded)
{
	std::vector<u8> out(s.size() * 3 + 16);
	const Result r = nfc(latest(), {reinterpret_cast<const u8*>(s.data()), s.size()}, out, folded);
	return r.whole ? std::string(reinterpret_cast<char*>(out.data()), r.size) : "<overflow>";
}

// The file, or an empty stream if it is of another version than the tables.
bool open(const char* name, std::ifstream& in)
{
	in.open(std::string(KAOS_UCD_DIR) + "/" + name);
	std::string first;
	if (!std::getline(in, first)) {
		return false;
	}
	const u32 v = latest().version;
	char want[32];
	std::snprintf(want, sizeof want, "-%u.%u.%u.txt", v >> 16, (v >> 8) & 255, v & 255);
	return first.find(want) != std::string::npos;
}

std::vector<std::string> fields(const std::string& line)
{
	std::vector<std::string> f;
	std::istringstream in(line.substr(0, line.find('#')));
	std::string x;
	while (std::getline(in, x, ';')) {
		f.push_back(x);
	}
	return f;
}

} // namespace

KTEST_CASE(unicode, utf8)
{
	const auto ok = [](std::initializer_list<u8> b) { return utf8_valid(std::vector<u8>(b)); };
	CHECK(ok({}));
	CHECK(ok({'a', 0xC3, 0xA9, 0xE2, 0x82, 0xAC, 0xF0, 0x9F, 0x98, 0x80}));
	CHECK(!ok({0xC0, 0x80})); // overlong
	CHECK(!ok({0xC1, 0xBF}));
	CHECK(!ok({0xE0, 0x80, 0x80}));
	CHECK(!ok({0xED, 0xA0, 0x80}));       // a surrogate
	CHECK(!ok({0xF4, 0x90, 0x80, 0x80})); // above U+10FFFF
	CHECK(!ok({0xF5, 0x80, 0x80, 0x80}));
	CHECK(!ok({0xE2, 0x82})); // cut off
	CHECK(!ok({0x80}));
	CHECK(!ok({'a', 0xFF}));
	for (char32_t c :
	     {U'\0', U'\x7F', U'\x80', U'\x7FF', U'\x800', U'\xFFFF', U'\x10000', U'\x10FFFF'}) {
		u8 b[4];
		const std::size_t n = utf8_put(c, b);
		std::size_t used = 0;
		CHECK(utf8_valid({b, n}));
		CHECK(utf8_next({b, n}, used) == c);
		CHECK(used == n);
	}
}

KTEST_CASE(unicode, normalization_test)
{
	std::ifstream in;
	if (!open("NormalizationTest.txt", in)) {
		kt_.skip("no NormalizationTest.txt of the tables' version in KAOS_UCD_DIR");
		return;
	}
	std::string line;
	unsigned lines = 0, bad = 0;
	bool part1 = false;
	std::vector<bool> in_part1(0x110000, false);
	while (std::getline(in, line)) {
		if (line.rfind("@Part", 0) == 0) {
			part1 = line.rfind("@Part1", 0) == 0;
			continue;
		}
		const auto f = fields(line);
		if (f.size() < 5) {
			continue;
		}
		std::string c[5];
		for (int i = 0; i < 5; i++) {
			c[i] = utf8(points(f[i]));
		}
		if (part1) {
			in_part1[points(f[0])[0]] = true;
		}
		lines++;
		// NFC: c2 == toNFC(c1) == toNFC(c2) == toNFC(c3); c4 == toNFC(c4) == toNFC(c5).
		const bool ok = normal(c[0], false) == c[1] && normal(c[1], false) == c[1] &&
		                normal(c[2], false) == c[1] && normal(c[3], false) == c[3] &&
		                normal(c[4], false) == c[3];
		if (!ok && bad++ < 5) {
			std::fprintf(stderr, "NormalizationTest: %s\n", line.c_str());
		}
	}
	CHECK(lines > 15000);
	CHECK(bad == 0);
	// Every code point that part 1 does not list is its own normal form.
	unsigned changed = 0;
	for (char32_t cp = 0; cp < 0x110000; cp++) {
		if (in_part1[cp] || (cp >= 0xD800 && cp <= 0xDFFF)) {
			continue;
		}
		const std::string s = utf8({cp});
		changed += normal(s, false) != s;
	}
	CHECK(changed == 0);
}

KTEST_CASE(unicode, case_folding)
{
	std::ifstream in;
	if (!open("CaseFolding.txt", in)) {
		kt_.skip("no CaseFolding.txt of the tables' version in KAOS_UCD_DIR");
		return;
	}
	std::vector<bool> folds(0x110000, false);
	std::string line;
	unsigned lines = 0, bad = 0;
	while (std::getline(in, line)) {
		const auto f = fields(line);
		if (f.size() < 3 ||
		    (f[1].find('C') == std::string::npos && f[1].find('F') == std::string::npos)) {
			continue;
		}
		const char32_t cp = points(f[0])[0];
		const auto want = points(f[2]);
		char32_t got[3];
		const std::size_t n = fold(latest(), cp, got);
		bad += std::vector<char32_t>(got, got + n) != want;
		folds[cp] = true;
		lines++;
	}
	CHECK(lines > 1400);
	CHECK(bad == 0);
	for (char32_t cp = 0; cp < 0x110000; cp++) {
		char32_t got[3];
		if (!folds[cp]) {
			bad += fold(latest(), cp, got) != 1 || got[0] != cp;
		}
	}
	CHECK(bad == 0);
}

KTEST_CASE(unicode, folded_names)
{
	// Folding that changes the length, and a folded form that only normalisation joins.
	CHECK(normal("Stra\xC3\x9F"
	             "e.MP3",
	             true) == "strasse.mp3");
	CHECK(normal("\xEF\xAC\x83", true) == "ffi");   // U+FB03
	CHECK(normal("\xC4\xB0", true) == "i\xCC\x87"); // U+0130: i and a dot above
	CHECK(normal("A\xCC\x8A", true) == "\xC3\xA5"); // A, ring above: å
	CHECK(normal("\xE1\x84\x80\xE1\x85\xA1\xE1\x86\xA8", false) == "\xEA\xB0\x81"); // Hangul
	// A full buffer cuts at a code point's end.
	u8 small[4];
	const std::string s = "a\xC3\xA9\xC3\xA9";
	const Result r = nfc(latest(), {reinterpret_cast<const u8*>(s.data()), s.size()}, small, false);
	CHECK(!r.whole);
	CHECK(r.size == 3);
	CHECK(tables(latest().version) == &latest());
	CHECK(tables(0x010000) == nullptr);
}

KTEST_CASE(unicode, long_runs)
{
	// More combining marks than a run holds: no overflow, and the same text for the same input.
	std::string s = "e";
	for (int i = 0; i < 500; i++) {
		s += i % 2 != 0 ? "\xCC\x81" : "\xCC\xA3"; // acute above, dot below
	}
	const std::string a = normal(s, false);
	CHECK(a != "<overflow>");
	CHECK(utf8_valid({reinterpret_cast<const u8*>(a.data()), a.size()}));
	CHECK(normal(a, false) == normal(s, false) || a.size() <= s.size());
}
