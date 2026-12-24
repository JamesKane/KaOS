// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A predicate asked of one entry (LLD-06.5 §4.3, §4.4). A term's type is its index's, else the
// attribute's own; a node without the attribute makes a term false.
#include <cstring>
#include <kaos/kfs/key.hpp>
#include <kaos/query/query.hpp>

namespace kaos::query {

namespace detail {
bool points(std::string_view text, bool fold, std::u32string& out);
}

namespace {

Truth truth(bool b)
{
	return b ? Truth::True : Truth::False;
}

template <class T> bool compare(Op op, const T& a, const T& b)
{
	switch (op) {
	case Op::Eq:
		return a == b;
	case Op::Ne:
		return a != b;
	case Op::Lt:
		return a < b;
	case Op::Le:
		return a <= b;
	case Op::Gt:
		return a > b;
	case Op::Ge:
		return a >= b;
	default:
		return false; // a pattern's operator and a number
	}
}

// An integer and the value as arithmetic has it: `c` is the value's floor.
bool whole(const Term& t, __int128 a)
{
	const Number& n = t.number;
	if (!n.is) {
		return false;
	}
	const __int128 c = n.floor;
	switch (t.op) {
	case Op::Eq:
		return n.whole && a == c;
	case Op::Ne:
		return !n.whole || a != c;
	case Op::Lt:
		return n.whole ? a < c : a <= c;
	case Op::Le:
		return a <= c;
	case Op::Gt:
		return a > c;
	case Op::Ge:
		return n.whole ? a >= c : a > c;
	default:
		return false;
	}
}

bool text(const Term& t, std::string_view value)
{
	if (t.op == Op::Lt || t.op == Op::Le || t.op == Op::Gt || t.op == Op::Ge) {
		// By bytes. What is no UTF-8 is in no index, so it is nothing here either: a plan and a
		// scan have one answer.
		return unicode::utf8_valid({reinterpret_cast<const u8*>(value.data()), value.size()}) &&
		       compare(t.op, value, std::string_view(t.literal));
	}
	const bool fold = t.op == Op::Like || t.op == Op::NotLike;
	std::u32string cps;
	if (!detail::points(value, fold, cps)) {
		return false; // no UTF-8: it is in no index either
	}
	const bool m = matches(fold ? t.folded : t.exact, cps);
	return (t.op == Op::Eq || t.op == Op::Like) == m;
}

template <class T> T as(const std::string& value)
{
	T v{};
	std::memcpy(&v, value.data(), sizeof v);
	return v;
}

bool typed(const Term& t, u32 type, const std::string& value)
{
	const std::size_t size = value.size();
	switch (type) {
	case kfs::kTypeInt8:
		return size == 1 && whole(t, as<int8_t>(value));
	case kfs::kTypeInt16:
		return size == 2 && whole(t, as<int16_t>(value));
	case kfs::kTypeInt32:
		return size == 4 && whole(t, as<int32_t>(value));
	case kfs::kTypeInt64:
	case kfs::kTypeOff:
	case kfs::kTypeSSize:
		return size == 8 && whole(t, as<int64_t>(value));
	case kfs::kTypeTime: // the Support Kit's time_t, in seconds
		return size == 8 ? whole(t, as<int64_t>(value)) : size == 4 && whole(t, as<int32_t>(value));
	case kfs::kTypeUInt8:
		return size == 1 && whole(t, as<uint8_t>(value));
	case kfs::kTypeUInt16:
		return size == 2 && whole(t, as<uint16_t>(value));
	case kfs::kTypeUInt32:
		return size == 4 && whole(t, as<uint32_t>(value));
	case kfs::kTypeUInt64:
	case kfs::kTypeSize:
		return size == 8 && whole(t, static_cast<__int128>(as<uint64_t>(value)));
	case kfs::kTypeBool: {
		Term as_number = t;
		if (t.literal == "true" || t.literal == "false") {
			as_number.number = {.is = true, .whole = true, .floor = t.literal == "true" ? 1 : 0};
		}
		return size == 1 && whole(as_number, as<uint8_t>(value)); // the byte, as the index has it
	}
	// What is no number has no key in an index, and is nothing here either.
	case kfs::kTypeFloat: {
		const double v = size == 4 ? double{as<float>(value)} : 0;
		return size == 4 && v == v && t.number.is && compare(t.op, v, t.number.real);
	}
	case kfs::kTypeDouble: {
		const double v = size == 8 ? as<double>(value) : 0;
		return size == 8 && v == v && t.number.is && compare(t.op, v, t.number.real);
	}
	case kfs::kTypeString:
	case kfs::kTypeMime: {
		// As the Storage Kit writes them: with a NUL at the end.
		std::string_view s = value;
		if (!s.empty() && s.back() == '\0') {
			s.remove_suffix(1);
		}
		return text(t, s);
	}
	default:
		return false; // raw and all others
	}
}

// Whole seconds, towards the past.
__int128 seconds(i64 ns)
{
	const i64 q = ns / 1'000'000'000;
	return ns % 1'000'000'000 < 0 ? q - 1 : q;
}

} // namespace

Truth evaluate(const Term& t, Entry& e)
{
	if (t.attribute == kName) {
		return truth(text(t, e.name()));
	}
	if (pseudo(t.attribute)) {
		u64 size = 0;
		i64 modified = 0, created = 0;
		const Entry::Got got = e.stat(size, modified, created);
		if (got != Entry::Have) {
			return got == Entry::Miss ? Truth::Miss : Truth::False;
		}
		return truth(whole(t, t.attribute == kSize       ? static_cast<__int128>(size)
		                      : t.attribute == kModified ? seconds(modified)
		                                                 : seconds(created)));
	}
	u32 type = 0;
	std::string value;
	const Entry::Got got = e.attribute(t.attribute, type, value);
	if (got != Entry::Have) {
		return got == Entry::Miss ? Truth::Miss : Truth::False;
	}
	if (t.type != 0 && type != t.type) {
		return Truth::False; // an index takes those of its type (§6)
	}
	return truth(typed(t, type, value));
}

namespace {

Truth node(const Predicate& p, const Node& n, Entry& e)
{
	if (n.kind == Node::Leaf) {
		return evaluate(p.terms[n.term], e);
	}
	// The first kid that decides; a miss before that is a miss.
	bool missed = false;
	for (const Node& kid : n.kids) {
		const Truth t = node(p, kid, e);
		if (t == Truth::Miss) {
			missed = true;
		} else if ((t == Truth::True) == (n.kind == Node::Or)) {
			return t;
		}
	}
	return missed ? Truth::Miss : truth(n.kind == Node::And);
}

} // namespace

Truth evaluate(const Predicate& p, Entry& e)
{
	return node(p, p.root, e);
}

} // namespace kaos::query
