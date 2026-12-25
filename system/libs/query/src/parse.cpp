// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The text of a query (LLD-06.5 §4.1, §4.2, §4.4): the grammar, the values as numbers and as
// patterns, and matching.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <kaos/query/query.hpp>
#include <kaos/unicode/unicode.hpp>

namespace kaos::query {

namespace {

bool blank(char c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}
// What an attribute's name is made of when it has no quotes; a value may have a pattern's signs.
bool bare(char c, bool value)
{
	const auto u = static_cast<unsigned char>(c);
	if (u >= 0x80 || (u >= '0' && u <= '9') || (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z')) {
		return true;
	}
	switch (c) {
	case '_':
	case ':':
	case '.':
	case '-':
	case '/':
		return true;
	case '*':
	case '?':
	case '[':
	case ']':
	case '^':
	case '\\':
	case '@':
	case '+':
	case '%':
		return value;
	default:
		return false;
	}
}

std::span<const u8> bytes(std::string_view s)
{
	return {reinterpret_cast<const u8*>(s.data()), s.size()};
}

// NFC, folded or not, as code points. False: it is no UTF-8.
bool points(std::string_view text, bool fold, std::u32string& out)
{
	out.clear();
	// ASCII is its own NFC, and only its capitals are folded.
	if (std::all_of(text.begin(), text.end(), [](char c) { return c > 0 && u8(c) < 0x80; })) {
		out.reserve(text.size());
		for (const char c : text) {
			out.push_back(char32_t(fold && c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
		}
		return true;
	}
	if (!unicode::utf8_valid(bytes(text))) {
		return false;
	}
	std::string made(text.size() * 3 + 16, '\0');
	for (;;) {
		const unicode::Result r =
		    unicode::nfc(unicode::latest(), bytes(text),
			             {reinterpret_cast<u8*>(made.data()), made.size()}, fold);
		if (r.whole) {
			made.resize(r.size);
			break;
		}
		made.resize(made.size() * 2);
	}
	for (std::size_t at = 0; at < made.size();) {
		std::size_t used = 0;
		out.push_back(unicode::utf8_next(bytes(made).subspan(at), used));
		at += used;
	}
	return true;
}

// One code point as folding leaves it, if that is one code point.
char32_t folded(char32_t cp)
{
	char32_t to[3]{};
	return unicode::fold(unicode::latest(), cp, to) == 1 ? to[0] : cp;
}

// §4.4. `raw` is the value with its `\`. 0, or the place in `raw` of a bad class + 1.
std::size_t compile(std::string_view raw, bool fold, Pattern& out)
{
	out = {};
	std::string run;
	bool first = true;
	const auto flush = [&](bool sign) {
		if (first) {
			out.head = run;
			first = false;
		}
		std::u32string cps;
		(void)points(run, fold, cps); // the whole text was checked before
		for (const char32_t cp : cps) {
			Piece p;
			p.cp = cp;
			out.pieces.push_back(std::move(p));
		}
		run.clear();
		out.plain = out.plain && !sign;
	};
	for (std::size_t at = 0; at < raw.size(); at++) {
		const char c = raw[at];
		if (c == '\\' && at + 1 < raw.size()) {
			run += raw[++at];
		} else if (c == '*' || c == '?') {
			flush(true);
			Piece p;
			p.kind = c == '*' ? Piece::Star : Piece::Any;
			// `**` is `*`.
			if (p.kind != Piece::Star || out.pieces.empty() ||
			    out.pieces.back().kind != Piece::Star) {
				out.pieces.push_back(std::move(p));
			}
		} else if (c == '[') {
			flush(true);
			const std::size_t open = at;
			Piece p;
			p.kind = Piece::Class;
			at++;
			if (at < raw.size() && raw[at] == '^') {
				p.negated = true;
				at++;
			}
			// Its members, one code point each, with `\` before one that is a sign here.
			std::u32string members;
			std::vector<bool> dash;
			bool closed = false;
			while (at < raw.size()) {
				if (raw[at] == ']') {
					closed = true;
					break;
				}
				const bool escaped = raw[at] == '\\' && at + 1 < raw.size();
				at += escaped ? 1 : 0;
				std::size_t used = 0;
				const char32_t cp = unicode::utf8_next(bytes(raw).subspan(at), used);
				members.push_back(cp);
				dash.push_back(!escaped && cp == U'-');
				at += used;
			}
			if (!closed || members.empty()) {
				return open + 1;
			}
			for (std::size_t i = 0; i < members.size(); i++) {
				char32_t low = members[i], high = low;
				if (i + 2 < members.size() && dash[i + 1]) {
					high = members[i + 2];
					i += 2;
				}
				if (high < low) {
					return open + 1;
				}
				p.ranges.emplace_back(low, high);
				if (fold) {
					const char32_t a = folded(low), b = folded(high);
					if ((a != low || b != high) && a <= b) {
						p.ranges.emplace_back(a, b);
					}
				}
			}
			out.pieces.push_back(std::move(p));
		} else {
			run += c;
		}
	}
	flush(false);
	return 0;
}

Number number_of(const std::string& text)
{
	Number n;
	const char* s = text.c_str();
	const bool negative = *s == '-';
	const char* d = s + (negative ? 1 : 0);
	if (d[0] == '0' && (d[1] == 'x' || d[1] == 'X') && d[2] != '\0') {
		unsigned __int128 v = 0;
		for (const char* h = d + 2; *h != '\0'; h++) {
			const int digit = *h >= '0' && *h <= '9'   ? *h - '0'
			                  : *h >= 'a' && *h <= 'f' ? *h - 'a' + 10
			                  : *h >= 'A' && *h <= 'F' ? *h - 'A' + 10
			                                           : -1;
			if (digit < 0 || v >> 96 != 0) {
				return n;
			}
			v = v << 4 | unsigned(digit);
		}
		n.is = n.whole = true;
		n.floor = negative ? -static_cast<__int128>(v) : static_cast<__int128>(v);
		n.real = static_cast<double>(n.floor);
		return n;
	}
	// digits [ . digits ] [ e [+|-] digits ]
	const char* at = d;
	std::size_t digits = 0;
	bool plain = true;
	unsigned __int128 v = 0;
	for (; *at >= '0' && *at <= '9'; at++, digits++) {
		v = digits < 30 ? v * 10 + unsigned(*at - '0') : v;
	}
	if (digits == 0) {
		return n;
	}
	if (*at == '.') {
		plain = false;
		std::size_t more = 0;
		for (at++; *at >= '0' && *at <= '9'; at++, more++) {
		}
		if (more == 0) {
			return n;
		}
	}
	if (*at == 'e' || *at == 'E') {
		plain = false;
		at += at[1] == '+' || at[1] == '-' ? 2 : 1;
		std::size_t more = 0;
		for (; *at >= '0' && *at <= '9'; at++, more++) {
		}
		if (more == 0) {
			return n;
		}
	}
	if (*at != '\0') {
		return n;
	}
	n.is = true;
	if (plain && digits < 30) {
		n.whole = true;
		n.floor = negative ? -static_cast<__int128>(v) : static_cast<__int128>(v);
		n.real = static_cast<double>(n.floor);
		return n;
	}
	n.real = std::strtod(s, nullptr);
	const double limit = 0x1p100;
	if (!(n.real > -limit && n.real < limit)) {
		const __int128 edge =
		    static_cast<__int128>(u64{1} << 50) * static_cast<__int128>(u64{1} << 50);
		n.floor = n.real < 0 ? -edge : edge;
		return n; // not whole: no integer is equal to it
	}
	const double down = std::floor(n.real);
	n.floor = static_cast<__int128>(down);
	n.whole = down == n.real;
	return n;
}

Op negated(Op op)
{
	switch (op) {
	case Op::Eq:
		return Op::Ne;
	case Op::Ne:
		return Op::Eq;
	case Op::Like:
		return Op::NotLike;
	case Op::NotLike:
		return Op::Like;
	case Op::Lt:
		return Op::Ge;
	case Op::Le:
		return Op::Gt;
	case Op::Gt:
		return Op::Le;
	default:
		return Op::Lt;
	}
}

struct Parser {
	std::string_view s;
	Predicate& p;
	std::size_t at = 0;
	u32 depth = 0;
	Fault fault{};

	bool fail(Error e, std::size_t place)
	{
		if (fault.error == kNone) {
			fault = {e, u32(place)};
		}
		return false;
	}
	void blanks()
	{
		while (at < s.size() && blank(s[at])) {
			at++;
		}
	}
	bool deeper() { return ++depth <= kDepth || fail(kTooLong, at); }
	// `not`: a `!` stands before it, so it is made of the opposite (§4.3).
	bool query(Node& out, bool not_) { return list(out, not_, "||", Node::Or); }
	bool list(Node& out, bool not_, std::string_view sign, Node::Kind kind)
	{
		std::vector<Node> kids;
		for (;;) {
			Node kid;
			if (!(kind == Node::Or ? list(kid, not_, "&&", Node::And) : unary(kid, not_))) {
				return false;
			}
			kids.push_back(std::move(kid));
			blanks();
			if (s.substr(at, 2) != sign) {
				break;
			}
			at += 2;
		}
		if (kids.size() == 1) {
			out = std::move(kids[0]);
			return true;
		}
		out.kind = (kind == Node::Or) != not_ ? Node::Or : Node::And;
		out.kids = std::move(kids);
		return true;
	}
	bool unary(Node& out, bool not_)
	{
		blanks();
		if (at < s.size() && s[at] == '!') {
			at++;
			const bool good = deeper() && unary(out, !not_);
			depth--;
			return good;
		}
		if (at < s.size() && s[at] == '(') {
			at++;
			if (!deeper() || !query(out, not_)) {
				return false;
			}
			depth--;
			blanks();
			if (at >= s.size() || s[at] != ')') {
				return fail(kParenMissing, at);
			}
			at++;
			return true;
		}
		return term(out, not_);
	}
	// A quoted text without its quotes, or a bare one; both with their `\`. False: none is here.
	bool text(std::string& raw, bool value, bool& open_quote)
	{
		raw.clear();
		open_quote = false;
		if (at < s.size() && (s[at] == '"' || s[at] == '\'')) {
			const char quote = s[at];
			std::size_t end = at + 1;
			while (end < s.size() && s[end] != quote) {
				end += s[end] == '\\' ? 2 : 1;
			}
			if (end >= s.size()) {
				open_quote = true;
				return false;
			}
			raw = s.substr(at + 1, end - at - 1);
			at = end + 1;
			return true;
		}
		const std::size_t from = at;
		while (at < s.size() && bare(s[at], value)) {
			at += s[at] == '\\' && at + 1 < s.size() ? 2 : 1;
		}
		raw = s.substr(from, at - from);
		return at != from;
	}
	bool term(Node& out, bool not_)
	{
		const std::size_t place = at;
		std::string raw;
		bool open = false;
		if (!text(raw, false, open)) {
			return fail(open ? kQuoteOpen : kAttributeExpected, at);
		}
		Term t;
		t.place = u32(place);
		for (std::size_t i = 0; i < raw.size(); i++) {
			i += raw[i] == '\\' && i + 1 < raw.size() ? 1 : 0;
			t.attribute += raw[i];
		}
		blanks();
		static constexpr struct {
			std::string_view text;
			Op op;
		} kOps[] = {{"!~=", Op::NotLike}, {"==", Op::Eq}, {"!=", Op::Ne},
		            {"~=", Op::Like},     {"<=", Op::Le}, {">=", Op::Ge},
		            {"<", Op::Lt},        {">", Op::Gt},  {"=", Op::Eq}};
		bool found = false;
		for (const auto& each : kOps) {
			if (s.substr(at, each.text.size()) == each.text) {
				t.op = each.op;
				at += each.text.size();
				found = true;
				break;
			}
		}
		if (!found) {
			return fail(kOperatorExpected, at);
		}
		blanks();
		const std::size_t value_at = at;
		if (!text(raw, true, open)) {
			return fail(open ? kQuoteOpen : kValueExpected, at);
		}
		const std::size_t inside = value_at + (s[value_at] == '"' || s[value_at] == '\'' ? 1 : 0);
		for (std::size_t i = 0; i < raw.size(); i++) {
			i += raw[i] == '\\' && i + 1 < raw.size() ? 1 : 0;
			t.literal += raw[i];
		}
		t.number = number_of(t.literal);
		if (not_) {
			t.op = negated(t.op);
		}
		const bool pattern =
		    t.op == Op::Eq || t.op == Op::Ne || t.op == Op::Like || t.op == Op::NotLike;
		if (pattern) {
			const std::size_t bad = compile(raw, false, t.exact);
			if (bad != 0) {
				return fail(kBadClass, inside + bad - 1);
			}
#if defined(KAOS_QUERY_FLAW_NO_FOLD)
			(void)compile(raw, false, t.folded); // the control: the pattern's pieces as they are
#else
			(void)compile(raw, true, t.folded);
#endif
		}
		const bool like = t.op == Op::Like || t.op == Op::NotLike;
		if (like && pseudo(t.attribute) && t.attribute != kName) {
			return fail(kBadOperator, place);
		}
		if (p.terms.size() == kTerms) {
			return fail(kTooLong, place);
		}
		out.kind = Node::Leaf;
		out.term = u16(p.terms.size());
		p.terms.push_back(std::move(t));
		return true;
	}
};

} // namespace

bool pseudo(std::string_view attribute)
{
	return attribute == kName || attribute == kSize || attribute == kModified ||
	       attribute == kCreated;
}

Fault parse(std::string_view text, Predicate& out)
{
	out = {};
	if (text.size() > kQueryMax) {
		return {kTooLong, u32(kQueryMax)};
	}
	if (!unicode::utf8_valid(bytes(text))) {
		return {kValueExpected, 0}; // it is no text at all
	}
	Parser parser{text, out};
	if (parser.query(out.root, false)) {
		parser.blanks();
		if (parser.at != text.size()) {
			(void)parser.fail(kEndExpected, parser.at);
		}
	}
	if (parser.fault.error != kNone) {
		out = {};
	}
	return parser.fault;
}

// From left to right; at a `*` only the last one is remembered (§4.4), so the work is at most
// the product of the two lengths.
#if defined(KAOS_QUERY_FLAW_ALL_STARS)
namespace {
// The control: each `*` tries every length again for every one before it.
bool all_stars(const Pattern& p, std::u32string_view text, std::size_t piece, std::size_t at,
               std::size_t& steps)
{
	steps++;
	if (piece == p.pieces.size()) {
		return at == text.size();
	}
	const Piece& now = p.pieces[piece];
	if (now.kind == Piece::Star) {
		for (std::size_t skip = at; skip <= text.size(); skip++) {
			if (all_stars(p, text, piece + 1, skip, steps)) {
				return true;
			}
		}
		return false;
	}
	bool in = now.kind == Piece::Any;
	if (at < text.size() && now.kind == Piece::Literal) {
		in = now.cp == text[at];
	} else if (at < text.size() && now.kind == Piece::Class) {
		for (const auto& [low, high] : now.ranges) {
			in = in || (text[at] >= low && text[at] <= high);
		}
		in = in != now.negated;
	}
	return at < text.size() && in && all_stars(p, text, piece + 1, at + 1, steps);
}
} // namespace
#endif

bool matches(const Pattern& p, std::u32string_view text, std::size_t* work)
{
#if defined(KAOS_QUERY_FLAW_ALL_STARS)
	std::size_t made = 0;
	const bool yes = all_stars(p, text, 0, 0, made);
	if (work != nullptr) {
		*work = made;
	}
	return yes;
#else
	const std::size_t most = kPatternWork * (p.pieces.size() + text.size() + 1);
	std::size_t steps = 0;
	const auto told = [&](bool yes) {
		if (work != nullptr) {
			*work = steps;
		}
		return yes;
	};
	const auto one = [](const Piece& piece, char32_t cp) {
		if (piece.kind == Piece::Any) {
			return true;
		}
		if (piece.kind == Piece::Literal) {
			return piece.cp == cp;
		}
		bool in = false;
		for (const auto& [low, high] : piece.ranges) {
			in = in || (cp >= low && cp <= high);
		}
		return in != piece.negated;
	};
	std::size_t at = 0, piece = 0;
	std::size_t star = SIZE_MAX, star_at = 0;
	while (at < text.size()) {
		if (++steps > most) {
			steps = most;
			return told(false);
		}
		if (piece < p.pieces.size() && p.pieces[piece].kind == Piece::Star) {
			star = piece++;
			star_at = at;
		} else if (piece < p.pieces.size() && one(p.pieces[piece], text[at])) {
			piece++;
			at++;
		} else if (star != SIZE_MAX) {
			piece = star + 1;
			at = ++star_at;
		} else {
			return told(false);
		}
	}
	while (piece < p.pieces.size() && p.pieces[piece].kind == Piece::Star) {
		piece++;
	}
	return told(piece == p.pieces.size());
#endif
}

namespace detail {
bool points(std::string_view text, bool fold, std::u32string& out)
{
	return kaos::query::points(text, fold, out);
}
} // namespace detail

} // namespace kaos::query
