// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The boot image's manifest (LLD-01.7 §4.7).
#include "writer.hpp"

#include <charconv>
#include <cstring>
#include <utility>

namespace kaos::bootfs {

namespace {

constexpr std::string_view kBlank = " \t\r";

// Takes the next word off the front of `rest`.
std::string_view word(std::string_view& rest)
{
	rest.remove_prefix(std::min(rest.find_first_not_of(kBlank), rest.size()));
	const std::size_t n = std::min(rest.find_first_of(kBlank), rest.size());
	const std::string_view w = rest.substr(0, n);
	rest.remove_prefix(n);
	return w;
}

std::string_view trim(std::string_view s)
{
	const std::size_t a = s.find_first_not_of(kBlank);
	return a == std::string_view::npos ? "" : s.substr(a, s.find_last_not_of(kBlank) - a + 1);
}

// A `#` starts a comment at the start of the line or after a blank.
std::string_view without_comment(std::string_view line)
{
	for (std::size_t i = 0; i < line.size(); i++) {
		if (line[i] == '#' && (i == 0 || kBlank.contains(line[i - 1]))) {
			return line.substr(0, i);
		}
	}
	return line;
}

std::vector<u8> text_value(std::string_view s)
{
	return {s.begin(), s.end()};
}

template <class T> bool int_value(std::string_view s, std::vector<u8>& out)
{
	T v{};
	const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
	if (ec != std::errc() || end != s.data() + s.size()) {
		return false;
	}
	out.resize(sizeof v);
	std::memcpy(out.data(), &v, sizeof v);
	return true;
}

bool hex_value(std::string_view s, std::vector<u8>& out)
{
	if (s.size() % 2 != 0) {
		return false;
	}
	for (std::size_t i = 0; i < s.size(); i += 2) {
		u8 b = 0;
		const auto [end, ec] = std::from_chars(s.data() + i, s.data() + i + 2, b, 16);
		if (ec != std::errc() || end != s.data() + i + 2) {
			return false;
		}
		out.push_back(b);
	}
	return true;
}

std::string parse_value(std::string_view type, std::string_view text, u32& code,
                        std::vector<u8>& value)
{
	bool ok = true;
	if (type == "MIMS" || type == "CSTR") {
		code = type == "MIMS" ? KAOS_BOOTFS_TYPE_MIME_STRING : KAOS_BOOTFS_TYPE_STRING;
		value = text_value(text);
		ok = valid_utf8(value, true);
	} else if (type == "LONG") {
		code = KAOS_BOOTFS_TYPE_INT32;
		ok = int_value<std::int32_t>(text, value);
	} else if (type == "LLNG") {
		code = KAOS_BOOTFS_TYPE_INT64;
		ok = int_value<std::int64_t>(text, value);
	} else if (type == "RAWT") {
		code = KAOS_BOOTFS_TYPE_RAW;
		ok = hex_value(text, value);
	} else {
		return "unknown attribute type";
	}
	return ok ? "" : "not a value of that type";
}

// Can a loader map this program from the image (§4.7 step 2)?
bool mappable(Bytes f)
{
	const auto get = [&](u64 at, u32 n) {
		u64 v = 0;
		for (u32 i = 0; i < n; i++) {
			v |= u64{f[at + i]} << (8 * i);
		}
		return v;
	};
	constexpr u8 kIdent[6] = {0x7f, 'E', 'L', 'F', 2, 1};
	if (f.size() < 64 || std::memcmp(f.data(), kIdent, sizeof kIdent) != 0 || get(18, 2) != 243) {
		return false;
	}
	const u64 at = get(32, 8);
	const u64 size = get(54, 2);
	const u64 count = get(56, 2);
	if (size != 56 || at > f.size() || size * count > f.size() - at) {
		return false;
	}
	for (u64 i = 0; i < count; i++) {
		const u64 p = at + i * size;
		if (get(p, 4) == 1 && get(p + 8, 8) % kPage != get(p + 16, 8) % kPage) {
			return false;
		}
	}
	return true;
}

struct Builder {
	const std::string& root;
	Built& out;
	Writer writer;
	std::vector<u64> corrupt; // offsets to flip in the finished image

