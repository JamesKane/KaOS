// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Which index brings the candidates (LLD-06.5 §4.5): the predicate as an "or" of branches, and
// for each branch the term whose range in an index is the cheapest.
#include <kaos/kfs/key.hpp>
#include <kaos/query/query.hpp>
#include <kaos/unicode/unicode.hpp>

namespace kaos::query {

namespace {

constexpr u32 kOne = 1, kPrefix = 2, kPart = 3, kWhole = 4;

std::string key8(std::size_t (*encode)(i64, u8*), i64 v)
{
	u8 out[8];
	(void)encode(v, out);
	return {reinterpret_cast<const char*>(out), 8};
}
std::string int_key(__int128 v)
{
	const i64 low = INT64_MIN, high = INT64_MAX;
	return key8(kfs::encode_int, v < low ? low : v > high ? high : i64(v));
}
std::string uint_key(__int128 v)
{
	u8 out[8];
	const auto high = static_cast<__int128>(UINT64_MAX);
	(void)kfs::encode_uint(v > high ? UINT64_MAX : u64(v), out);
	return {reinterpret_cast<const char*>(out), 8};
}

u32 type_of(const Term& t)
{
	return t.attribute == kName   ? u32{kfs::kTypeString}
	       : t.attribute == kSize ? u32{kfs::kTypeOff}
	       : pseudo(t.attribute)  ? u32{kfs::kTypeTime}
	                              : t.type;
}

// The term's keys in an index of its type, and what walking them costs.
Range range_of(const Term& t, u32& cost)
{
	Range r;
	const Number& n = t.number;
	const kfs::KeyClass kind = kfs::key_class(type_of(t));
	cost = kWhole;
	r.open = true;
	if (kind == kfs::KeyClass::String) {
		if (t.op != Op::Eq && t.op != Op::Like) {
			return r; // folded keys have another order
		}
		const Pattern& p = t.op == Op::Eq ? t.exact : t.folded;
		u8 out[kfs::kKeyMax];
		const std::span<const u8> head{reinterpret_cast<const u8*>(p.head.data()), p.head.size()};
		const std::size_t size = p.plain ? kfs::encode_string(unicode::latest(), head, out)
		                                 : kfs::encode_prefix(unicode::latest(), head, out);
		if (p.plain && size == 0) {
			r.never = true;
			return r;
		}
		if (size == 0) {
			return r; // it begins with a sign
		}
		r.from = r.to = std::string(reinterpret_cast<const char*>(out), size);
		r.open = false;
		cost = p.plain ? kOne : kPrefix;
		return r;
	}
	if (!n.is) {
		r.never = true; // a text is no number: the term is never true
		return r;
	}
	if (t.op == Op::Ne) {
		return r;
	}
	// The built-in times are in ns, and the term is about whole seconds (§4.3).
	const bool ns = t.attribute == kModified || t.attribute == kCreated;
	const __int128 billion = 1'000'000'000;
	// 2^64: more than any time in ns / 10^9.
	const __int128 most = static_cast<__int128>(~u64{0}) + 1;
	const __int128 whole = n.floor < -most ? -most : n.floor > most ? most : n.floor;
	const __int128 low = ns ? whole * billion : whole;
	const __int128 high = ns ? whole * billion + billion - 1 : whole;
	const auto key = [&](__int128 v) {
		if (kind == kfs::KeyClass::Double) {
			u8 out[8];
			(void)kfs::encode_double(n.real, out);
			return std::string(reinterpret_cast<const char*>(out), 8);
		}
		return kind == kfs::KeyClass::UInt ? uint_key(v) : int_key(v);
	};
	const bool below_all = kind == kfs::KeyClass::UInt && n.floor < 0;
	switch (t.op) {
	case Op::Eq:
		if ((!n.whole && kind != kfs::KeyClass::Double) || below_all) {
			r.never = true;
			return r;
		}
		r.from = key(low);
		r.to = key(high);
		r.open = false;
		cost = kOne;
		return r;
	case Op::Lt:
	case Op::Le:
		if (below_all) {
			r.never = true;
			return r;
		}
		r.to = key(high);
		r.open = false;
		cost = kPart;
		return r;
	default: // > and >=
		r.from = below_all ? std::string() : key(low);
		cost = kPart;
		return r;
	}
}

// The "or" of "and"s. False: more than kBranches.
bool branches(const Node& n, std::vector<std::vector<u16>>& out)
{
	out.clear();
	if (n.kind == Node::Leaf) {
		out.push_back({n.term});
		return true;
	}
	if (n.kind == Node::Or) {
		for (const Node& kid : n.kids) {
			std::vector<std::vector<u16>> more;
			if (!branches(kid, more) || out.size() + more.size() > kBranches) {
				return false;
			}
			out.insert(out.end(), more.begin(), more.end());
		}
		return true;
	}
	out.push_back({});
	for (const Node& kid : n.kids) {
		std::vector<std::vector<u16>> more, product;
		if (!branches(kid, more) || out.size() * more.size() > kBranches) {
			return false;
		}
		for (const auto& a : out) {
			for (const auto& b : more) {
				product.push_back(a);
				product.back().insert(product.back().end(), b.begin(), b.end());
			}
		}
		out = std::move(product);
	}
	return true;
}

} // namespace

bool Range::has(std::string_view key) const
{
	return !never && key >= std::string_view(from) && (open || key.substr(0, to.size()) <= to);
}

Fault annotate(Predicate& p, Indexes& indexes)
{
	for (Term& t : p.terms) {
		bool ready = false;
		u32 type = 0;
		if (pseudo(t.attribute) || !indexes.index(t.attribute, type, ready)) {
			continue;
		}
		t.type = type;
		const bool like = t.op == Op::Like || t.op == Op::NotLike;
		if (like && kfs::key_class(type) != kfs::KeyClass::String) {
			return {kBadOperator, t.place};
		}
	}
	return {};
}

Fault plan(const Predicate& p, Indexes& indexes, bool scan_allowed, Plan& out)
{
	out = {};
	std::vector<std::vector<u16>> all;
	if (!branches(p.root, all)) {
		// Too many: one driver for all of it, which a term that every match must meet can be.
		all.assign(1, {});
		if (p.root.kind == Node::And) {
			for (const Node& kid : p.root.kids) {
				if (kid.kind == Node::Leaf) {
					all[0].push_back(kid.term);
				}
			}
		}
	}
	for (auto& terms : all) {
		Branch b;
		b.terms = std::move(terms);
		bool waits = false;
		for (const u16 i : b.terms) {
			const Term& t = p.terms[i];
			u32 type = 0, cost = 0;
			bool ready = false;
			if (!indexes.index(t.attribute, type, ready)) {
				continue;
			}
			if (!ready) {
				waits = true;
				continue;
			}
			Range r = range_of(t, cost);
			cost = r.never ? 0 : cost;
			if (b.driver < 0 || cost < b.cost) {
				b.driver = i;
				b.cost = cost;
				b.range = std::move(r);
			}
		}
		if (b.driver < 0) {
			if (!scan_allowed) {
				out.busy = waits;
				const u32 place = b.terms.empty() ? 0 : p.terms[b.terms[0]].place;
				out.branches.clear();
				return {kNoIndex, place};
			}
			out.scan = true;
		}
		out.branches.push_back(std::move(b));
	}
	if (out.scan) {
		out.branches.clear(); // a branch that scans makes the whole query one scan
	}
	return {};
}

std::string index_key(u32 type, u32 value_type, std::span<const u8> value)
{
	u8 out[kfs::kKeyMax];
	if (type != value_type) {
		return {};
	}
	const std::size_t size = kfs::encode_index_key(type, value, 0, unicode::latest(), out);
	return size > 8 ? std::string(reinterpret_cast<const char*>(out), size - 8) : std::string();
}

std::string name_key(std::string_view name)
{
	u8 out[kfs::kKeyMax];
	const std::size_t size = kfs::encode_string(
	    unicode::latest(), {reinterpret_cast<const u8*>(name.data()), name.size()}, out);
	return {reinterpret_cast<const char*>(out), size};
}

bool could(const Term& t, std::string_view key)
{
	// The cut key of a long name does not have all of it.
	if (t.attribute != kName || (t.op != Op::Eq && t.op != Op::Like) || key.empty() ||
	    key.size() + 4 > kfs::kNameMax) {
		return true;
	}
	key.remove_suffix(1); // the byte 0
	char32_t cps[kfs::kNameMax];
	std::size_t count = 0;
	bool ascii = true;
	for (const char c : key) {
		ascii = ascii && u8(c) < 0x80;
		cps[count++] = u8(c);
	}
	if (t.op == Op::Eq) {
		// The key is folded and `==` is not. In ASCII each code point was folded by itself, so
		// the folded pattern must fit; but not what counts code points: one may become two.
		if (!ascii) {
			return true;
		}
		for (const Piece& p : t.folded.pieces) {
			if (p.kind == Piece::Any || p.kind == Piece::Class) {
				return true;
			}
		}
	} else if (!ascii) {
		count = 0;
		const std::span<const u8> bytes{reinterpret_cast<const u8*>(key.data()), key.size()};
		for (std::size_t at = 0; at < bytes.size();) {
			std::size_t used = 0;
			cps[count++] = unicode::utf8_next(bytes.subspan(at), used);
			at += used;
		}
	}
	std::size_t work = 0;
	return matches(t.folded, {cps, count}, &work) ||
	       work >= kPatternWork * (t.folded.pieces.size() + count + 1); // given up: not known
}

Truth brought(const Predicate& p, const Branch& b, Entry& e)
{
	if (b.driver < 0) {
		return Truth::True;
	}
	const Term& t = p.terms[size_t(b.driver)];
	std::string key;
	if (t.attribute == kName) {
		key = name_key(e.name());
#if !defined(KAOS_QUERY_FLAW_SIFT_ALONE) // the control: what the walk left out counts as brought
		if (!could(t, key)) {
			return Truth::False;
		}
#endif
	} else if (pseudo(t.attribute)) {
		u64 size = 0;
		i64 modified = 0, created = 0;
		const Entry::Got got = e.stat(size, modified, created);
		if (got != Entry::Have) {
			return got == Entry::Miss ? Truth::Miss : Truth::False;
		}
		key = key8(kfs::encode_int, t.attribute == kSize       ? i64(size)
		                            : t.attribute == kModified ? modified
		                                                       : created);
	} else {
		u32 type = 0;
		std::string value;
		const Entry::Got got = e.attribute(t.attribute, type, value);
		if (got != Entry::Have) {
			return got == Entry::Miss ? Truth::Miss : Truth::False;
		}
		key = index_key(t.type, type, {reinterpret_cast<const u8*>(value.data()), value.size()});
	}
	return !key.empty() && b.range.has(key) ? Truth::True : Truth::False;
}

} // namespace kaos::query
