// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// lib/unicode (LLD-06.3 §3.8). Normalisation works on runs: a run begins at a code point that
// has class 0 and cannot combine with what is before it, so each run can be decomposed, ordered
// and composed by itself (UAX #15, the stream-safe format's idea).
#include <kaos/unicode/unicode.hpp>

namespace kaos::unicode {

#include "tables_18_0_0.inc"

namespace {

constexpr char32_t kSBase = 0xAC00, kLBase = 0x1100, kVBase = 0x1161, kTBase = 0x11A7;
constexpr char32_t kLCount = 19, kVCount = 21, kTCount = 28, kNCount = kVCount * kTCount;
constexpr char32_t kSCount = kLCount * kNCount;

const Map* find(std::span<const Map> index, char32_t cp)
{
	std::size_t lo = 0, hi = index.size();
	while (lo < hi) {
		const std::size_t mid = (lo + hi) / 2;
		if (index[mid].cp < cp) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	return lo < index.size() && index[lo].cp == cp ? &index[lo] : nullptr;
}

u8 ccc(const Tables& t, char32_t cp)
{
	if (cp < 0x300) {
		return 0;
	}
	std::size_t lo = 0, hi = t.classes.size();
	while (lo < hi) {
		const std::size_t mid = (lo + hi) / 2;
		if (t.classes[mid].last < cp) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	return lo < t.classes.size() && t.classes[lo].first <= cp ? t.classes[lo].ccc : 0;
}

bool combines_back(const Tables& t, char32_t cp)
{
	if (cp < 0x300) {
		return false;
	}
	if ((cp >= kVBase && cp < kVBase + kVCount) || (cp > kTBase && cp < kTBase + kTCount)) {
		return true;
	}
	std::size_t lo = 0, hi = t.back.size();
	while (lo < hi) {
		const std::size_t mid = (lo + hi) / 2;
		if (t.back[mid] < cp) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	return lo < t.back.size() && t.back[lo] == cp;
}

char32_t compose(const Tables& t, char32_t a, char32_t b)
{
	if (a >= kLBase && a < kLBase + kLCount && b >= kVBase && b < kVBase + kVCount) {
		return kSBase + ((a - kLBase) * kVCount + (b - kVBase)) * kTCount;
	}
	if (a >= kSBase && a < kSBase + kSCount && (a - kSBase) % kTCount == 0 && b > kTBase &&
	    b < kTBase + kTCount) {
		return a + (b - kTBase);
	}
	std::size_t lo = 0, hi = t.pairs.size();
	while (lo < hi) {
		const std::size_t mid = (lo + hi) / 2;
		const Pair& p = t.pairs[mid];
		if (p.first < a || (p.first == a && p.second < b)) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	if (lo < t.pairs.size() && t.pairs[lo].first == a && t.pairs[lo].second == b) {
		return t.pairs[lo].composite;
	}
	return 0;
}

// A run of decomposed code points, and where its normal form goes.
class Runs
{
  public:
	Runs(const Tables& t, std::span<u8> out) : t_(t), out_(out) {}

	void decomposed(char32_t cp)
	{
		const u8 c = ccc(t_, cp);
		if (n_ == kRun || (n_ != 0 && c == 0 && !combines_back(t_, cp))) {
			flush();
		}
		// Canonical order: behind the last one whose class is not greater, and behind every 0.
		std::size_t at = n_;
		if (c != 0) {
			while (at > 0 && class_[at - 1] > c) {
				at--;
			}
		}
		for (std::size_t i = n_; i > at; i--) {
			run_[i] = run_[i - 1];
			class_[i] = class_[i - 1];
		}
		run_[at] = cp;
		class_[at] = c;
		n_++;
	}

	void push(char32_t cp)
	{
		if (cp < 0xC0) { // NOLINT(bugprone-branch-clone): the short way for most text
			decomposed(cp);
		} else if (cp >= kSBase && cp < kSBase + kSCount) {
			const char32_t s = cp - kSBase;
			decomposed(kLBase + s / kNCount);
			decomposed(kVBase + (s % kNCount) / kTCount);
			if (s % kTCount != 0) {
				decomposed(kTBase + s % kTCount);
			}
		} else if (const Map* m = find(t_.decomp_index, cp)) {
			for (u16 i = 0; i < m->count; i++) {
				decomposed(t_.decomp_data[m->offset + i]);
			}
		} else {
			decomposed(cp);
		}
	}

	void flush()
	{
		if (n_ == 0) {
			return;
		}
		// Compose: each one with the last starter, unless something of its own class or a
		// higher one stands between them.
		std::size_t starter = 0, kept = 1;
		bool have = class_[0] == 0;
		u8 last = class_[0];
		for (std::size_t i = 1; i < n_; i++) {
			const u8 c = class_[i];
			const bool blocked = kept - 1 != starter && (last >= c || last == 0);
			char32_t both = 0;
			if (have && !blocked) {
				both = compose(t_, run_[starter], run_[i]);
			}
			if (both != 0) {
				run_[starter] = both;
				continue;
			}
			if (c == 0) {
				starter = kept;
				have = true;
			}
			run_[kept] = run_[i];
			class_[kept] = c;
			last = c;
			kept++;
		}
		for (std::size_t i = 0; i < kept && whole_; i++) {
			u8 b[4];
			const std::size_t k = utf8_put(run_[i], b);
			if (size_ + k > out_.size()) {
				whole_ = false;
				break;
			}
			for (std::size_t j = 0; j < k; j++) {
				out_[size_++] = b[j];
			}
		}
		n_ = 0;
	}

	bool whole() const { return whole_; }
	std::size_t size() const { return size_; }

  private:
	const Tables& t_;
	std::span<u8> out_;
	char32_t run_[kRun + 1]{};
	u8 class_[kRun + 1]{};
	std::size_t n_ = 0, size_ = 0;
	bool whole_ = true;
};

} // namespace

const Tables& latest()
{
	return v18_0_0::kTables;
}

const Tables* tables(u32 version)
{
	return version == v18_0_0::kTables.version ? &v18_0_0::kTables : nullptr;
}

char32_t utf8_next(std::span<const u8> s, std::size_t& used)
{
	if (s.empty()) {
		used = 0;
		return 0;
	}
	const u8 b = s[0];
	if (b < 0x80) {
		used = 1;
		return b;
	}
	const std::size_t n = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : 2;
	char32_t cp = b & (0xFFu >> (n + 1));
	for (std::size_t i = 1; i < n && i < s.size(); i++) {
		cp = (cp << 6) | (s[i] & 0x3Fu);
	}
	used = n < s.size() ? n : s.size();
	return cp;
}

std::size_t utf8_put(char32_t cp, u8 out[4])
{
	if (cp < 0x80) {
		out[0] = u8(cp);
		return 1;
	}
	if (cp < 0x800) {
		out[0] = u8(0xC0 | (cp >> 6));
		out[1] = u8(0x80 | (cp & 0x3F));
		return 2;
	}
	if (cp < 0x10000) {
		out[0] = u8(0xE0 | (cp >> 12));
		out[1] = u8(0x80 | ((cp >> 6) & 0x3F));
		out[2] = u8(0x80 | (cp & 0x3F));
		return 3;
	}
	out[0] = u8(0xF0 | (cp >> 18));
	out[1] = u8(0x80 | ((cp >> 12) & 0x3F));
	out[2] = u8(0x80 | ((cp >> 6) & 0x3F));
	out[3] = u8(0x80 | (cp & 0x3F));
	return 4;
}

bool utf8_valid(std::span<const u8> s)
{
	std::size_t i = 0;
	while (i < s.size()) {
		const u8 b = s[i];
		if (b < 0x80) {
			i++;
			continue;
		}
		std::size_t n;
		char32_t cp, least;
		if (b >= 0xC2 && b <= 0xDF) {
			n = 2, cp = b & 0x1Fu, least = 0x80;
		} else if (b >= 0xE0 && b <= 0xEF) {
			n = 3, cp = b & 0x0Fu, least = 0x800;
		} else if (b >= 0xF0 && b <= 0xF4) {
			n = 4, cp = b & 0x07u, least = 0x10000;
		} else {
			return false;
		}
		if (s.size() - i < n) {
			return false;
		}
		for (std::size_t k = 1; k < n; k++) {
			if ((s[i + k] & 0xC0) != 0x80) {
				return false;
			}
			cp = (cp << 6) | (s[i + k] & 0x3Fu);
		}
		if (cp < least || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
			return false;
		}
		i += n;
	}
	return true;
}

std::size_t fold(const Tables& t, char32_t cp, char32_t out[3])
{
	if (cp < 0x80) {
		out[0] = cp >= 'A' && cp <= 'Z' ? cp + 32 : cp;
		return 1;
	}
	if (const Map* m = find(t.fold_index, cp)) {
		for (u16 i = 0; i < m->count; i++) {
			out[i] = t.fold_data[m->offset + i];
		}
		return m->count;
	}
	out[0] = cp;
	return 1;
}

Result nfc(const Tables& t, std::span<const u8> text, std::span<u8> out, bool folded)
{
	Runs runs(t, out);
	std::size_t i = 0;
	while (i < text.size() && runs.whole()) {
		std::size_t used;
		const char32_t cp = utf8_next(text.subspan(i), used);
		i += used;
		if (folded) {
			char32_t f[3];
			const std::size_t n = fold(t, cp, f);
			for (std::size_t k = 0; k < n; k++) {
				runs.push(f[k]);
			}
		} else {
			runs.push(cp);
		}
	}
	runs.flush();
	return {.size = runs.size(), .whole = runs.whole()};
}

} // namespace kaos::unicode
