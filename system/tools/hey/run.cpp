// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Sends the line's message, and says what came back. The answer comes from a program that may be
// anybody's: what it says is shown without what a terminal would obey.
#include "hey.hpp"

#include <AppDefs.h>
#include <GraphicsDefs.h>
#include <PropertyInfo.h>
#include <Rect.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace hey {

namespace {

constexpr bigtime_t kPatience = 10'000'000;

[[gnu::format(printf, 1, 2)]] std::string format(const char* text, ...)
{
	char out[400];
	va_list args;
	va_start(args, text);
	const int n = std::vsnprintf(out, sizeof out, text, args);
	va_end(args);
	return {out, size_t(n < 0 ? 0 : n) < sizeof out ? size_t(n < 0 ? 0 : n) : sizeof out - 1};
}
std::string harmless(const char* text)
{
	std::string s;
	for (; *text != '\0'; text++) {
		const auto c = static_cast<unsigned char>(*text);
		if (c == '\n' || c == '\t') {
			s += c == '\n' ? "\\n" : "\\t";
		} else if (c < ' ' || c == 0x7F) {
			s += format("\\x%02x", c);
		} else if (c == 0xC2 && static_cast<unsigned char>(text[1]) >= 0x80 &&
		           static_cast<unsigned char>(text[1]) < 0xA0) { // U+0080 to U+009F
			s += format("\\x%02x", static_cast<unsigned char>(*++text));
		} else {
			s += char(c);
		}
	}
	return s;
}
std::string code(uint32 value)
{
	std::string s;
	for (uint32 i = 0; i < 4; i++) {
		const auto c = char(value >> (24 - 8 * i));
		if (c < ' ' || c > '~') {
			return format("%#x", unsigned(value));
		}
		s += c;
	}
	return "'" + s + "'";
}

std::string text_of(const BPropertyInfo& info)
{
	static constexpr const char* kForms[] = {"",      "direct",        "index", "reverse index",
	                                         "range", "reverse range", "name",  "id"};
	const auto words = [](std::string& s, const char* title, const uint32(&list)[10], bool forms) {
		if (list[0] != 0) {
			s += std::string("  ") + title;
		}
		for (size_t i = 0; i < std::size(list) && list[i] != 0; i++) {
			s += i == 0 ? " " : ", ";
			s += forms && list[i] < std::size(kForms) ? std::string(kForms[list[i]])
			     : forms                              ? format("%u", unsigned(list[i]))
			                                          : code(list[i]);
		}
	};
	std::string s;
	for (int32 i = 0; i < info.CountProperties(); i++) {
		const property_info& p = info.Properties()[i];
		s += "\n    " + harmless(p.name);
		words(s, "commands", p.commands, false);
		words(s, "specifiers", p.specifiers, true);
		words(s, "types", p.types, false);
		if (p.usage != nullptr) {
			s += "  \"" + harmless(p.usage) + "\"";
		}
	}
	for (int32 i = 0; i < info.CountValues(); i++) {
		const value_info& v = info.Values()[i];
		s += "\n    " + harmless(v.name) + " = " + code(v.value);
		if (v.usage != nullptr) {
			s += "  \"" + harmless(v.usage) + "\"";
		}
	}
	return s;
}

template <class T> T as(const void* data)
{
	T value;
	std::memcpy(&value, data, sizeof value);
	return value;
}
std::string item(const BMessage& m, const char* name, type_code type, int32 i, bool plain)
{
	switch (type) {
	case B_MESSENGER_TYPE: {
		BMessenger messenger;
		(void)m.FindMessenger(name, i, &messenger);
		return messenger.IsValid() ? format("messenger of team %lld", (long long)messenger.Team())
		                           : "messenger that is not valid";
	}
	case B_MESSAGE_TYPE: {
		BMessage inner;
		(void)m.FindMessage(name, i, &inner);
		return format("message %s", code(inner.what).c_str());
	}
	case B_REF_TYPE: {
		entry_ref ref;
		(void)m.FindRef(name, i, &ref);
		return "file " + harmless(ref.name == nullptr ? "" : ref.name);
	}
	case B_PROPERTY_INFO_TYPE: {
		BPropertyInfo info;
		return m.FindFlat(name, i, &info) == B_OK ? text_of(info) : "not a list of properties";
	}
	default:
		break;
	}
	const void* data = nullptr;
	ssize_t size = 0;
	if (m.FindData(name, type, i, &data, &size) != B_OK) {
		return "?";
	}
	switch (type) { // an item of a known type has that type's size
	case B_STRING_TYPE: {
		const auto* const s = static_cast<const char*>(data);
		return plain ? std::string(s) : "\"" + harmless(s) + "\"";
	}
	case B_BOOL_TYPE:
		return as<bool>(data) ? "true" : "false";
	case B_INT8_TYPE:
		return format("%d", int(as<int8>(data)));
	case B_UINT8_TYPE:
		return format("%u", unsigned(as<uint8>(data)));
	case B_INT16_TYPE:
		return format("%d", int(as<int16>(data)));
	case B_UINT16_TYPE:
		return format("%u", unsigned(as<uint16>(data)));
	case B_INT32_TYPE:
		return format("%d", int(as<int32>(data)));
	case B_UINT32_TYPE:
		return format("%u", unsigned(as<uint32>(data)));
	case B_INT64_TYPE:
		return format("%lld", (long long)as<int64>(data));
	case B_UINT64_TYPE:
		return format("%llu", (unsigned long long)as<uint64>(data));
	case B_FLOAT_TYPE:
		return format("%g", double(as<float>(data)));
	case B_DOUBLE_TYPE:
		return format("%g", as<double>(data));
	case B_POINT_TYPE: {
		const auto p = as<BPoint>(data);
		return format("BPoint(%g, %g)", double(p.x), double(p.y));
	}
	case B_RECT_TYPE: {
		const auto r = as<BRect>(data);
		return format("BRect(%g, %g, %g, %g)", double(r.left), double(r.top), double(r.right),
		              double(r.bottom));
	}
	case B_RGB_COLOR_TYPE: {
		const auto c = as<rgb_color>(data);
		return format("rgb_color(%u, %u, %u, %u)", unsigned(c.red), unsigned(c.green),
		              unsigned(c.blue), unsigned(c.alpha));
	}
	default:
		return format("%zd bytes of type %s", size, code(type).c_str());
	}
}

} // namespace

