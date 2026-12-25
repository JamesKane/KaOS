// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A terminal's line discipline (LLD-10.4 §8, `pty.lines`): a table made from the text of
// POSIX.1-2024, chapter 11, and what a screen shows afterwards.
#include "kaos/pty/line.hpp"

#include <algorithm>
#include <cstring>
#include <kaos/ktest/ktest.hpp>
#include <random>
#include <string>
#include <vector>

using namespace kaos::pty;
using std::string;

namespace {

struct Sink final : LineSink {
	string entries; // each with its end: <>
	string shown, signals;
	int flushes = 0;
	void entry(std::span<const std::byte> bytes) override
	{
		entries += "<" + string(reinterpret_cast<const char*>(bytes.data()), bytes.size()) + ">";
	}
	void echo(std::string_view text) override { shown += text; }
	void signal(int n) override { signals += std::to_string(n) + ";"; }
	void flush(bool output_too) override { flushes += output_too ? 2 : 1; }
};

// A screen of one character for each cell, whose cursor \b, \r and tabs move.
string screen(const string& text, std::size_t column = 0)
{
	std::vector<string> cells(column, " ");
	string above;
	const auto end_line = [&] {
		while (!cells.empty() && cells.back() == " ") {
			cells.pop_back();
		}
		for (const string& s : cells) {
			above += s;
		}
	};
	std::size_t at = column;
	for (std::size_t i = 0; i < text.size(); i++) {
		const char c = text[i];
		if (c == '\b') {
			at -= at != 0;
		} else if (c == '\r') {
			at = 0;
		} else if (c == '\n') {
			end_line();
			above += '\n';
			cells.assign(at, " ");
		} else if (c == '\t') {
			at = (at / 8 + 1) * 8;
			cells.resize(std::max(cells.size(), at), " ");
		} else if (c != '\a') {
			string s(1, c);
			while (i + 1 < text.size() &&
			       (static_cast<unsigned char>(text[i + 1]) & 0xC0U) == 0x80U) {
				s += text[++i];
			}
			cells.resize(std::max(cells.size(), at + 1), " ");
			cells[at++] = s;
		}
	}
	end_line();
	return above;
}

// The first thing that went wrong, to be read; the test library keeps the pointer.
const char* difference(const string& typed, const string& got, const string& want)
{
	static string text;
	if (got != want && text.empty()) {
		for (const char c : string("typed ")
		                        .append(typed)
		                        .append(": ")
		                        .append(got)
		                        .append(" and not ")
		                        .append(want)) {
			const auto b = static_cast<unsigned char>(c);
			if (b < 0x20 || b == 0x7F) {
				text += '^';
			}
			text += b < 0x20 || b == 0x7F ? char(b ^ 0x40U) : c;
		}
	}
	return text.c_str();
}

using Change = void (*)(Attributes&);
void as_it_is(Attributes&)
{
}
template <std::uint32_t Bits> void without(Attributes& a)
{
	a.lflag &= ~Bits;
}

struct Row {
	const char* typed = "";
	const char* entries = "";
	const char* screen = "";
	const char* signals = "";
	Change change = as_it_is;
};
#define FLAGS(...) [](Attributes& a) { __VA_ARGS__; }

const Row kRows[] = {
    // Lines: a read waits for the end of one (11.1.6).
    {"abc", "", "abc"},
    {"abc\n", "<abc\n>", "abc\n"},
    {"ab\ncd\ne", "<ab\n><cd\n>", "ab\ncd\ne"},
    {"\n", "<\n>", "\n"},
    {"a;b", "<a;>", "a;b", "", FLAGS(a.chars[kEol] = ';')},
    {"a;b", "<a;>", "a;b", "", FLAGS(a.chars[kEol2] = ';')},
    {"a;b", "", "a;b", "", FLAGS(a.chars[kEol2] = ';'; a.lflag &= ~kIexten)},
    // End-of-file: only at the start of a line, and else the line without an end.
    {"\4", "<>", ""},
    {"abc\4", "<abc>", "abc"},
    {"abc\4\4", "<abc><>", "abc"},
    {"a\n\4", "<a\n><>", "a\n"},
    // ERASE takes one character, KILL the line, and neither goes beyond its start.
    {"abc\177d\n", "<abd\n>", "abd\n"},
    {"a\177\177\177b\n", "<b\n>", "b\n"},
    {"a\nb\177\177c\n", "<a\n><c\n>", "a\nc\n"},
    {"a\303\244\177b\n", "<ab\n>", "ab\n"}, // ä is one
    {"\342\202\254\177\n", "<\n>", "\n"},
    {"a\303\244\177\n", "<a\303\n>", "a\303\244\n", "",
	 FLAGS(a.iflag &= ~kIutf8; a.lflag &= ~kEchoe)},
    {"ab\tc\177\177d\n", "<abd\n>", "abd\n"}, // a tab is as wide as it was
    {"\t\177x\n", "<x\n>", "x\n"},
    {"a\26\1\177b\n", "<ab\n>", "ab\n"}, // and ^A two
    {"one two\25three\n", "<three\n>", "three\n"},
    {"one\25two\n", "<two\n>", "one^U\ntwo\n", "", FLAGS(a.lflag &= ~kEchoke; a.lflag |= kEchok)},
    {"one\25two\n", "<two\n>", "one^Utwo\n", "", FLAGS(a.lflag &= ~kEchoke)},
    {"one two  \27three\n", "<one three\n>", "one three\n"},
    {"one\27\27\27x\n", "<x\n>", "x\n"},
    {"one\27x\n", "<one\27x\n>", "one^Wx\n", "", without<kIexten>},
    {"ab\22c\n", "<abc\n>", "ab^R\nabc\n"},
    // LNEXT: the next one means nothing.
    {"a\26\177b\n", "<a\177b\n>", "a^?b\n"},
    {"a\26\3b\n", "<a\3b\n>", "a^Cb\n"},
    {"a\26\nb\n", "<a\nb\n>", "a\nb\n"},
    {"a\26\4b\n", "<a\4b\n>", "a^Db\n"},
    // Signals. What was typed is dropped, but for NOFLSH.
    {"ab\3cd\n", "<cd\n>", "ab^Ccd\n", "2;"},
    {"ab\34c\n", "<c\n>", "ab^\\c\n", "3;"},
    {"ab\32c\n", "<c\n>", "ab^Zc\n", "18;"},
    {"ab\3c\n", "<abc\n>", "ab^Cc\n", "2;", FLAGS(a.lflag |= kNoflsh)},
    {"ab\3c\n", "<ab\3c\n>", "ab^Cc\n", "", without<kIsig>},
    {"a\3", "<a\3>", "a^C", "", FLAGS(a.chars[kIntr] = kNoChar; a.lflag &= ~kIcanon)},
    {"\177", "", "", "2;", FLAGS(a.chars[kIntr] = 0x7F; a.lflag &= ~kEchoctl & ~kEcho)},
    // Carriage return.
    {"a\r", "<a\n>", "a\n"},
    {"a\rb\n", "<a\rb\n>", "a^Mb\n", "", FLAGS(a.iflag &= ~kIcrnl)},
    {"a\rb\n", "<ab\n>", "ab\n", "", FLAGS(a.iflag |= kIgncr)},
    {"a\nb\r", "<a\rb\n>", "a^Mb\n", "", FLAGS(a.iflag |= kInlcr)},
    // No echo, or only of the end.
    {"secret\177\177\25x\n", "<x\n>", "", "", without<kEcho>},
    {"secret\n", "<secret\n>", "\n", "", FLAGS(a.lflag &= ~kEcho; a.lflag |= kEchonl)},
    // Raw: what came together is there at once, and nothing in it is special.
    {"ab\177\25\4\n\27", "<ab\177\25\4\n\27>", "", "", FLAGS(a.lflag = 0)},
    {"a\3b", "<b>", "a^Cb", "2;", without<kIcanon>},
    {"a\23b\21c", "<abc>", "", "", FLAGS(a.lflag = 0)},
    {"a\23b\21c", "<a\23b\21c>", "", "", FLAGS(a.lflag = 0; a.iflag = 0)},
};

} // namespace

