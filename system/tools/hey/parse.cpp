// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The line (LLD-04.5 §4.5). The shell has cut it into words, and has taken its own quotes away:
// what is still quoted here is quoted for hey.
#include "hey.hpp"

#include <AppDefs.h>
#include <GraphicsDefs.h>
#include <Rect.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <limits>
#include <string_view>

namespace hey {

namespace {

using std::string;
using std::string_view;

bool same_word(string_view a, string_view b)
{
	return std::ranges::equal(a, b, [](char x, char y) {
		return std::tolower(static_cast<unsigned char>(x)) ==
		       std::tolower(static_cast<unsigned char>(y));
	});
}
bool quoted(string_view s)
{
	return s.size() >= 2 && s.front() == '"' && s.back() == '"';
}
string_view bare(string_view s)
{
	return quoted(s) ? s.substr(1, s.size() - 2) : s;
}
string_view trimmed(string_view s)
{
	while (!s.empty() && s.front() == ' ') {
		s.remove_prefix(1);
	}
	while (!s.empty() && s.back() == ' ') {
		s.remove_suffix(1);
	}
	return s;
}
bool digits(string_view s)
{
	return !s.empty() && std::ranges::all_of(s, [](char c) { return c >= '0' && c <= '9'; });
}
void must(status_t status, const char* what)
{
	if (status != B_OK) {
		throw Mistake(string("cannot add ") + what);
	}
}

// All of it is a whole number, in decimal or hexadecimal.
bool whole(string_view s, int64& value)
{
	const string text(s);
	const size_t from = text.starts_with('-') || text.starts_with('+') ? 1 : 0;
	if (text.size() <= from || std::isdigit(static_cast<unsigned char>(text[from])) == 0) {
		return false;
	}
	const bool hex = text.size() > from + 2 && text[from] == '0' &&
	                 (text[from + 1] == 'x' || text[from + 1] == 'X');
	char* end = nullptr;
	errno = 0;
	value = std::strtoll(text.c_str(), &end, hex ? 16 : 10);
	return errno == 0 && *end == '\0';
}
bool floating(string_view s, double& value)
{
	const string text(s);
	if (!std::ranges::all_of(text, [](char c) {
		    return std::isdigit(static_cast<unsigned char>(c)) != 0 ||
			       string_view("+-.eE").contains(c);
	    })) {
		return false; // no "inf", no "nan"
	}
	char* end = nullptr;
	value = std::strtod(text.c_str(), &end);
	return !text.empty() && *end == '\0';
}
int32 number(string_view s)
{
	int64 value = 0;
	if (!whole(trimmed(s), value) || value < std::numeric_limits<int32>::min() ||
	    value > std::numeric_limits<int32>::max()) {
		throw Mistake("not a number: " + string(s));
	}
	return int32(value);
}

class Words
{
  public:
	explicit Words(std::span<const string> all) : all_(all) {}
	bool end() const { return at_ >= all_.size() && rest_.empty(); }
	// The next one, or what is left of it.
	string_view peek() const
	{
		if (!rest_.empty()) {
			return rest_;
		}
		return at_ < all_.size() ? string_view(all_[at_]) : string_view();
	}
	bool begun() const { return !rest_.empty(); } // it is the rest of a word
	string take(const char* wanted)
	{
		if (end()) {
			throw Mistake(string(wanted) + " is missing");
		}
		string s(peek());
		if (rest_.empty()) {
			at_++;
		}
		rest_.clear();
		return s;
	}
	void put_back(string rest) { rest_ = std::move(rest); }
	bool is(string_view word) const { return !begun() && !end() && same_word(peek(), word); }
	bool skip(string_view word)
	{
		if (!is(word)) {
			return false;
		}
		at_++;
		return true;
	}

