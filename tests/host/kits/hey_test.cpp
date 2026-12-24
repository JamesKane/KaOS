// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// hey.parse (LLD-04.5 §8): the message that comes out of a line, and what is said of an answer.
#include "../../../system/tools/hey/hey.hpp"

#include <AppDefs.h>
#include <Looper.h>
#include <PropertyInfo.h>
#include <cstring>
#include <kaos/ktest/ktest.hpp>
#include <sstream>

namespace {

status_t open_it(const std::string& path, entry_ref& ref)
{
	return path == "/none" ? B_ENTRY_NOT_FOUND : (ref = entry_ref(1, 2, path.c_str()), B_OK);
}
// The words as a shell would give them: cut at '|'.
std::vector<std::string> words(const std::string& line)
{
	std::vector<std::string> all;
	std::istringstream in(line);
	for (std::string w; std::getline(in, w, '|');) {
		all.push_back(w);
	}
	return all;
}
std::string specifier(const BMessage& m)
{
	std::string property = m.GetString("property", "?");
	const std::string index = std::to_string(m.GetInt32("index", -99));
	switch (m.what) {
	case B_DIRECT_SPECIFIER:
		return property;
	case B_INDEX_SPECIFIER:
		return property + "[" + index + "]";
	case B_REVERSE_INDEX_SPECIFIER:
		return property + "[-" + index + "]";
	case B_RANGE_SPECIFIER:
		return property + "[" + index + "+" + std::to_string(m.GetInt32("range", -99)) + "]";
	case B_REVERSE_RANGE_SPECIFIER:
		return property + "[-" + index + "+" + std::to_string(m.GetInt32("range", -99)) + "]";
	case B_NAME_SPECIFIER:
		return property + "'" + m.GetString("name", "?") + "'";
	case B_ID_SPECIFIER:
		return property + "#" + std::to_string(m.GetInt32("id", -99));
	default:
		return "?";
	}
}
// What the line became, in a form to compare.
std::string became(const std::string& text)
{
	try {
		const std::vector<std::string> all = words(text);
		const hey::Line line = hey::parse(all, open_it);
		std::string s = line.target + (line.team ? "#" : "") + " ";
		for (int shift = 24; shift >= 0; shift -= 8) {
			const auto c = char(line.message.what >> shift);
			s += c == '\0' ? '0' : c;
		}
		s += line.command.empty() ? "" : " (" + line.command + ")";
		BMessage one;
		for (int32 i = 0; line.message.FindMessage("specifiers", i, &one) == B_OK; i++) {
			s += " " + specifier(one);
		}
		BMessage rest(line.message);
		(void)rest.RemoveName("specifiers");
		std::string fields = hey::text_of(rest, hey::Print::all);
		for (char& c : fields) {
			c = c == '\n' ? ';' : c;
		}
		return s + (fields.empty() ? "" : " | " + fields);
	} catch (const hey::Mistake& mistake) {
		return std::string("mistake: ") + mistake.what();
	}
}
type_code type_of_data(const std::string& text)
{
	const std::vector<std::string> all = words(text);
	type_code type = 0;
	(void)hey::parse(all, open_it).message.GetInfo("data", &type);
	return type;
}

} // namespace