	std::string file(std::string_view rest)
	{
		const std::string_view path = word(rest);
		const std::string_view source = word(rest);
		if (source.empty()) {
			return "file <path> <source> [exec] [config] [init] [type=<mime>] [sig=<mime>]";
		}
		u32 flags = 0;
		std::string_view type;
		std::string_view sig;
		std::string canonical = "file " + std::string(path) + " " + std::string(source);
		for (std::string_view w = word(rest); !w.empty(); w = word(rest)) {
			if (w == "exec") {
				flags |= KAOS_BOOTFS_EXEC;
			} else if (w == "config") {
				flags |= KAOS_BOOTFS_CONFIG;
			} else if (w == "init") {
				flags |= KAOS_BOOTFS_INIT;
			} else if (w.starts_with("type=")) {
				type = w.substr(5);
			} else if (w.starts_with("sig=")) {
				sig = w.substr(4);
			} else {
				return "unknown option " + std::string(w);
			}
			canonical += " " + std::string(w);
		}
		if ((flags & KAOS_BOOTFS_INIT) != 0 && flags != (KAOS_BOOTFS_INIT | KAOS_BOOTFS_EXEC)) {
			return "init needs exec and nothing else";
		}
		std::vector<u8> data;
		const std::string from = root + "/" + std::string(source);
		if (std::string e = read_file(from, data); !e.empty()) {
			return e;
		}
		if ((flags & KAOS_BOOTFS_EXEC) != 0 && !mappable(data)) {
			return std::string(source) + ": not mappable from bootfs";
		}
		out.sources.push_back(from);
		out.canonical += canonical + "\n";
		std::string e = writer.add_file(path, std::move(data), u16(flags));
		if (e.empty() && !type.empty()) {
			e = writer.add_attr(path, "BEOS:TYPE", KAOS_BOOTFS_TYPE_MIME_STRING, text_value(type));
		}
		if (e.empty() && !sig.empty()) {
			e = writer.add_attr(path, "BEOS:APP_SIG", KAOS_BOOTFS_TYPE_MIME_STRING,
			                    text_value(sig));
		}
		return e;
	}

	std::string attr(std::string_view rest)
	{
		const std::string_view path = word(rest);
		const std::string_view name = word(rest);
		const std::string_view type = word(rest);
		const std::string_view text = trim(rest);
		u32 code = 0;
		std::vector<u8> value;
		if (std::string e = parse_value(type, text, code, value); !e.empty()) {
			return e;
		}
		out.canonical += "attr " + std::string(path) + " " + std::string(name) + " " +
		                 std::string(type) + " " + std::string(text) + "\n";
		return writer.add_attr(path, name, code, std::move(value));
	}

	std::string directive(std::string_view line)
	{
		const std::string_view w = word(line);
		if (w == "file") {
			return file(line);
		}
		if (w == "attr") {
			return attr(line);
		}
		if (w == "corrupt") {
			const std::string_view n = trim(line);
			u64 at = 0;
			const auto [end, ec] = std::from_chars(n.data(), n.data() + n.size(), at);
			if (ec != std::errc() || end != n.data() + n.size()) {
				return "corrupt <offset>";
			}
			corrupt.push_back(at);
			return "";
		}
		return "unknown directive " + std::string(w);
	}
};

} // namespace

std::string build(std::string_view manifest, const std::string& root, Built& out, UserRange user)
{
	Builder b{.root = root, .out = out, .writer = {}, .corrupt = {}};
	u32 number = 0;
	while (!manifest.empty()) {
		const std::size_t n = std::min(manifest.find('\n'), manifest.size());
		const std::string_view line = trim(without_comment(manifest.substr(0, n)));
		manifest.remove_prefix(std::min(n + 1, manifest.size()));
		number++;
		if (line.empty()) {
			continue;
		}
		if (const std::string e = b.directive(line); !e.empty()) {
			return "line " + std::to_string(number) + ": " + e;
		}
	}
	if (std::string e = b.writer.write(out.canonical, out.image); !e.empty()) {
		return e;
	}
	if (const std::string e = verify(out.image, user); !e.empty()) {
		return "the image does not verify: " + e;
	}
	for (const u64 at : b.corrupt) {
		if (at >= out.image.size()) {
			return "corrupt: offset outside the image";
		}
		out.image[at] ^= 0xFF;
	}
	return "";
}

} // namespace kaos::bootfs
