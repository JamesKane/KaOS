// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "commands.hpp"

#include "image.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>

namespace kaos::image {

namespace {

int refuse(const std::string& what)
{
	std::fprintf(stderr, "mkimage: %s\n", what.c_str());
	return 1;
}

bool read(const std::string& path, Data& out)
{
	std::ifstream f(path, std::ios::binary);
	out.assign(std::istreambuf_iterator<char>(f), {});
	return bool(f);
}

std::string_view text_of(const Data& d)
{
	return {reinterpret_cast<const char*>(d.data()), d.size()};
}

// "name=value"
bool split(const std::string& arg, std::string& name, std::string& value)
{
	const auto eq = arg.find('=');
	if (eq == std::string::npos || eq == 0) {
		return false;
	}
	name = arg.substr(0, eq);
	value = arg.substr(eq + 1);
	return true;
}

// The time in all that is made (HLD-12 §4.13).
bool source_time(std::uint32_t& out)
{
	const char* text =
	    std::getenv("SOURCE_DATE_EPOCH"); // NOLINT(concurrency-mt-unsafe): one thread
	if (text == nullptr || *text == '\0') {
		out = 0;
		return true;
	}
	char* end = nullptr;
	const unsigned long long v = std::strtoull(text, &end, 10);
	out = std::uint32_t(v);
	return *end == '\0' && v <= 0xFFFFFFFF;
}

} // namespace

int script_command(std::span<char*> args)
{
	constexpr const char* kUsage =
	    "usage: mkimage script --board <board.toml> --in <boot.cmd> --out <file> [--args "
	    "\"<words>\"]\n"
	    "               [--build <text>] [--set <name>=<value>]... [--file <key>=<file>]...\n"
	    "               [--text <file>]\n";
	std::map<std::string, std::string> one;
	std::vector<std::pair<std::string, std::string>> many;
	for (std::size_t i = 0; i < args.size(); i += 2) {
		const std::string o = args[i];
		const bool known = o == "--board" || o == "--in" || o == "--out" || o == "--args" ||
		                   o == "--build" || o == "--text";
		if (i + 1 == args.size() || (!known && o != "--set" && o != "--file")) {
			std::fputs(kUsage, stderr);
			return 2;
		}
		if (known) {
			one[o] = args[i + 1];
		} else {
			many.emplace_back(o, args[i + 1]);
		}
	}
	if (!one.contains("--board") || !one.contains("--in") || !one.contains("--out")) {
		std::fputs(kUsage, stderr);
		return 2;
	}
	ScriptInput in;
	in.build = one["--build"];
	Data data;
	if (!read(one["--board"], data)) {
		return refuse(one["--board"] + ": cannot be read");
	}
	if (const std::string e = read_board(text_of(data), in); !e.empty()) {
		return refuse(one["--board"] + ": " + e);
	}
	if (const std::string more = one["--args"]; !more.empty()) {
		in.args += (in.args.empty() ? "" : " ") + more;
	}
	for (const auto& [option, arg] : many) {
		std::string name;
		std::string value;
		if (!split(arg, name, value)) {
			std::fputs(kUsage, stderr);
			return 2;
		}
		if (option == "--set") {
			in.names[name] = value;
		} else if (!read(value, in.files[name])) {
			return refuse(value + ": cannot be read");
		}
	}
	if (!in.names.contains("run")) {
		in.names["card"] = "1"; // the script is a card's own, or a run's
	}
	if (!read(one["--in"], data)) {
		return refuse(one["--in"] + ": cannot be read");
	}
	std::string text;
	if (const std::string e = expand(text_of(data), in, text); !e.empty()) {
		return refuse(one["--in"] + ", " + e);
	}
	std::uint32_t time = 0;
	if (!source_time(time)) {
		return refuse("SOURCE_DATE_EPOCH is not a time");
	}
	Data image;
	if (const std::string e =
	        script_image(text, "KaOS " + in.names["board"] + " " + in.build, time, image);
	    !e.empty()) {
		return refuse(e);
	}
	for (const auto& [option, bytes] :
	     {std::pair{"--out", Bytes(image)},
	      std::pair{"--text",
	                Bytes(reinterpret_cast<const std::uint8_t*>(text.data()), text.size())}}) {
		if (!one.contains(option)) {
			continue;
		}
		std::ofstream f(one[option], std::ios::binary | std::ios::trunc);
		f.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
		f.close();
		if (!f) {
			return refuse("cannot write " + one[option]);
		}
	}
	return 0;
}

int card_command(std::span<char*> args)
{
	constexpr const char* kUsage =
	    "usage: mkimage card --recipe <file> --root <dir> --out <image> [--put <name>=<file>]...\n"
	    "       mkimage card --verify <image>\n"
	    "       mkimage card --list <image>\n";
	std::map<std::string, std::string> one;
	std::vector<std::string> puts;
	for (std::size_t i = 0; i < args.size(); i += 2) {
		const std::string o = args[i];
		if (i + 1 == args.size()) {
			std::fputs(kUsage, stderr);
			return 2;
		}
		if (o == "--put") {
			puts.emplace_back(args[i + 1]);
		} else {
			one[o] = args[i + 1];
		}
	}
	if (one.size() == 1 && puts.empty() && (one.contains("--verify") || one.contains("--list"))) {
		std::string list;
		if (const std::string e = read_card(one.begin()->second, nullptr, &list); !e.empty()) {
			return refuse(one.begin()->second + ": " + e);
		}
		if (one.contains("--list")) {
			std::fputs(list.c_str(), stdout);
		}
		return 0;
	}
	if (one.size() != 3 || !one.contains("--recipe") || !one.contains("--root") ||
	    !one.contains("--out")) {
		std::fputs(kUsage, stderr);
		return 2;
	}
	Card card;
	std::vector<std::string> sources;
	Data data;
	if (!read(one["--recipe"], data)) {
		return refuse(one["--recipe"] + ": cannot be read");
	}
	if (const std::string e = read_recipe(text_of(data), one["--root"], card, sources);
	    !e.empty()) {
		return refuse(one["--recipe"] + ", " + e);
	}
	for (const std::string& arg : puts) { // in the place of the recipe's file, or besides
		std::string name;
		std::string source;
		CardFile file;
		if (!split(arg, name, source) || !read(source, file.data)) {
			return refuse(arg + ": cannot be read");
		}
		file.name = name;
		std::erase_if(card.files, [&](const CardFile& f) { return f.name == name; });
		card.files.push_back(std::move(file));
	}
	if (!source_time(card.time)) {
		return refuse("SOURCE_DATE_EPOCH is not a time");
	}
	if (const std::string e = write_card(card, one["--out"]); !e.empty()) {
		return refuse(e);
	}
	const std::string e = read_card(one["--out"], nullptr, nullptr);
	return e.empty() ? 0 : refuse(one["--out"] + ", read back: " + e);
}

} // namespace kaos::image