KTEST_CASE(hey, parse)
{
	struct Example {
		const char* line;
		const char* is;
	};
	static constexpr Example kExamples[] = {
	    // As the old tool's text has them.
	    {"Eddie|quit", "Eddie _QRQ"},
	    {"Tracker|count|Window", "Tracker PCNT Window"},
	    {"Eddie|get|Window|0", "Eddie PGET Window[0]"},
	    {"Eddie|get|Window|[0]", "Eddie PGET Window[0]"},
	    {"Eddie|get|Window|(0)", "Eddie PGET Window[0]"},
	    {"Eddie|get|Window[0]", "Eddie PGET Window[0]"},
	    {"Eddie|get|Title|of|Window|0", "Eddie PGET Title Window[0]"},
	    {"Eddie|let|Window|0|do|get|Title", "Eddie PGET Title Window[0]"},
	    {"Eddie|set|Title|of|Window|0|to|new title",
		 "Eddie PSET Title Window[0] | data: \"new title\";"},
	    {"Eddie|set|Frame|of|Window|0|to|BRect(100,100,500,500)",
		 "Eddie PSET Frame Window[0] | data: BRect(100, 100, 500, 500);"},
	    {"Eddie|set|Frame|of|Window|0|to|BRect[100,|100,|500,|500]",
		 "Eddie PSET Frame Window[0] | data: BRect(100, 100, 500, 500);"},
	    {"application/x-vnd.Be-NPOS|get|URL|of|Window|1",
		 "application/x-vnd.Be-NPOS PGET URL Window[1]"},
	    {"Becasso|get|AspectRatio|of|Canvas|0", "Becasso PGET AspectRatio Canvas[0]"},
	    {"Becasso|create|Canvas|with|Name=MyCanvas|and|Size=BRect(0,0,100,100)",
		 "Becasso PCRT Canvas | Name: \"MyCanvas\";Size: BRect(0, 0, 100, 100);"},
	    {"Becasso|MyCommand|with|Name=foo", "Becasso 0000 (MyCommand) | Name: \"foo\";"},
	    {"Tracker|load|with|file(/boot/home)", "Tracker _RRC | refs: file /boot/home;"},
	    {"Tracker|getsuites|of|Window|0", "Tracker SUIT Window[0]"},
	    {"Tracker|getsuites", "Tracker SUIT"},
	    {"Tracker|get|Entry|[3 to 5]|of|Window|\"Desk top\"",
		 "Tracker PGET Entry[3+3] Window'Desk top'"},
	    // Its corners.
	    {"Eddie|GET|the|Title|OF|the|Window|0", "Eddie PGET Title Window[0]"},
	    {"Eddie|get|Text[0|to|10]|of|View|text|of|Window|-1",
		 "Eddie PGET Text[0+11] View'text' Window[-1]"},
	    {"Eddie|get|Text[-5 to -1]", "Eddie PGET Text[-5+5]"},
	    {"Eddie|get|Window|\"3\"", "Eddie PGET Window'3'"},
	    {"Eddie|get|Window|[\"of ] it\"]", "Eddie PGET Window'of ] it'"},
	    {"Eddie|get|Window|\"of\"", "Eddie PGET Window'of'"},
	    {"Eddie|get|Looper|#12", "Eddie PGET Looper#12"},
	    {"Eddie|get|Looper|#x", "Eddie PGET Looper'#x'"},
	    {"Eddie|get|Window|a (b)", "Eddie PGET Window'a (b)'"},
	    {"Eddie|let|View|v|of|Window|w|do|set|Title|of|View|0|to|x",
		 "Eddie PSET Title View[0] View'v' Window'w' | data: \"x\";"},
	    {"Eddie|get", "Eddie PGET"},
	    {"123|get", "123# PGET"},
	    {"\"123\"|get", "123 PGET"},
	    {"Eddie|quit|with|1|and|b=2", "Eddie _QRQ | data: 1;b: 2;"},
	    {"Eddie|abcd|Any", "Eddie abcd (abcd) Any"},
	    {"Eddie|x", "Eddie 000x (x)"},
	    {"Eddie|0x61626364", "Eddie abcd"},
	    {"Eddie|set|T|to|\"\"", "Eddie PSET T | data: \"\";"},
	    {"Eddie|set|T|to|with|with|a=", "Eddie PSET T | data: \"with\";a: \"\";"},
	    {"Eddie|do|T|with|a=x=y|and|\"b=c\"", "Eddie PEXE T | a: \"x=y\";data: \"b=c\";"},
	    // What is wrong.
	    {"", "mistake: a program is missing"},
	    {"Eddie", "mistake: what to do is missing"},
	    {"-x|Eddie|get", "mistake: there is no option -x"},
	    {"Eddie|let|Window|0|get|Title", "mistake: after \"let\" and its specifiers comes \"do\""},
	    {"Eddie|get|Title|of", "mistake: a property is missing"},
	    {"Eddie|get|Window|[0", "mistake: a bracket is not closed"},
	    {"Eddie|get|Window|[]", "mistake: there is nothing between the brackets"},
	    {"Eddie|get|Window|[5 to 3]", "mistake: a range goes from the lower to the higher one"},
	    {"Eddie|get|Window|-0", "mistake: from the end the last one is -1"},
	    {"Eddie|get|Window|99999999999", "mistake: not a number: 99999999999"},
	    {"Eddie|get|Window|0|1", "mistake: what is this: 1"},
	    {"Eddie|set|T|to", "mistake: a value is missing"},
	    {"Eddie|set|T|to|1|2", "mistake: what is this: 2"},
	    {"Eddie|set|T|to|int8(200)", "mistake: 200 is not of the type int8"},
	    {"Eddie|set|T|to|uint8(-1)", "mistake: -1 is not of the type uint8"},
	    {"Eddie|set|T|to|BRect(1,2,3)", "mistake: the numbers of a BRect are not right"},
	    {"Eddie|set|T|to|BPoint(1,2,3)", "mistake: the numbers of a BPoint are not right"},
	    {"Eddie|set|T|to|rgb_color(1,2,300)", "mistake: a colour has whole numbers from 0 to 255"},
	    {"Eddie|set|T|to|file(/none)", "mistake: cannot open /none"},
	};
	static std::string text;
	for (const Example& e : kExamples) {
		const std::string is = became(e.line);
		if (is != e.is) {
			text += std::string(e.line) + " became " + is + "; ";
		}
	}
	CHECK_MSG(text.empty(), text.c_str());
}

