// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// startup.roundtrip (LLD-03.1 §8): blocks of every size are read back as they were built; and one
// block for each thing startup_open() refuses.
#include <cstdio>
#include <cstring>
#include <functional>
#include <kaos/ktest/ktest.hpp>
#include <kaos/startup.hpp>
#include <kaos/startup/chacha20.hpp>
#include <string>
#include <vector>

using namespace kaos;

namespace {

struct Block {
	std::vector<uint64_t> words; // 8-aligned
	uint64_t size = 0;

	explicit Block(const StartupContents& c)
	    : words((startup_size(c) + 7) / 8), size(startup_size(c))
	{
		if (size != 0) {
			startup_build(c, words.data());
		}
	}
	template <class T = char> T* at(uint64_t offset)
	{
		return reinterpret_cast<T*>(reinterpret_cast<char*>(words.data()) + offset);
	}
	kaos_startup_header& header() { return *at<kaos_startup_header>(0); }
	StartupError open(Startup& s) const { return startup_open(words.data(), s); }
};

struct Sample {
	std::vector<std::string> strings;
	std::vector<const char*> argv, envp;
	std::vector<StartupContents::Slot> slots;
	std::vector<StartupContents::Mount> mounts;
	std::vector<kaos_startup_fd> fds;
	std::vector<kaos_image_segment> segments;
	StartupContents c;

	explicit Sample(uint32_t n)
	{
		strings.reserve(size_t{3} * n);
		const auto text = [&](const std::string& s) { return strings.emplace_back(s).c_str(); };
		for (uint32_t i = 0; i < n; i++) {
			argv.push_back(text("argument " + std::to_string(i)));
			envp.push_back(text("NAME" + std::to_string(i) + "=value " + std::to_string(i)));
			mounts.push_back({.path = text("/mount/" + std::to_string(i)),
			                  .slot = uint16_t(i % 16),
			                  .flags = 1,
			                  .rights = i,
			                  .volume = i * 7ull});
			fds.push_back({.fd = i,
			               .kind = KAOS_FD_FILE,
			               .slot = 3,
			               .slots = 2,
			               .reserved0 = 0,
			               .record = i / 2,
			               .offset = i * 11ull,
			               .status_flags = 4,
			               .reserved1 = 0});
		}
		for (uint32_t i = 0; i < 16 + n % 1000; i++) {
			slots.push_back({.name = i == 11 ? "bootfs" : nullptr,
			                 .handle = i + 1ull,
			                 .kind = uint8_t(i),
			                 .flags = 0,
			                 .aux = i});
		}
		for (uint32_t i = 0; i < n % 7; i++) {
			segments.push_back({.vaddr = i * 4096ull,
			                    .filesz = i,
			                    .memsz = i + 1,
			                    .page = i,
			                    .prot = 1,
			                    .memory = 1,
			                    .reserved = 0});
		}
		c.header.exe_entry = 0x1234;
		c.exe_path = "/apps/Foo/Foo";
		c.argv = argv.data();
		c.envp = envp.data();
		c.slots = slots.data();
		c.mounts = mounts.data();
		c.fds = fds.data();
		c.segments = segments.data();
		c.argc = c.envc = n;
		c.slot_count = uint16_t(slots.size());
		c.mount_count = c.fd_count = uint16_t(n);
		c.segment_count = uint16_t(segments.size());
	}
};

bool reads_back(const Sample& in, const Startup& s)
{
	const kaos_startup_header& h = s.header();
	bool ok = h.argc == in.c.argc && h.envc == in.c.envc && h.exe_entry == 0x1234 &&
	          std::strcmp(s.exe_path(), "/apps/Foo/Foo") == 0 && s.string(h.cwd_path) == nullptr;
	for (uint32_t i = 0; i < h.argc; i++) {
		ok = ok && std::strcmp(s.argument(i), in.argv[i]) == 0 &&
		     std::strcmp(s.variable(i), in.envp[i]) == 0;
	}
	for (uint32_t i = 0; i < h.slot_count; i++) {
		ok = ok && s.slot(i) == in.slots[i].handle && s.slots()[i].aux == in.slots[i].aux &&
		     s.slots()[i].kind == in.slots[i].kind;
	}
	for (uint32_t i = 0; i < h.mount_count; i++) {
		const kaos_startup_mount& m = s.mounts()[i];
		ok = ok && std::strcmp(s.string(m.path), in.mounts[i].path) == 0 &&
		     m.slot == in.mounts[i].slot && m.rights == i && m.volume == i * 7ull;
	}
	return ok &&
	       (h.fd_count == 0 || std::memcmp(s.fds(), in.fds.data(), in.fds.size() * 32) == 0) &&
	       (h.segment_count == 0 ||
	        std::memcmp(s.segments(), in.segments.data(), in.segments.size() * 24) == 0);
}

struct Fault {
	const char* what;
	StartupError want;
	std::function<void(Block&)> change;
};
// NOLINTNEXTLINE(bugprone-throwing-static-initialization): no memory, no test
const Fault kFaults[] = {
    {"magic", StartupError::BadMagic, [](Block& b) { b.header().magic++; }},
    {"version", StartupError::BadVersion, [](Block& b) { b.header().version = 2; }},
    {"ABI", StartupError::BadVersion, [](Block& b) { b.header().abi_version = 0x20000; }},
    {"a short header", StartupError::BadSize, [](Block& b) { b.header().header_size = 248; }},
    {"a long header", StartupError::BadSize, [](Block& b) { b.header().header_size = 65535; }},
    {"total size", StartupError::BadSize, [](Block& b) { b.header().total_size = (2 << 20) + 1; }},
    {"15 slots", StartupError::BadTable, [](Block& b) { b.header().slot_count = 15; }},
    {"7 segments", StartupError::BadTable, [](Block& b) { b.header().segment_count = 7; }},
    {"slots in the header", StartupError::BadTable, [](Block& b) { b.header().slots_off = 0; }},
    {"unaligned mounts", StartupError::BadTable, [](Block& b) { b.header().mounts_off += 4; }},
    {"descriptors outside", StartupError::BadTable,
	 [](Block& b) { b.header().fds_off = 0xFFFFFFF8; }},
    {"argc", StartupError::BadTable, [](Block& b) { b.header().argc = 0x40000001; }},
    {"no end of the strings", StartupError::BadString, [](Block& b) { *b.at(b.size - 1) = 'x'; }},
    {"strings outside", StartupError::BadString, [](Block& b) { b.header().strings_size++; }},
    {"the path outside", StartupError::BadString, [](Block& b) { b.header().exe_path = 8; }},
    {"an argument outside", StartupError::BadString,
	 [](Block& b) { *b.at<uint32_t>(b.header().argv_off) = uint32_t(b.size); }},
    {"a slot's name outside", StartupError::BadString,
	 [](Block& b) { b.at<kaos_startup_slot>(b.header().slots_off)->name = 1; }},
    {"a mount without a path", StartupError::BadString,
	 [](Block& b) { b.at<kaos_startup_mount>(b.header().mounts_off)->path = 0; }},
    {"a mount's slot", StartupError::BadSlot,
	 [](Block& b) { b.at<kaos_startup_mount>(b.header().mounts_off)->slot = 1024; }},
    {"a descriptor's slots", StartupError::BadSlot,
	 [](Block& b) { b.at<kaos_startup_fd>(b.header().fds_off)->slots = 1022; }},
};

} // namespace