  private:
	std::span<const string> all_;
	size_t at_ = 0;
	string rest_;
};

// ---- Specifiers ---------------------------------------------------------------------------------

bool opens(char c)
{
	return c == '[' || c == '(';
}
bool closes(char c)
{
	return c == ']' || c == ')';
}
bool ends_specifiers(const Words& w)
{
	return w.end() || w.is("to") || w.is("with") || w.is("do") || w.is("and");
}

// What is between brackets, which may be several words of the shell.
string inside(Words& w)
{
	string text = w.take("a specifier").substr(1);
	bool in_quotes = false;
	for (size_t i = 0;; i++) {
		while (i >= text.size()) {
			if (w.end()) {
				throw Mistake("a bracket is not closed");
			}
			text += ' ' + w.take("a bracket");
		}
		if (text[i] == '"') {
			in_quotes = !in_quotes;
		} else if (closes(text[i]) && !in_quotes) {
			if (i + 1 < text.size()) {
				throw Mistake("what is this after a bracket: " + text.substr(i + 1));
			}
			return text.substr(0, i);
		}
	}
}

BMessage specifier(uint32 form, const string& property)
{
	BMessage m(form);
	must(m.AddString("property", property.c_str()), "a property");
	return m;
}
BMessage indexed(const string& property, int32 index)
{
	BMessage m = specifier(index < 0 ? B_REVERSE_INDEX_SPECIFIER : B_INDEX_SPECIFIER, property);
	must(m.AddInt32("index", index < 0 ? -index : index), "an index");
	return m;
}
// "3 to 7", both of them with it; "-5 to -1" counts from the end.
BMessage ranged(const string& property, int32 from, int32 to)
{
	if ((from < 0) != (to < 0) || to < from) {
		throw Mistake("a range goes from the lower to the higher one");
	}
	BMessage m = specifier(from < 0 ? B_REVERSE_RANGE_SPECIFIER : B_RANGE_SPECIFIER, property);
	must(m.AddInt32("index", from < 0 ? -from : from), "an index");
	must(m.AddInt32("range", to - from + 1), "a range");
	return m;
}
BMessage which(const string& property, string_view text)
{
	const bool minus = text.starts_with('-');
	if (digits(minus ? text.substr(1) : text)) {
		const int32 index = number(text);
		if (minus && index == 0) {
			throw Mistake("from the end the last one is -1");
		}
		return indexed(property, index);
	}
	if (text.starts_with('#') && digits(text.substr(1))) {
		BMessage m = specifier(B_ID_SPECIFIER, property);
		must(m.AddInt32("id", number(text.substr(1))), "an id");
		return m;
	}
	BMessage m = specifier(B_NAME_SPECIFIER, property);
	must(m.AddString("name", string(bare(text)).c_str()), "a name");
	return m;
}
// " to " outside of quotes.
size_t find_to(string_view text)
{
	bool in_quotes = false;
	for (size_t i = 0; i < text.size(); i++) {
		if (text[i] == '"') {
			in_quotes = !in_quotes;
		} else if (!in_quotes && i != 0 && text.size() - i >= 4 &&
		           same_word(text.substr(i, 4), " to ")) {
			return i;
		}
	}
	return string_view::npos;
}

void one_specifier(Words& w, BMessage& message)
{
	if (w.is("the")) {
		(void)w.take("a property");
	}
	string property = w.take("a property");
	if (const size_t at = property.find_first_of("[("); at != string::npos) {
		w.put_back(property.substr(at));
		property.resize(at);
	}
	if (property.empty()) {
		throw Mistake("a property is missing");
	}
	BMessage specifier_;
	if (!w.end() && !w.peek().empty() && opens(w.peek().front())) {
		const string text = inside(w);
		const string_view item = trimmed(text);
		if (item.empty()) {
			throw Mistake("there is nothing between the brackets");
		}
		if (const size_t to = find_to(item); to != string_view::npos) {
			specifier_ = ranged(property, number(item.substr(0, to)), number(item.substr(to + 4)));
		} else {
			specifier_ = which(property, item);
		}
#ifdef KAOS_HEY_FLAW_OF
	} else if (!ends_specifiers(w)) {
#else
	} else if (!ends_specifiers(w) && !w.is("of")) {
#endif
		specifier_ = which(property, w.take("a specifier"));
	} else {
		specifier_ = specifier(B_DIRECT_SPECIFIER, property);
	}
	must(message.AddSpecifier(&specifier_), "a specifier");
}
// "Title of Window 0": what is looked at last comes first.
void specifiers(Words& w, BMessage& message)
{
	do {
		one_specifier(w, message);
	} while (w.skip("of"));
}

// ---- Values -------------------------------------------------------------------------------------

struct IntegerType {
	const char* name;
	uint32 code;
	int64 least;
	uint64 most;
	int size;
};
constexpr IntegerType kIntegers[] = {
    {"int8", B_INT8_TYPE, INT8_MIN, INT8_MAX, 1},
    {"int16", B_INT16_TYPE, INT16_MIN, INT16_MAX, 2},
    {"int32", B_INT32_TYPE, INT32_MIN, INT32_MAX, 4},
    {"int64", B_INT64_TYPE, INT64_MIN, INT64_MAX, 8},
    {"uint8", B_UINT8_TYPE, 0, UINT8_MAX, 1},
    {"uint16", B_UINT16_TYPE, 0, UINT16_MAX, 2},
    {"uint32", B_UINT32_TYPE, 0, UINT32_MAX, 4},
    {"uint64", B_UINT64_TYPE, 0, UINT64_MAX, 8},
};
constexpr const char* kOthers[] = {"bool",   "float", "double",    "string",
                                   "BPoint", "BRect", "rgb_color", "file"};

const IntegerType* integer_type(string_view name)
{
	const auto* const found =
	    std::ranges::find_if(kIntegers, [&](const auto& t) { return same_word(t.name, name); });
	return found == std::end(kIntegers) ? nullptr : found;
}
bool type_name(string_view name)
{
	return integer_type(name) != nullptr ||
	       std::ranges::any_of(kOthers, [&](const char* t) { return same_word(t, name); });
}

void add_integer(BMessage& m, const char* field, const IntegerType& type, string_view text)
{
	uint64 bits = 0;
	int64 value = 0;
	bool good = whole(text, value);
	if (good) {
		good = value >= type.least && (value < 0 || uint64(value) <= type.most);
		bits = uint64(value);
	} else if (type.code == B_UINT64_TYPE && digits(text)) { // beyond int64
		errno = 0;
		bits = std::strtoull(string(text).c_str(), nullptr, 10);
		good = errno == 0;
	}
	if (!good) {
		throw Mistake(string(text) + " is not of the type " + type.name);
	}
	must(m.AddData(field, type.code, &bits, type.size), "a number"); // the machine is little-endian
}
template <size_t N> std::array<float, N> floats(string_view text, size_t least, const char* type)
{
	std::array<float, N> all{};
	size_t n = 0;
	for (bool more = true; more; n++) {
		const size_t comma = text.find(',');
		more = comma != string_view::npos;
		double value = 0;
		if (n >= N || !floating(trimmed(text.substr(0, comma)), value)) {
			n = 0;
			break;
		}
		all[n] = float(value);
		text.remove_prefix(more ? comma + 1 : text.size());
	}
	if (n < least) {
		throw Mistake(string("the numbers of a ") + type + " are not right");
	}
	return all;
}
bool truth(string_view text, bool& value)
{
	value = same_word(text, "true");
	return value || same_word(text, "false");
}

void add_typed(BMessage& m, const char* field, string_view type, string_view text,
               const OpenRef& open)
{
	const string_view plain = trimmed(text);
	double real = 0;
	if (const IntegerType* const integer = integer_type(type)) {
		add_integer(m, field, *integer, plain);
	} else if (same_word(type, "bool")) {
		bool value = false;
		int64 n = 0;
		if (!truth(plain, value)) {
			if (!whole(plain, n) || (n != 0 && n != 1)) {
				throw Mistake(string(plain) + " is not true or false");
			}
			value = n == 1;
		}
		must(m.AddBool(field, value), "a bool");
	} else if (same_word(type, "float") || same_word(type, "double")) {
		if (!floating(plain, real)) {
			throw Mistake("not a number: " + string(plain));
		}
		must(same_word(type, "float") ? m.AddFloat(field, float(real)) : m.AddDouble(field, real),
		     "a number");
	} else if (same_word(type, "string")) {
		must(m.AddString(field, string(quoted(plain) ? bare(plain) : text).c_str()), "a text");
	} else if (same_word(type, "BPoint")) {
		const auto v = floats<2>(plain, 2, "BPoint");
		must(m.AddPoint(field, BPoint(v[0], v[1])), "a point");
	} else if (same_word(type, "BRect")) {
		const auto v = floats<4>(plain, 4, "BRect");
		must(m.AddRect(field, BRect(v[0], v[1], v[2], v[3])), "a rectangle");
	} else if (same_word(type, "rgb_color")) {
		auto v = floats<4>(plain, 3, "rgb_color");
		if (std::ranges::count(plain, ',') == 2) {
			v[3] = 255;
		}
		for (const float f : v) {
			if (f < 0 || f > 255 || f != float(int(f))) {
				throw Mistake("a colour has whole numbers from 0 to 255");
			}
		}
		must(m.AddColor(field, make_color(uint8(v[0]), uint8(v[1]), uint8(v[2]), uint8(v[3]))),
		     "a colour");
	} else { // file
		const string path(bare(plain));
		entry_ref ref;
		if (path.empty() || !open || open(path, ref) != B_OK) {
			throw Mistake("cannot open " + path);
		}
		must(m.AddRef(field, &ref), "a file");
	}
}

void value(Words& w, BMessage& m, const string& field_, const OpenRef& open)
{
	const char* const field = field_.c_str();
	string text = w.take("a value");
	if (quoted(text)) {
		must(m.AddString(field, string(bare(text)).c_str()), "a text");
		return;
	}
	if (const size_t at = text.find_first_of("[(");
	    at != string::npos && type_name(string_view(text).substr(0, at))) {
		while (!closes(text.back())) { // BRect(0, 0, 10, 10) without the shell's quotes
			if (w.end()) {
				throw Mistake("a bracket is not closed");
			}
			text += ' ' + w.take("a value");
		}
		add_typed(m, field, string_view(text).substr(0, at),
		          string_view(text).substr(at + 1, text.size() - at - 2), open);
		return;
	}
	int64 n = 0;
	double real = 0;
	bool yes = false;
	if (whole(text, n)) {
		must(n >= INT32_MIN && n <= INT32_MAX ? m.AddInt32(field, int32(n)) : m.AddInt64(field, n),
		     "a number");
	} else if (text.contains('.') &&
	           std::ranges::any_of(text, [](char c) { return c >= '0' && c <= '9'; }) &&
	           floating(text, real)) {
		must(m.AddFloat(field, float(real)), "a number");
	} else if (truth(text, yes)) {
		must(m.AddBool(field, yes), "a bool");
	} else {
		must(m.AddString(field, text.c_str()), "a text");
	}
}

// "name=value", or a value alone.
void data(Words& w, BMessage& m, const char* without_a_name, const OpenRef& open)
{
	string text = w.take("a value");
	const size_t at = text.find('=');
	const bool named = at != string::npos && at != 0 &&
	                   std::ranges::all_of(string_view(text).substr(0, at), [](char c) {
		                   return std::isalnum(static_cast<unsigned char>(c)) != 0 ||
						          string_view("_:.-").contains(c);
	                   });
	const string field = named ? text.substr(0, at) : without_a_name;
	if (named) {
		text.erase(0, at + 1);
		if (text.empty()) { // name="", as the shell leaves it
			must(m.AddString(field.c_str(), ""), "a text");
			return;
		}
	}
	w.put_back(text);
	value(w, m, field, open);
}

// ---- Verbs --------------------------------------------------------------------------------------

struct Verb {
	const char* word;
	uint32 what;
};
constexpr Verb kVerbs[] = {
    {"do", B_EXECUTE_PROPERTY},    {"get", B_GET_PROPERTY},
    {"set", B_SET_PROPERTY},       {"create", B_CREATE_PROPERTY},
    {"delete", B_DELETE_PROPERTY}, {"count", B_COUNT_PROPERTIES},
    {"quit", B_QUIT_REQUESTED},    {"save", B_SAVE_REQUESTED},
    {"load", B_REFS_RECEIVED},     {"getsuites", B_GET_SUPPORTED_SUITES},
};

void verb(Words& w, Line& line)
{
	const string word = w.take("what to do");
	for (const Verb& v : kVerbs) {
		if (same_word(v.word, word)) {
			line.message.what = v.what;
			return;
		}
	}
	line.command = string(bare(word));
	const string& c = line.command;
	if (c.empty()) {
		throw Mistake("what to do is missing");
	}
	if (c.starts_with("0x") || c.starts_with("0X")) {
		int64 what = 0;
		if (!whole(c, what) || what <= 0 || what > UINT32_MAX) {
			throw Mistake(c + " is not a command");
		}
		line.message.what = uint32(what);
		line.command.clear();
	} else if (c.size() <= 4) {
		for (const char letter : c) {
			line.message.what = line.message.what << 8 | uint8(letter);
		}
	}
}

} // namespace

Line parse(std::span<const string> words, const OpenRef& open)
{
	Line line;
	Words w(words);
	for (; !w.end() && w.peek().starts_with('-'); (void)w.take("a target")) {
		if (w.is("-o")) {
			line.print = Print::result;
		} else if (w.is("-s")) {
			line.print = Print::nothing;
		} else {
			throw Mistake("there is no option " + string(w.peek()));
		}
	}
	const string target = w.take("a program");
	line.target = string(bare(target));
	if (line.target.empty()) {
		throw Mistake("a program is missing");
	}
	if (int64 team = 0; digits(target) && whole(target, team)) {
		line.team = team;
	}
	BMessage outer;
	if (w.skip("let")) {
		specifiers(w, outer);
		if (!w.skip("do")) {
			throw Mistake("after \"let\" and its specifiers comes \"do\"");
		}
	}
	verb(w, line);
	if (!ends_specifiers(w)) {
		(void)w.skip("of"); // getsuites of Window 0
		specifiers(w, line.message);
	}
	BMessage one;
	for (int32 i = 0; outer.FindMessage("specifiers", i, &one) == B_OK; i++) {
		must(line.message.AddSpecifier(&one), "a specifier");
	}
	const char* const field = line.message.what == B_REFS_RECEIVED ? "refs" : "data";
	if (w.skip("to")) {
		value(w, line.message, "data", open);
	}
	if (w.skip("with")) {
		do {
			data(w, line.message, field, open);
		} while (w.skip("and"));
	}
	if (!w.end()) {
		throw Mistake("what is this: " + string(w.peek()));
	}
	return line;
}

} // namespace hey
