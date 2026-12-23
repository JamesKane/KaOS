// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The boot script's text and its image (LLD-12.3 §3.4, §4.4).
#include "image.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <kaos/bootfs/bootfs.hpp>

namespace kaos::image {

namespace {

constexpr std::array<std::uint32_t, 256> kCrcTable = [] {
	std::array<std::uint32_t, 256> t{};
	for (std::uint32_t i = 0; i < 256; i++) {
		std::uint32_t c = i;
		for (int k = 0; k < 8; k++) {
			c = (c & 1) != 0 ? 0xEDB88320U ^ (c >> 1) : c >> 1;
		}
		t[i] = c;
	}
	return t;
}();

std::string hex(std::uint64_t v)
{
	std::array<char, 20> b{};
	std::snprintf(b.data(), b.size(), "%llx", static_cast<unsigned long long>(v));
	return b.data();
}

std::string_view trim(std::string_view s)
{
	constexpr std::string_view kBlank = " \t\r";
	const auto a = s.find_first_not_of(kBlank);
	return a == std::string_view::npos ? std::string_view{}
	                                   : s.substr(a, s.find_last_not_of(kBlank) - a + 1);
}

template <class F>
std::string each_line(std::string_view text, F&& f) // f(number, line) returns what is wrong
{
	for (std::size_t no = 1; !text.empty(); no++) {
		const auto end = text.find('\n');
		if (std::string e = f(text.substr(0, end)); !e.empty()) {
			return "line " + std::to_string(no) + ": " + e;
		}
		text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
	}
	return "";
}

// What a mark stands for.
std::string value_of(const std::string& mark, const ScriptInput& in, std::string& out)
{
	const bool size = mark.starts_with("SIZE:");
	if (size || mark.starts_with("CRC:")) {
		const auto file = in.files.find(mark.substr(mark.find(':') + 1));
		if (file == in.files.end()) {
			return "@" + mark + "@: no such --file";
		}
		out = size ? hex(file->second.size()) : hex(__builtin_bswap32(crc32(file->second)));
		return "";
	}
	if (mark == "ARGS" || mark == "BUILD") {
		out = mark == "ARGS" ? in.args : in.build;
		// They stand in double quotes in the script.
		if (out.find_first_of("\"'\\$`;\n") != std::string::npos) {
			return "@" + mark + "@: a character that U-Boot's shell would read: " + out;
		}
		return "";
	}
	const auto name = in.names.find(mark);
	if (name == in.names.end()) {
		return "@" + mark + "@: nobody has set it";
	}
	out = name->second;
	return "";
}

// §1: a script writes nothing to a disk or a flash. By word, so that `kaos_sf` is none.
std::string forbidden(std::string_view line)
{
	std::vector<std::string_view> words;
	constexpr std::string_view kBetween = " \t;'\"&|{}()";
	while (true) {
		const auto a = line.find_first_not_of(kBetween);
		if (a == std::string_view::npos) {
			break;
		}
		line.remove_prefix(a);
		words.push_back(line.substr(0, line.find_first_of(kBetween)));
		line.remove_prefix(words.back().size());
	}
#ifndef KAOS_IMAGE_FLAW_ANY_WORD
	for (std::size_t i = 0; i < words.size(); i++) {
		const std::string_view w = words[i];
		const std::string_view next = i + 1 < words.size() ? words[i + 1] : std::string_view{};
		const bool device = w == "mmc" || w == "nvme" || w == "usb" || w == "scsi" || w == "virtio";
		if (w == "saveenv" || w == "sf" || w == "mtd" || w == "nand" || w == "fatwrite" ||
		    w == "ext4write" || w == "save" || w == "gpt" ||
		    (device && (next == "write" || next == "erase"))) {
			return "a card's script does not write: " + std::string(w);
		}
	}
#endif
	return "";
}

void put_be32(Data& d, std::size_t at, std::uint32_t v)
{
	for (std::size_t i = 0; i < 4; i++) {
		d[at + i] = std::uint8_t(v >> (24 - 8 * i));
	}
}

} // namespace

std::uint32_t crc32(Bytes data, std::uint32_t crc)
{
	crc = ~crc;
	for (const std::uint8_t b : data) {
		crc = kCrcTable[(crc ^ b) & 0xFF] ^ (crc >> 8);
	}
	return ~crc;
}

// The part of TOML that board.toml uses here: `name = "text"`, one to a line.
std::string read_board(std::string_view toml, ScriptInput& in)
{
	bool script = false;
	std::string e = each_line(toml, [&](std::string_view line) -> std::string {
		line = trim(line);
		if (line.empty() || line[0] == '#') {
			return "";
		}
		if (line[0] == '[') {
			script = line == "[script]";
			return "";
		}
		const auto eq = line.find('=');
		if (eq == std::string_view::npos) {
			return "neither a name nor a section";
		}
		const std::string name{trim(line.substr(0, eq))};
		const std::string_view value = trim(line.substr(eq + 1));
		if (!script && name != "name" && name != "args") {
			return ""; // board-run's
		}
		const auto end =
		    value.size() > 1 && value[0] == '"' ? value.find('"', 1) : std::string_view::npos;
		if (end == std::string_view::npos) {
			return name + " is not a text in double quotes";
		}
		std::string text{value.substr(1, end - 1)};
		if (!script && name == "args") {
			in.args = std::move(text);
		} else {
			in.names[script ? name : "board"] = std::move(text);
		}
		return "";
	});
	if (e.empty() && !in.names.contains("board")) {
		return "no name";
	}
	return e;
}

std::string expand(std::string_view text, const ScriptInput& in, std::string& out)
{
	std::vector<bool> kept; // one for each IF that is open
	out.clear();
	std::string e = each_line(text, [&](std::string_view line) -> std::string {
		line = trim(line);
		if (line.empty() || line[0] == '#') {
			return "";
		}
		if (line == "@END@") {
			if (kept.empty()) {
				return "@END@ without its @IF@";
			}
			kept.pop_back();
			return "";
		}
		if (line.starts_with("@IF:") && line.ends_with('@')) {
			const std::string name{line.substr(4, line.size() - 5)};
			kept.push_back((kept.empty() || kept.back()) && in.names.contains(name));
			return "";
		}
		if (!kept.empty() && !kept.back()) {
			return "";
		}
		std::string done;
		while (true) {
			const auto a = line.find('@');
			done += line.substr(0, a);
			if (a == std::string_view::npos) {
				break;
			}
			const auto b = line.find('@', a + 1);
			if (b == std::string_view::npos) {
				return "a mark without its end";
			}
			std::string value;
			if (std::string bad = value_of(std::string(line.substr(a + 1, b - a - 1)), in, value);
			    !bad.empty()) {
				return bad;
			}
			done += value;
			line.remove_prefix(b + 1);
		}
		if (std::string bad = forbidden(done); !bad.empty()) {
			return bad;
		}
		out += done + "\n";
		return "";
	});
	if (e.empty() && !kept.empty()) {
		return "an @IF@ without its @END@";
	}
	return e;
}

std::string script_image(std::string_view text, std::string_view name, std::uint32_t time,
                         Data& out)
{
	constexpr std::size_t kHeader = 64;
	constexpr std::size_t kName = 32;
	out.assign(kHeader + 8, 0);
	put_be32(out, kHeader, std::uint32_t(text.size())); // the list of its parts: one, and a zero
	out.insert(out.end(), text.begin(), text.end());
	const Bytes data = Bytes(out).subspan(kHeader);
	put_be32(out, 0, 0x27051956);
	put_be32(out, 8, time);
	put_be32(out, 12, std::uint32_t(data.size()));
	put_be32(out, 24, crc32(data));
	out[28] = 5;  // Linux: what U-Boot asks of a script
	out[29] = 26; // RISC-V
	out[30] = 6;  // a script
	std::copy_n(name.begin(), std::min(name.size(), kName - 1), out.begin() + 32);
	put_be32(out, 4, crc32(Bytes(out).first(kHeader)));
	return text.empty() ? "an empty script" : "";
}

} // namespace kaos::image