KTEST_CASE(pty, lines)
{
	for (const Row& row : kRows) {
		Attributes a;
		row.change(a);
		Sink sink;
		LineDiscipline line(sink, a);
		line.input(std::as_bytes(std::span(row.typed, std::strlen(row.typed))));
		const string got = sink.entries + "~" + screen(sink.shown) + "~" + sink.signals;
		const string want = string(row.entries) + "~" + row.screen + "~" + row.signals;
		CHECK_MSG(got == want, difference(row.typed, got, want));
		// A key at a time is the same, but in raw mode.
		if ((a.lflag & kIcanon) != 0) {
			Sink other;
			LineDiscipline slow(other, a);
			for (const char* c = row.typed; *c != 0; c++) {
				slow.input(std::as_bytes(std::span(c, 1)));
			}
			CHECK(other.entries == sink.entries && other.shown == sink.shown);
		}
	}
}

KTEST_CASE(pty, modes)
{
	Sink sink;
	LineDiscipline line(sink);
	const auto type = [&](const char* text) {
		line.input(std::as_bytes(std::span(text, std::strlen(text))));
	};
	// What is typed already can be read when lines are switched off.
	type("abc");
	Attributes raw = line.attributes();
	raw.lflag &= ~kIcanon;
	line.set(raw);
	CHECK(sink.entries == "<abc>");
	line.set({});
	type("x");
	line.drop_line();
	type("y\n");
	CHECK(sink.entries == "<abc><y\n>");
	// ^S and ^Q; a signal, and the end of IXON, let it go on too.
	CHECK(!line.stopped());
	type("\23");
	CHECK(line.stopped());
	type("\21");
	CHECK(!line.stopped());
	type("\23\3");
	CHECK(!line.stopped() && sink.flushes == 2);
	type("\32");
	CHECK(sink.flushes == 3); // ^Z leaves the output
	type("\23");
	Attributes no_stop;
	no_stop.iflag &= ~kIxon;
	line.set(no_stop);
	CHECK(!line.stopped());
}

