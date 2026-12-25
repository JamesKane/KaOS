// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The text of a query and what it means (LLD-06.5 §4.1 to §4.5): for a server, for tests on the
// host and for fuzzers. parse() makes a Predicate, whose `!` have gone inwards; evaluate() asks
// it of one entry; plan() says which index brings the candidates of each branch.
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kaos::query {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i64 = std::int64_t;

inline constexpr std::size_t kQueryMax = 4096, kTerms = 64, kDepth = 32, kBranches = 64;

enum class Op : u8 { Eq, Ne, Like, NotLike, Lt, Le, Gt, Ge };

// §4.2.
enum Error : u32 {
	kNone = 0,
	kEndExpected = 1,
	kAttributeExpected = 2,
	kOperatorExpected = 3,
	kValueExpected = 4,
	kParenMissing = 5,
	kQuoteOpen = 6,
	kBadClass = 7,
	kTooLong = 8,
	kNoIndex = 9,
	kBadOperator = 10,
};
struct Fault {
	Error error = kNone;
	u32 place = 0; // in bytes of the text
};

// A value that is a number: `floor` and whether it is the number itself.
struct Number {
	bool is = false;
	bool whole = false;
	__int128 floor = 0; // bounded by ±2^100
	double real = 0;
};

// A value as a pattern (§4.4), by code points.
struct Piece {
	enum Kind : u8 { Literal, Any, Star, Class };
	Kind kind = Literal;
	bool negated = false;
	char32_t cp = 0;
	std::vector<std::pair<char32_t, char32_t>> ranges;
};
struct Pattern {
	std::vector<Piece> pieces;
	std::string head;  // the bytes of the literal text before the first sign, not normalised
	bool plain = true; // no sign in it
};

struct Term {
	std::string attribute;
	Op op = Op::Eq;
	std::string literal; // the value with every `\` taken out
	Number number;
	Pattern exact, folded; // for ==, != and for ~=, !~=
	u32 place = 0;
	u32 type = 0; // of the index of that name, once annotate() has seen one; else 0
};

struct Node {
	enum Kind : u8 { Leaf, And, Or };
	Kind kind = Leaf;
	u16 term = 0;
	std::vector<Node> kids;
};

struct Predicate {
	Node root;
	std::vector<Term> terms;
};

Fault parse(std::string_view text, Predicate& out);

// The pseudo-attributes (§4.3).
inline constexpr std::string_view kName = "name", kSize = "size", kModified = "last_modified",
                                  kCreated = "created";
bool pseudo(std::string_view attribute);

// What evaluate() asks about one entry: a node under one of its names.
class Entry
{
  public:
	enum Got : u8 { Have, Absent, Miss };
	virtual ~Entry() = default;
	virtual std::string_view name() = 0;
	// `size`, and the two times in ns.
	virtual Got stat(u64& size, i64& modified, i64& created) = 0;
	virtual Got attribute(std::string_view name, u32& type, std::string& value) = 0;
};

enum class Truth : u8 { False, True, Miss };
Truth evaluate(const Predicate& p, Entry& e);
Truth evaluate(const Term& t, Entry& e);

// Whether `text` matches; both are code points of what nfc() made. At most
// kPatternWork × (pieces + code points + 1) steps are made: with more it does not match. `work`:
// how many it were.
inline constexpr std::size_t kPatternWork = 64;
bool matches(const Pattern& p, std::u32string_view text, std::size_t* work = nullptr);

// The indexes of a volume, as plan() sees them.
class Indexes
{
  public:
	virtual ~Indexes() = default;
	// False: there is none of that name. `ready`: it is built.
	virtual bool index(std::string_view name, u32& type, bool& ready) = 0;
};

// The keys of an index that a driver walks: behind `from`, while a key does not begin with more
// than `to`. `open`: to the index's end.
struct Range {
	std::string from, to;
	bool open = false, never = false;
	bool has(std::string_view key) const;
};
struct Branch {
	std::vector<u16> terms;
	int driver = -1; // a term, or -1: all nodes
	Range range;
	u32 cost = 0;
};
struct Plan {
	std::vector<Branch> branches;
	bool scan = false; // one walk over all nodes in the place of the branches
	bool busy = false; // an index that it needs is being built
};

// The terms get their indexes' types (§4.3), which evaluate() then goes by. An operator that
// does not go with the type is kBadOperator.
Fault annotate(Predicate& p, Indexes& indexes);
// §4.5. kNoIndex: a branch has no index and `scan_allowed` is false; `out.busy` says whether one
// is on its way.
Fault plan(const Predicate& p, Indexes& indexes, bool scan_allowed, Plan& out);
// False: no name with this key (of the index of names, without the node's number) can make the
// term true, so its node need not be looked at. A walk over an index asks this about each key.
bool could(const Term& t, std::string_view key);
// Would this branch's driver have brought the entry? Miss: it cannot be said yet.
Truth brought(const Predicate& p, const Branch& b, Entry& e);
// The key under which a value is in an index of `type`, without the ino; empty: it is not in it.
std::string index_key(u32 type, u32 value_type, std::span<const u8> value);
std::string name_key(std::string_view name);

} // namespace kaos::query