KTEST_CASE(startup, roundtrip)
{
	for (const uint32_t n : {0, 1, 2, 5, 6, 100, 1000}) {
		const Sample in(n);
		const Block b(in.c);
		Startup s;
		REQUIRE(b.size != 0);
		REQUIRE(b.open(s) == StartupError::Ok);
		CHECK(reads_back(in, s));
		CHECK(s.find("bootfs") == &s.slots()[11]);
		CHECK(s.find("boot") == nullptr);
		CHECK(n < 2 || std::strcmp(s.environment("NAME1"), "value 1") == 0);
		CHECK(s.environment("NAME") == nullptr);
	}
}

KTEST_CASE(startup, faults)
{
	const Sample in(5);
	for (const Fault& f : kFaults) {
		Block b(in.c);
		f.change(b);
		Startup s;
		const StartupError got = b.open(s);
		CHECK(got == f.want);
		if (got != f.want) {
			std::fprintf(stderr, "%s: %s, want %s\n", f.what, error_name(got), error_name(f.want));
		}
	}
}

KTEST_CASE(startup, too_large)
{
	const std::string half(1 << 20, 'a');
	const char* const argv[] = {half.c_str(), half.c_str()};
	Sample in(0);
	in.c.argv = argv;
	in.c.argc = 1;
	CHECK(startup_size(in.c) != 0);
	in.c.argc = 2;
	CHECK(startup_size(in.c) == 0);
	in.c.argc = 0;
	in.c.slot_count = 15;
	CHECK(startup_size(in.c) == 0);
}

KTEST_CASE(startup, keys)
{
	const uint8_t random[32] = {1, 2, 3};
	uint8_t guard[32], addresses[32], again[32];
	startup_key(random, RandomUse::StackGuard, guard);
	startup_key(random, RandomUse::Addresses, addresses);
	startup_key(random, RandomUse::StackGuard, again);
	CHECK(std::memcmp(guard, addresses, 32) != 0);
	CHECK(std::memcmp(guard, again, 32) == 0);
}

// RFC 8439 §2.3.2, and appendix A.1's first: a zero key's stream.
KTEST_CASE(startup, chacha20)
{
	uint32_t key[8];
	for (uint32_t i = 0; i < 8; i++) {
		key[i] = 0x03020100 + 0x04040404 * i;
	}
	const uint32_t nonce[3] = {0x09000000, 0x4a000000, 0};
	const uint32_t want[16] = {0xe4e7f110, 0x15593bd1, 0x1fdd0f50, 0xc47120a3,
	                           0xc7f4d1c7, 0x0368c033, 0x9aaa2204, 0x4e6cd4c3,
	                           0x466482d2, 0x09aa9f07, 0x05d7c214, 0xa2028bd9,
	                           0xd19c12b5, 0xb94e16de, 0xe883d0cb, 0x4e3c50a2};
	uint32_t got[16];
	ChaCha20::block(key, 1, nonce, got);
	CHECK(std::memcmp(got, want, sizeof want) == 0);

	const uint8_t zero[32] = {};
	const uint8_t stream[16] = {0x76, 0xb8, 0xe0, 0xad, 0xa0, 0xf1, 0x3d, 0x90,
	                            0x40, 0x5d, 0x6a, 0xe5, 0x53, 0x86, 0xbd, 0x28};
	ChaCha20 r;
	r.seed(zero);
	uint8_t first[100], second[100];
	r.fill(first, sizeof first);
	CHECK(std::memcmp(first, stream, sizeof stream) == 0);
	// The next request is not the old stream's rest: its key is gone.
	r.fill(second, sizeof second);
	ChaCha20 whole;
	whole.seed(zero);
	uint8_t both[200];
	whole.fill(both, sizeof both);
	CHECK(std::memcmp(both, first, sizeof first) == 0);
	CHECK(std::memcmp(both + 100, second, sizeof second) != 0);
}