KTEST_CASE(pty, long_lines)
{
	Sink sink;
	LineDiscipline line(sink);
	const string much(3000, 'a');
	line.input(std::as_bytes(std::span(much)));
	CHECK(sink.entries.empty() && sink.shown.ends_with('\a'));
	line.input(std::as_bytes(std::span("\n", 1)));
	CHECK(sink.entries == "<" + string(kLineMax - 1, 'a') + "\n>");
	Attributes raw;
	raw.lflag = 0;
	Sink all;
	LineDiscipline quick(all, raw);
	quick.input(std::as_bytes(std::span(much)));
	CHECK(std::ranges::count(all.entries, 'a') == 3000);
}

// The output, and that the column is known where a line begins behind a prompt.
KTEST_CASE(pty, output)
{
	Sink sink;
	LineDiscipline line(sink);
	string shown;
	const auto print = [&](std::string_view text) {
		for (const char c : text) {
			const std::string_view other = line.output(c);
			other.empty() ? shown += c : shown += other;
		}
	};
	print("a\nb\r\n");
	CHECK(shown == "a\r\nb\r\r\n");
	print("sh> ");
	line.input(std::as_bytes(std::span("\tx\177\177y", 5)));
	CHECK(screen(sink.shown, 4) == "    y");
	Attributes plain;
	plain.oflag = 0;
	line.set(plain);
	shown.clear();
	print("a\n");
	CHECK(shown == "a\n");
}

// Whatever is typed, with whatever flags: no line is longer than it may be, and what is on the
// screen is what is in the line.
KTEST_CASE(pty, random)
{
	std::mt19937 rng(unsigned(kt_.seed) + 1);
	const string keys = "abc \t\177\25\27\n\303\244\26\1x";
	for (int round = 0; round < 2000; round++) {
		Sink sink;
		LineDiscipline line(sink);
		string typed;
		for (int i = 0; i < 40; i++) {
			const char c = keys[rng() % keys.size()];
			if (c == '\303' || c == '\244') {
				typed += "\303\244";
			} else if (c == '\26') {
				typed += "\26\1";
			} else if (c != '\1') {
				typed += c;
			}
		}
		line.input(std::as_bytes(std::span(typed)));
		sink.entries.clear();
		// The last line on the screen, and what a read then gets of it.
		string last = screen(sink.shown);
		last = last.substr(last.rfind('\n') + 1);
		line.input(std::as_bytes(std::span("|\n", 2)));
		string want;
		for (const char c : sink.entries.substr(1, sink.entries.size() - 3)) {
			if (c == '\t') {
				std::size_t cells = 0;
				for (const char w : want) {
					cells += (static_cast<unsigned char>(w) & 0xC0U) != 0x80U;
				}
				want.append(8 - cells % 8, ' ');
			} else {
				want += c == '\1' ? string("^A") : string(1, c);
			}
		}
		want.pop_back(); // the |
		while (want.ends_with(' ')) {
			want.pop_back();
		}
		CHECK_MSG(last == want, difference(typed, last, want));
	}
}