KTEST_CASE(hey, values)
{
	const std::string set = "E|set|T|to|";
	const auto check = [&](const char* value, type_code type, const char* shown) {
		return type_of_data(set + value) == type &&
		       became(set + value) == std::string("E PSET T | data: ") + shown + ";";
	};
	CHECK(check("5", B_INT32_TYPE, "5") && check("-5", B_INT32_TYPE, "-5"));
	CHECK(check("0x10", B_INT32_TYPE, "16") && check("3000000000", B_INT64_TYPE, "3000000000"));
	CHECK(check("1.5", B_FLOAT_TYPE, "1.5") && check("1e5", B_STRING_TYPE, "\"1e5\""));
	CHECK(check("TRUE", B_BOOL_TYPE, "true") && check("\"true\"", B_STRING_TYPE, "\"true\""));
	CHECK(check("1.2.3", B_STRING_TYPE, "\"1.2.3\"") && check(".", B_STRING_TYPE, "\".\""));
	CHECK(check("foo(1)", B_STRING_TYPE, "\"foo(1)\""));
	CHECK(check("int8(-128)", B_INT8_TYPE, "-128") && check("uint8(255)", B_UINT8_TYPE, "255"));
	CHECK(check("int16(-3)", B_INT16_TYPE, "-3") && check("uint16(65535)", B_UINT16_TYPE, "65535"));
	CHECK(check("uint32(4294967295)", B_UINT32_TYPE, "4294967295"));
	CHECK(check("uint64(18446744073709551615)", B_UINT64_TYPE, "18446744073709551615"));
	CHECK(check("INT64(7)", B_INT64_TYPE, "7") && check("bool(0)", B_BOOL_TYPE, "false"));
	CHECK(check("double(0.5)", B_DOUBLE_TYPE, "0.5") && check("float(2)", B_FLOAT_TYPE, "2"));
	CHECK(check("string(12)", B_STRING_TYPE, "\"12\""));
	CHECK(check("BPoint(1,-2.5)", B_POINT_TYPE, "BPoint(1, -2.5)"));
	CHECK(check("rgb_color(1,2,3)", B_RGB_COLOR_TYPE, "rgb_color(1, 2, 3, 255)"));
	CHECK(check("rgb_color(1,2,3,0)", B_RGB_COLOR_TYPE, "rgb_color(1, 2, 3, 0)"));
}

namespace {

class Player final : public BLooper
{
  public:
	Player() : BLooper("player") { (void)Run(); }
	status_t GetSupportedSuites(BMessage* data) override
	{
		static constexpr value_info kCommands[] = {{.name = "Play", .value = 'play'}, {}};
		const BPropertyInfo info(nullptr, kCommands);
		(void)data->AddFlat("messages", &info);
		return BLooper::GetSupportedSuites(data);
	}
	void MessageReceived(BMessage* message) override
	{
		if (message->what == 'play') {
			BMessage reply(B_REPLY);
			(void)reply.AddString("result", "la\x1b[31m\nla\xC2\x9B");
			(void)message->SendReply(&reply);
		} else if (message->what != 'mute') {
			BLooper::MessageReceived(message);
		}
	}
};

} // namespace

KTEST_CASE(hey, run)
{
	auto* const player = new Player;
	const BMessenger there(player);
	const BMessenger both[] = {BMessenger(), there};
	std::string out;
	std::string err;
	const auto run = [&](const std::string& text, std::span<const BMessenger> programs) {
		out.clear();
		err.clear();
		const std::vector<std::string> all = words(text);
		return hey::run(hey::parse(all, open_it), programs, out, err);
	};
	const std::span<const BMessenger> one(&there, 1);
	CHECK(run("P|get|InternalName", one) == hey::Exit::ok && out == "result: \"player\"\n");
	CHECK(run("-o|P|get|InternalName", one) == hey::Exit::ok && out == "player\n");
	CHECK(run("-s|P|get|InternalName", one) == hey::Exit::ok && out.empty());
	CHECK(run("P|get|InternalName", both) == hey::Exit::ok); // the first is not there
	CHECK(run("P|count|Handler", one) == hey::Exit::ok && out == "result: 1\n");
	// By the name of a command; and nothing in it that a terminal would obey.
	CHECK(run("P|Play", one) == hey::Exit::ok && out == "result: \"la\\x1b[31m\\nla\\x9b\"\n");
	CHECK(run("P|Stop", one) == hey::Exit::error && err.contains("did not answer"));
	CHECK(run("P|Pause", one) == hey::Exit::mistake && err == "it has no command Pause");
	CHECK(run("P|mute", one) == hey::Exit::error && err == "it did not answer");
	CHECK(run("P|get|Colour", one) == hey::Exit::error && err.contains("no such property"));
	CHECK(run("-s|P|get|Colour", one) == hey::Exit::error && err.empty());
	CHECK(run("P|get|Colour", {}) == hey::Exit::nobody);
	CHECK(run("P|getsuites", one) == hey::Exit::ok && out.contains("Play = 'play'") &&
	      out.contains("Handler  specifiers index, reverse index"));
	BMessage refused(B_MESSAGE_NOT_UNDERSTOOD);
	(void)refused.AddInt32("error", B_NOT_ALLOWED);
	CHECK(hey::judge(refused, err) == hey::Exit::not_allowed);
	CHECK(run("P|quit", one) == hey::Exit::ok);
	CHECK(run("P|get|InternalName", one) == hey::Exit::nobody && err == "the program has gone");
}
