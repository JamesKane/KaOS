// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// For the tests of lib/pax (LLD-06.9 §8): a tree with all that an archive must keep, a writer of
// it, and an unpacker into memory that puts the values of §4.4 back where they belong.
#pragma once

#include <cstring>
#include <kaos/pax/pax.hpp>
#include <map>
#include <string>
#include <vector>

namespace kaos::test {

namespace pax = kaos::pax;
using pax::u32;
using pax::u64;
using pax::u8;

struct PaxAttr {
	u32 type = 0;
	std::string name;
	std::vector<u8> value;
	bool operator==(const PaxAttr&) const = default;
};
struct PaxItem {
	std::string path;
	pax::Kind kind = pax::Kind::File;
	std::string link;
	std::vector<u8> data;
	u32 mode = 0644;
	pax::Time mtime{.seconds = 1'800'000'000, .nanos = 0};
	bool has_atime = false, has_created = false;
	pax::Time atime, created;
	std::vector<PaxAttr> attrs;
	bool operator==(const PaxItem&) const = default;
};

inline pax::Bytes bytes_of(const std::string& s)
{
	return {reinterpret_cast<const u8*>(s.data()), s.size()};
}
inline std::string string_of(pax::Bytes b)
{
	return {reinterpret_cast<const char*>(b.data()), b.size()};
}
inline std::vector<u8> pattern(size_t size, u64 seed)
{
	std::vector<u8> out(size);
	u64 x = seed * 0x9E3779B97F4A7C15 + 1;
	for (u8& b : out) {
		x ^= x << 13;
		x ^= x >> 7;
		x ^= x << 17;
		b = u8(x); // every byte value, NUL and newline among them
	}
	return out;
}
constexpr u32 type_code(const char (&four)[5])
{
	return u32(u8(four[0])) << 24 | u32(u8(four[1])) << 16 | u32(u8(four[2])) << 8 | u8(four[3]);
}

// Every type, sizes 0 to 5 MiB, names with `=`, `%`, blanks and Chinese (`pax.round`).
inline std::vector<PaxItem> pax_sample()
{
	std::vector<PaxItem> all;
	const auto file = [&](std::string path, size_t size) -> PaxItem& {
		PaxItem item;
		item.path = std::move(path);
		item.data = pattern(size, all.size() + 1);
		all.push_back(std::move(item));
		return all.back();
	};
	const auto dir = [&](std::string path) -> PaxItem& {
		PaxItem item;
		item.path = std::move(path);
		item.kind = pax::Kind::Directory;
		item.mode = 0755;
		all.push_back(std::move(item));
		return all.back();
	};
	dir("docs").attrs = {{type_code("CSTR"), "of a directory", {'d', 'i', 'r', 0}}};
	PaxItem& plain = file("docs/plain.txt", 1234);
	plain.mtime = {.seconds = 1'800'000'123, .nanos = 123'456'789};
	PaxItem& typed = file("docs/every type", 513);
	typed.has_atime = typed.has_created = true;
	typed.atime = {.seconds = 1'800'000'500, .nanos = 5};
	typed.created = {.seconds = 1'700'000'000, .nanos = 999'999'999};
	const char* const types[] = {"CSTR", "LONG", "LLNG", "BOOL", "MIMS", "RAWT", "TIME",
	                             "FLOT", "DBLE", "SHRT", "BYTE", "RECT", "RGBC", "MSGG"};
	for (size_t i = 0; i < std::size(types); i++) {
		const char four[5] = {types[i][0], types[i][1], types[i][2], types[i][3], 0};
		typed.attrs.push_back(
		    {type_code(four), std::string("type ") + types[i], pattern(1 + i * 3, i)});
	}
	PaxItem& named = file("docs/names of attributes", 0);
	for (const char* name : {"a=b", "=", "100%", "%3D", "with blank", "\xE5\x90\x8D\xE5\xAD\x97",
	                         "tab\tand\nnewline", " ", "BEOS:TYPE", "x.y.z", "\x01\x7F\xFF"}) {
		named.attrs.push_back({type_code("CSTR"), name, pattern(std::strlen(name), 7)});
	}
	PaxItem& sizes = file("docs/sizes", 512);
	size_t n = 0;
	for (const size_t size : {size_t{0}, size_t{1}, size_t{511}, size_t{512}, pax::kValueInHeader,
	                          pax::kValueInHeader + 1, size_t{1} << 20, size_t{5} << 20}) {
		sizes.attrs.push_back(
		    {type_code("RAWT"), "size " + std::to_string(n++), pattern(size, size)});
	}
	// Each fits in a header, and all of them do not.
	PaxItem& many = file("docs/many", 100);
	for (size_t i = 0; i < 12; i++) {
		many.attrs.push_back({type_code("RAWT"), "piece " + std::to_string(i), pattern(60'000, i)});
	}
	many.attrs.push_back({type_code("LONG"), "last and small", {1, 0, 0, 0}});
	dir("\xE6\x96\x87\xE4\xBB\xB6"); // 文件
	file("\xE6\x96\x87\xE4\xBB\xB6/\xE5\x90\x8D\xE5\xAD\x97 = 100%.txt", 77);
	std::string deep = "deep";
	dir(deep);
	for (int i = 0; i < 6; i++) {
		deep += "/a directory with a name of some length " + std::to_string(i);
		dir(deep);
	}
	file(deep + "/at the bottom", 3000);
	file(std::string(180, 'n'), 5);
	PaxItem& old = file("docs/before 1970", 1);
	old.mtime = {.seconds = -86'400, .nanos = 250'000'000};
	file("docs/a megabyte", (size_t{1} << 20) + 17);
	PaxItem link;
	link.path = "docs/link";
	link.kind = pax::Kind::Symlink;
	link.link = "plain.txt";
	link.mode = 0777;
	all.push_back(link);
	link.path = "docs/long link";
	link.link = "../deep/" + std::string(150, 'x');
	link.attrs = {{type_code("CSTR"), "of a link", {'l'}}};
	all.push_back(link);
	PaxItem hard;
	hard.path = "docs/hard";
	hard.kind = pax::Kind::HardLink;
	hard.link = "docs/plain.txt";
	hard.mtime = {.seconds = 1'800'000'123, .nanos = 123'456'789}; // one node, one time
	all.push_back(hard);
	return all;
}

struct VectorSink final : pax::Sink {
	std::vector<u8> bytes;
	bool write(pax::Bytes more) override
	{
		bytes.insert(bytes.end(), more.begin(), more.end());
		return true;
	}
};
struct SpanSource final : pax::Source {
	pax::Bytes left;
	explicit SpanSource(pax::Bytes all) : left(all) {}
	size_t read(std::span<u8> to) override
	{
		const size_t n = to.size() < left.size() ? to.size() : left.size();
		if (n != 0) {
			std::memcpy(to.data(), left.data(), n);
		}
		left = left.subspan(n);
		return n;
	}
};

inline bool pax_write(const std::vector<PaxItem>& items, pax::Sink& sink)
{
	std::vector<u8> buffer(pax::kWriteBuffer + (size_t{8} << 20)); // room for a control's header
	pax::Writer w(sink, buffer);
	bool good = w.begin();
	for (const PaxItem& item : items) {
		std::vector<pax::Attribute> attrs;
		attrs.reserve(item.attrs.size());
		for (const PaxAttr& a : item.attrs) {
			attrs.push_back({.type = a.type, .name = bytes_of(a.name), .value = a.value});
		}
		const pax::Member m{.path = bytes_of(item.path),
		                    .kind = item.kind,
		                    .link = bytes_of(item.link),
		                    .size = item.data.size(),
		                    .mode = item.mode,
		                    .mtime = item.mtime,
		                    .has_atime = item.has_atime,
		                    .has_created = item.has_created,
		                    .atime = item.atime,
		                    .created = item.created};
		good = good && w.member(m, attrs) && w.data(item.data) && w.end() && w.short_by() == 0;
	}
	return good && w.finish();
}

struct Unpacked {
	std::vector<PaxItem> items;
	std::vector<std::string> refused; // paths, in the archive's order
	std::vector<pax::Why> whys;
	std::vector<std::string> missing; // values that are said to be in a member that is not there
	pax::Error error = pax::Error::None;
	u32 version = 0, unknown = 0;
};

// As KaOS's reader does (§4.4): a value's member is no file of the result.
inline Unpacked pax_read(pax::Bytes archive, size_t buffer_size = pax::kReadBuffer)
{
	Unpacked out;
	SpanSource source(archive);
	std::vector<u8> buffer(buffer_size);
	pax::Reader r(source, buffer);
	std::map<std::string, std::vector<u8>> values;
	pax::Entry e;
	for (;;) {
		const pax::Got got = r.next(e);
		if (got == pax::Got::End) {
			break;
		}
		if (got == pax::Got::Error) {
			out.error = r.error();
			break;
		}
		if (got == pax::Got::Refused) {
			out.refused.push_back(string_of(e.path));
			out.whys.push_back(r.why());
			continue;
		}
		PaxItem item;
		item.path = string_of(e.path);
		item.kind = e.kind;
		item.link = string_of(e.link);
		item.mode = e.mode;
		item.mtime = e.mtime;
		item.has_atime = e.has_atime;
		item.has_created = e.has_created;
		item.atime = e.atime;
		item.created = e.created;
		out.unknown += e.unknown;
		for (u32 i = 0; i < e.attributes; i++) {
			pax::Record record;
			if (!r.attribute(i, record)) {
				out.error = pax::Error::Record;
				return out;
			}
			PaxAttr a{.type = record.type, .name = string_of(record.name), .value = {}};
			if (record.at.empty()) {
				a.value.assign(record.value.begin(), record.value.end());
			} else if (const auto it = values.find(string_of(record.at)); it != values.end()) {
				a.value = it->second;
			} else {
				out.missing.push_back(a.name);
				continue;
			}
			// Of two with one name the later one is the member's.
			std::erase_if(item.attrs, [&](const PaxAttr& b) { return b.name == a.name; });
			item.attrs.push_back(std::move(a));
		}
		item.data.resize(e.size);
		size_t done = 0;
		while (done < item.data.size()) {
			const size_t n = r.read(std::span<u8>(item.data).subspan(done));
			if (n == 0) {
				break;
			}
			done += n;
		}
		if (done != item.data.size()) {
			out.error = r.error();
			break;
		}
		if (e.value_member) {
			values[item.path] = std::move(item.data);
		} else {
			out.items.push_back(std::move(item));
		}
	}
	out.version = r.version();
	return out;
}

} // namespace kaos::test
