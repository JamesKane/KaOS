// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// lib/pax (LLD-06.9 §8): there and back, the headers' sizes, and archives that mean harm.
#include "pax_fixture.hpp"

#include <deque>
#include <kaos/ktest/ktest.hpp>

using namespace kaos::test;
using pax::Bytes;
using pax::Error;
using pax::Kind;
using pax::Why;

namespace {

const char* say(const std::string& text)
{
	static std::deque<std::string> kept;
	return kept.emplace_back(text).c_str();
}

// An archive by hand, for what the writer would never write.
struct Raw {
	std::vector<u8> bytes;
	static void octal(u8* field, size_t width, u64 v)
	{
		field[width - 1] = 0;
		for (size_t i = width - 1; i-- != 0; v >>= 3) {
			field[i] = u8('0' + (v & 7));
		}
	}
	// The header's block, for a test to spoil before it is added.
	static std::vector<u8> header(const std::string& name, char type, u64 size,
	                              const std::string& link = "")
	{
		std::vector<u8> h(512);
		std::memcpy(h.data(), name.data(), std::min<size_t>(name.size(), 100));
		octal(h.data() + 100, 8, 0644);
		octal(h.data() + 108, 8, 0);
		octal(h.data() + 116, 8, 0);
		octal(h.data() + 124, 12, size);
		octal(h.data() + 136, 12, 1'800'000'000);
		h[156] = u8(type);
		std::memcpy(h.data() + 157, link.data(), std::min<size_t>(link.size(), 100));
		std::memcpy(h.data() + 257, "ustar\00000", 8);
		sum(h);
		return h;
	}
	static void sum(std::vector<u8>& h)
	{
		std::memset(h.data() + 148, ' ', 8);
		u32 total = 0;
		for (const u8 c : h) {
			total += c;
		}
		octal(h.data() + 148, 7, total);
	}
	Raw& add(const std::vector<u8>& block, const std::string& contents = "")
	{
		bytes.insert(bytes.end(), block.begin(), block.end());
		bytes.insert(bytes.end(), contents.begin(), contents.end());
		bytes.resize((bytes.size() + 511) / 512 * 512);
		return *this;
	}
	Raw& member(const std::string& name, char type = '0', const std::string& contents = "",
	            const std::string& link = "")
	{
		return add(header(name, type, contents.size(), link), contents);
	}
	Raw& extended(const std::string& records, char type = 'x')
	{
		return add(header("PaxHeaders/0", type, records.size()), records);
	}
	Raw& end()
	{
		bytes.resize(bytes.size() + 1024);
		return *this;
	}
};
std::string record(const std::string& key, const std::string& value)
{
	const size_t body = key.size() + value.size() + 3;
	size_t length = body + std::to_string(body).size();
	length = body + std::to_string(length).size();
	return std::to_string(length) + " " + key + "=" + value + "\n";
}

pax::Member file_of(const char* path, u64 size = 0)
{
	pax::Member m;
	m.path = pax::text(path);
	m.size = size;
	return m;
}

} // namespace

// `pax.round`: there and back is the same.
KTEST_CASE(pax, round)
{
	const std::vector<PaxItem> sample = pax_sample();
	VectorSink sink;
	REQUIRE(pax_write(sample, sink));
	CHECK(sink.bytes.size() % 512 == 0);
	const Unpacked back = pax_read(sink.bytes);
	CHECK(back.error == Error::None && back.refused.empty() && back.missing.empty());
	CHECK(back.version == pax::kVersion && back.unknown == 0);
	REQUIRE(back.items.size() == sample.size());
	for (size_t i = 0; i < sample.size(); i++) {
		const PaxItem &a = sample[i], &b = back.items[i];
		CHECK_MSG(a.path == b.path && a.kind == b.kind && a.link == b.link && a.mode == b.mode,
		          say("the member " + a.path + " came back as " + b.path));
		CHECK_MSG(a.data == b.data, say("the contents of " + a.path));
		CHECK_MSG(a.mtime == b.mtime && a.has_atime == b.has_atime && a.atime == b.atime &&
		              a.has_created == b.has_created && a.created == b.created,
		          say("the times of " + a.path));
		REQUIRE(a.attrs.size() == b.attrs.size());
		for (size_t k = 0; k < a.attrs.size(); k++) {
			CHECK_MSG(a.attrs[k] == b.attrs[k],
			          say("the attribute '" + a.attrs[k].name + "' of " + a.path +
			              " came back as '" + b.attrs[k].name + "' with " +
			              std::to_string(b.attrs[k].value.size()) + " bytes"));
		}
	}
	// The same bytes each time: nothing of the machine or the hour is in them.
	VectorSink again;
	REQUIRE(pax_write(sample, again));
	CHECK(again.bytes == sink.bytes);
}

// §4.4: no member's records are more than kHeaderMax, and no value in them more than
// kValueInHeader, so that another system's `tar` unpacks the files.
KTEST_CASE(pax, header)
{
	VectorSink sink;
	REQUIRE(pax_write(pax_sample(), sink));
	u64 largest = 0, values = 0, headers = 0;
	for (size_t at = 0; at + 512 <= sink.bytes.size();) {
		const u8* h = sink.bytes.data() + at;
		if (h[0] == 0) {
			break;
		}
		u64 size = 0;
		for (size_t i = 124; i < 135; i++) {
			size = size * 8 + u64(h[i] - '0');
		}
		if (h[156] == 'x') {
			headers++;
			largest = std::max(largest, size);
		}
		values += std::memcmp(h, pax::kValuesDir, sizeof pax::kValuesDir - 1) == 0 ? 1 : 0;
		at += 512 + (size + 511) / 512 * 512;
	}
	CHECK_MSG(largest <= pax::kHeaderMax, say("a header of " + std::to_string(largest) + " bytes"));
	// Three values are too large for a header, and of the twelve pieces some do not fit.
	CHECK(headers > 10 && values >= 5 && values < 12);
}

// `pax.evil`, as far as it is the reader's: paths that lead out, numbers that overflow, records
// that lie, a million records.
KTEST_CASE(pax, evil)
{
	// Paths: each is refused, and what follows is read.
	{
		Raw raw;
		const std::vector<std::string> bad = {"../up", "/absolute", "a/../b", "a//b",
		                                      "a/./b", "..",        "a/.."};
		for (const std::string& path : bad) {
			raw.member(path, '0', "harm");
		}
		raw.member("link out", '1', "", "../../etc/passwd");
		raw.extended(record("path", "x/../../y")).member("named in a record");
		raw.extended(record("path", std::string(300, 'p'))).member("a part that is too long");
		std::string deep;
		for (u32 i = 0; i < pax::kDepthMax + 1; i++) {
			deep += "d/";
		}
		raw.extended(record("path", deep + "f")).member("too deep");
		raw.member("good", '0', "fine").end();
		const Unpacked got = pax_read(raw.bytes);
		CHECK(got.error == Error::None);
		CHECK_MSG(got.refused.size() == bad.size() + 4,
		          say("refused: " + std::to_string(got.refused.size())));
		for (const Why why : got.whys) {
			CHECK(why == Why::Path);
		}
		REQUIRE(got.items.size() == 1);
		CHECK(got.items[0].path == "good" && string_of(got.items[0].data) == "fine");
	}
	// A link, and then a file through it: both are the unpacker's to open with NO_FOLLOW; the
	// reader says what they are.
	{
		Raw raw;
		raw.member("dir", '2', "", "/etc").member("dir/passwd", '0', "x").end();
		const Unpacked got = pax_read(raw.bytes);
		REQUIRE(got.items.size() == 2);
		CHECK(got.items[0].kind == Kind::Symlink && got.items[0].link == "/etc");
	}
	// What is no file, directory or link is skipped with its contents.
	{
		Raw raw;
		raw.member("device", '3').member("sparse", 'S', "contents").member("after", '0', "a").end();
		const Unpacked got = pax_read(raw.bytes);
		CHECK(got.refused.size() == 2 && got.whys[0] == Why::Unsupported);
		CHECK(got.items.size() == 1 && got.items[0].path == "after");
	}
	// Numbers.
	const auto error_of = [](Raw& raw) { return pax_read(raw.end().bytes).error; };
	{
		Raw raw;
		std::vector<u8> h = Raw::header("big", '0', 0);
		std::memset(h.data() + 124, 0xFF, 12); // GNU's binary form, and negative
		Raw::sum(h);
		CHECK(error_of(raw.add(h)) == Error::Number);
		Raw huge;
		h = Raw::header("big", '0', 0);
		h[124] = 0x80;
		std::memset(h.data() + 125, 0x7F, 11); // 88 bits
		Raw::sum(h);
		CHECK(error_of(huge.add(h)) == Error::Number);
		Raw letters;
		h = Raw::header("big", '0', 0);
		std::memcpy(h.data() + 124, "12345abc", 8);
		Raw::sum(h);
		CHECK(error_of(letters.add(h)) == Error::Number);
		Raw said;
		CHECK(error_of(said.extended(record("size", "99999999999999999999")).member("f")) ==
		      Error::Number);
		Raw when;
		CHECK(error_of(when.extended(record("mtime", "1e9")).member("f")) == Error::Number);
		// GNU's binary form of a size that 11 digits cannot say is read.
		Raw binary;
		h = Raw::header("nine gigabytes", '0', 0);
		std::memset(h.data() + 124, 0, 12);
		h[124] = 0x80;
		h[131] = 2;
		h[132] = 0x40; // 0x2_4000_0000
		Raw::sum(h);
		binary.add(h);
		SpanSource source(binary.bytes);
		std::vector<u8> buffer(pax::kReadBuffer);
		pax::Reader r(source, buffer);
		pax::Entry e;
		CHECK(r.next(e) == pax::Got::Member && e.size == 0x2'4000'0000);
		CHECK(r.next(e) == pax::Got::Error && r.error() == Error::Truncated);
	}
	// A header that is not one, and an archive that ends too early.
	{
		Raw raw;
		std::vector<u8> h = Raw::header("f", '0', 0);
		h[0] = 'g'; // after the sum
		CHECK(error_of(raw.add(h)) == Error::Checksum);
		Raw cut;
		cut.member("f", '0', std::string(2000, 'c'));
		cut.bytes.resize(512 + 700);
		CHECK(pax_read(cut.bytes).error == Error::Truncated);
		cut.bytes.resize(100);
		CHECK(pax_read(cut.bytes).error == Error::Truncated);
	}
	// Records.
	{
		for (const char* lie : {"99 path=x\n", "0 path=x\n", "9 path=x", "5 =x\n",
		                        "12345678901 a=b\n", "x path=y\n", "7 path\n\n", "4 a=\n"}) {
			Raw raw;
			CHECK_MSG(error_of(raw.extended(lie).member("f")) == Error::Record, lie);
		}
		// A million records are too many for the limit; those that fit in it are read, and fast.
		std::string many;
		while (many.size() < pax::kHeaderMaxRead - 64) {
			many += "6 a=b\n";
		}
		Raw fits;
		fits.extended(many + record("path", "the last one")).member("f");
		const Unpacked got = pax_read(fits.end().bytes);
		CHECK(got.error == Error::None && got.items.size() == 1 &&
		      got.items[0].path == "the last one");
		Raw over;
		CHECK(error_of(over.extended(many + many).member("f")) == Error::TooLarge);
		Raw name;
		CHECK(error_of(name.add(Raw::header("././@LongLink", 'L', 5000), std::string(5000, 'n'))
		                   .member("f")) == Error::TooLarge);
		// A reader with a small buffer refuses what does not fit, and reads what does.
		Raw small;
		small.extended(
		    record("path", std::string(3000, 'q').replace(100, 1, "/").replace(300, 1, "/")));
		CHECK(pax_read(small.member("f").end().bytes, 2 * (pax::kPathMax + 1) + 1024).error ==
		      Error::TooLarge);
		Raw little;
		little.extended(record("path", "renamed")).member("f").end();
		CHECK(pax_read(little.bytes, 2 * (pax::kPathMax + 1) + 1024).items.size() == 1);
		CHECK(pax_read(little.bytes, 64).error == Error::TooLarge);
	}
	// Attributes: names by the rules, values where they may be.
	{
		const std::vector<std::string> bad = {"KAOS.attr.zzzzzzzz.x",
		                                      "KAOS.attr.4d494d53",
		                                      "KAOS.attr.4d494d53.",
		                                      "KAOS.attr.4d494d53.a%00b",
		                                      "KAOS.attr.4d494d53.a%4",
		                                      "KAOS.attr.4d494d53.a%zz",
		                                      "KAOS.attr.4d494d53." + std::string(256, 'n')};
		Raw raw;
		for (const std::string& key : bad) {
			raw.extended(record(key, "v")).member("with a bad attribute");
		}
		raw.extended(record("KAOS.attr-at.4d494d53.x", "../outside"))
		    .member("a value from outside");
		raw.extended(record("KAOS.attr-at.4d494d53.x", "docs/plain.txt"))
		    .member("a value that is a file");
		raw.extended(record("KAOS.attr-at.4d494d53.x", ".kaos-attributes/77"))
		    .member("a value that is missing");
		raw.extended(record("KAOS.future", "1") + record("KAOS.attr.4d494d53.twice", "first") +
		             record("path", "first name") + record("KAOS.attr.4d494d53.twice", "second") +
		             record("path", "second name") + record("KAOS.attr.4c4f4e47.empty", "") +
		             record("SCHILY.xattr.user.other", "theirs") + record("uid", "0"))
		    .member("f");
		const Unpacked got = pax_read(raw.end().bytes);
		CHECK(got.error == Error::None && got.refused.size() == bad.size() + 2);
		for (const Why why : got.whys) {
			CHECK(why == Why::Attribute);
		}
		REQUIRE(got.items.size() == 2);
		CHECK(got.missing == std::vector<std::string>{"x"} && got.items[0].attrs.empty());
		const PaxItem& f = got.items[1];
		CHECK(f.path == "second name" && got.unknown == 1); // §6: the last one
		REQUIRE(f.attrs.size() == 2);
		CHECK(f.attrs[0].name == "twice" && string_of(f.attrs[0].value) == "second");
		CHECK(f.attrs[1].name == "empty" && f.attrs[1].value.empty() &&
		      f.attrs[1].type == type_code("LONG"));
	}
}

// Other dialects (§4.5): ustar's prefix, GNU's long names, an archive of `.`, old directories.
KTEST_CASE(pax, dialects)
{
	Raw raw;
	std::vector<u8> h = Raw::header("name", '0', 2);
	std::memcpy(h.data() + 345, "a/prefix", 8);
	Raw::sum(h);
	raw.add(h, "pf");
	const std::string long_name = "long/" + std::string(200, 'L'),
	                  long_link = "to/" + std::string(150, 'K');
	raw.add(Raw::header("././@LongLink", 'K', long_link.size() + 1),
	        long_link + std::string(1, '\0'));
	raw.add(Raw::header("././@LongLink", 'L', long_name.size() + 1),
	        long_name + std::string(1, '\0'));
	raw.member("cut", '2', "", "cut");
	raw.member("./", '5').member("./in the dot", '0', "d").member("old directory/", '0');
	raw.member("after", '0', "a");
	// What is behind the end is not read.
	raw.end().member("behind the end", '0', "x");
	const Unpacked got = pax_read(raw.bytes);
	CHECK(got.error == Error::None && got.refused.empty());
	REQUIRE(got.items.size() == 5);
	CHECK(got.items[0].path == "a/prefix/name" && string_of(got.items[0].data) == "pf");
	CHECK(got.items[1].path == long_name && got.items[1].link == long_link &&
	      got.items[1].kind == Kind::Symlink);
	CHECK(got.items[2].path == "in the dot");
	CHECK(got.items[3].path == "old directory" && got.items[3].kind == Kind::Directory);
	CHECK(got.items[4].path == "after" && got.version == 0);
}

// The writer's own edges (§4.3).
KTEST_CASE(pax, writer)
{
	VectorSink sink;
	std::vector<u8> buffer(pax::kWriteBuffer);
	pax::Writer w(sink, buffer);
	REQUIRE(w.begin());
	// What the reader would refuse is not written.
	for (const char* path : {"../x", "/x", "", "a//b"}) {
		CHECK(!w.member(file_of(path), {}));
	}
	const pax::Attribute nameless{.type = 1, .name = {}, .value = {}};
	CHECK(!w.member(file_of("f"), {&nameless, 1}));
	CHECK(sink.bytes.size() == 1024 && !w.failed());
	// A source that became shorter while it was read: the rest is 0, and the writer says so.
	const std::string part = "only this much";
	REQUIRE(w.member(file_of("short", 1000), {}));
	REQUIRE(w.data(bytes_of(part)) && w.end());
	CHECK(w.short_by() == 1000 - part.size());
	REQUIRE(w.member(file_of("next", 1), {}) && w.data(pax::text("n")) && w.end());
	CHECK(w.short_by() == 0 && w.finish());
	const Unpacked got = pax_read(sink.bytes);
	REQUIRE(got.error == Error::None && got.items.size() == 2);
	std::string want = part;
	want.resize(1000);
	CHECK(string_of(got.items[0].data) == want && string_of(got.items[1].data) == "n");
	// More than the header said is an error, and a sink that fails ends it.
	REQUIRE(w.member(file_of("one", 1), {}));
	CHECK(!w.data(pax::text("two")) && w.failed());
	struct Full final : pax::Sink {
		bool write(Bytes) override { return false; }
	} full;
	pax::Writer to_nothing(full, buffer);
	CHECK(!to_nothing.begin() && to_nothing.failed());
}
