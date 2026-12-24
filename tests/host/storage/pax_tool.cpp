// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// For `pax.others` and `pax.theirs` (LLD-06.9 §8): the tests' tree as an archive, and what
// lib/pax reads from an archive, one line for each member, for a script to compare.
//   pax_tool make <archive>     the tree of pax_fixture.hpp
//   pax_tool expect             that tree's lines
//   pax_tool list <archive>     the lines of what is read
#include "pax_fixture.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>

using namespace kaos::test;

namespace {

u64 fnv(const std::vector<u8>& bytes)
{
	u64 h = 0xcbf29ce484222325;
	for (const u8 b : bytes) {
		h = (h ^ b) * 0x100000001b3;
	}
	return h;
}
std::string hex(const std::string& text)
{
	static const char digits[] = "0123456789abcdef";
	std::string out;
	for (const char c : text) {
		out += digits[u8(c) >> 4];
		out += digits[u8(c) & 15];
	}
	return out.empty() ? "-" : out;
}
// kind path size hash seconds nanos link, then for each attribute: type name size hash.
void line(const PaxItem& item)
{
	static const char* const kinds[] = {"file", "dir", "symlink", "hardlink"};
	std::printf("%s %s %zu %016llx %lld %u %s", kinds[size_t(item.kind)], hex(item.path).c_str(),
	            item.data.size(), static_cast<unsigned long long>(fnv(item.data)),
	            static_cast<long long>(item.mtime.seconds), item.mtime.nanos,
	            hex(item.link).c_str());
	for (const PaxAttr& a : item.attrs) {
		std::printf(" %08x %s %zu %016llx", a.type, hex(a.name).c_str(), a.value.size(),
		            static_cast<unsigned long long>(fnv(a.value)));
	}
	std::printf("\n");
}

} // namespace

namespace {

int run(int argc, char** argv)
{
	const std::string what = argc > 1 ? argv[1] : "";
	if (what == "expect") {
		for (const PaxItem& item : pax_sample()) {
			line(item);
		}
		return 0;
	}
	if (what == "make" && argc == 3) {
		VectorSink sink;
		if (!pax_write(pax_sample(), sink)) {
			return 1;
		}
		std::ofstream out(argv[2], std::ios::binary);
		out.write(reinterpret_cast<const char*>(sink.bytes.data()),
		          std::streamsize(sink.bytes.size()));
		return out.good() ? 0 : 1;
	}
	if (what == "list" && argc == 3) {
		std::ifstream in(argv[2], std::ios::binary);
		const std::vector<char> raw((std::istreambuf_iterator<char>(in)),
		                            std::istreambuf_iterator<char>());
		const Unpacked got = pax_read({reinterpret_cast<const u8*>(raw.data()), raw.size()});
		for (const PaxItem& item : got.items) {
			line(item);
		}
		for (const std::string& path : got.refused) {
			std::printf("refused %s\n", hex(path).c_str());
		}
		for (const std::string& name : got.missing) {
			std::printf("missing %s\n", hex(name).c_str());
		}
		if (got.error != pax::Error::None) {
			std::printf("error %u\n", unsigned(got.error));
			return 1;
		}
		return 0;
	}
	std::fprintf(stderr, "usage: pax_tool make <archive> | expect | list <archive>\n");
	return 2;
}

} // namespace

int main(int argc, char** argv)
{
	try {
		return run(argc, argv);
	} catch (...) {
		return 3;
	}
}