std::string text_of(const BMessage& answer, Print print)
{
	std::string s;
	char* name = nullptr;
	type_code type = 0;
	int32 count = 0;
	for (int32 f = 0;
	     print != Print::nothing && answer.GetInfo(B_ANY_TYPE, f, &name, &type, &count) == B_OK;
	     f++) {
		const bool result = std::strcmp(name, "result") == 0;
		if (print == Print::result
		        ? !result
				: std::strcmp(name, "error") == 0 && answer.GetInt32("error", B_ERROR) == B_OK) {
			continue;
		}
		for (int32 i = 0; i < count; i++) {
			if (print == Print::all) {
				s += harmless(name) + (count == 1 ? "" : format("[%d]", int(i))) + ": ";
			}
			s += item(answer, name, type, i, print == Print::result) + "\n";
		}
	}
	return s;
}

Exit judge(const BMessage& answer, std::string& why)
{
	const status_t error = answer.GetInt32("error", B_OK);
	if (answer.what == B_NO_REPLY) {
		why = "it did not answer";
		return Exit::error;
	}
	if (answer.what != B_MESSAGE_NOT_UNDERSTOOD && error == B_OK) {
		return Exit::ok;
	}
	why = harmless(answer.GetString("message", "it did not understand"));
	if (error != B_OK) {
		why += format(" (error %#x)", unsigned(error));
	}
	return error == B_NOT_ALLOWED ? Exit::not_allowed : Exit::error;
}

uint32 find_command(const BMessage& suites, const std::string& name)
{
	BPropertyInfo info;
	for (int32 i = 0; suites.FindFlat("messages", i, &info) == B_OK; i++) {
		for (int32 v = 0; v < info.CountValues(); v++) {
			const value_info& value = info.Values()[v];
			if (value.kind == B_COMMAND_KIND && name == value.name) {
				return value.value;
			}
		}
	}
	return 0;
}

Exit run(const Line& line, std::span<const BMessenger> programs, std::string& out, std::string& err)
{
	const auto ask = [](const BMessenger& to, BMessage& message, BMessage& answer) {
		return to.SendMessage(&message, &answer, kPatience, kPatience);
	};
	Exit last = Exit::nobody;
	std::string why = "there is no such program";
	for (const BMessenger& to : programs) {
		BMessage message(line.message);
		BMessage answer;
		if (!line.command.empty()) {
			BMessage suites(B_GET_SUPPORTED_SUITES);
			const uint32 what =
			    ask(to, suites, answer) == B_OK ? find_command(answer, line.command) : 0;
			message.what = what != 0 ? what : message.what;
			if (message.what == 0) {
				last = judge(answer, why) == Exit::not_allowed ? Exit::not_allowed : Exit::mistake;
				why = last == Exit::mistake ? "it has no command " + line.command : why;
				continue;
			}
		}
		answer = BMessage();
		const status_t status = ask(to, message, answer);
		if (status != B_OK) {
			last = status == B_BAD_PORT_ID ? Exit::nobody : Exit::error;
			why = status == B_BAD_PORT_ID ? "the program has gone"
			      : status == B_TIMED_OUT ? "it did not answer in time"
			                              : format("error %#x", unsigned(status));
			continue;
		}
		last = judge(answer, why);
		if (last == Exit::ok) {
			out = text_of(answer, line.print);
			return last;
		}
	}
	if (line.print != Print::nothing) {
		err = why;
	}
	return last;
}

} // namespace hey
