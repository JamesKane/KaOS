// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.2 §8 `fs.fuzz.calls`: the input is a list of calls and ring requests of three clients:
// one with all rights, one that may only read, and the vfs. The numbers are small for the most
// part, so that they name something. No call may touch what is not its own (the sanitizers see
// that), the server may die between any two, and the one that may only read changes nothing.
#include "client.hpp"

using namespace kaos::test;

namespace {

class Input
{
  public:
	Input(const uint8_t* data, size_t size) : left_(data, size) {}
	bool more() const { return !left_.empty(); }
	uint8_t byte()
	{
		if (left_.empty()) {
			return 0;
		}
		const uint8_t b = left_.front();
		left_ = left_.subspan(1);
		return b;
	}
	// Two small halves, as most words are, or any 64 bits.
	uint64_t word()
	{
		const uint8_t kind = byte();
		if (kind < 200) {
			const uint64_t low = byte(), high = byte();
			return low | high << (kind % 2 == 0 ? 32U : 8U);
		}
		if (kind < 220) { // rights
			return uint64_t{kAll} << 32 | byte();
		}
		uint64_t v = 0;
		for (int i = 0; i < 8; i++) {
			v = v << 8 | byte();
		}
		return v;
	}
	std::span<const uint8_t> bytes(size_t n)
	{
		const auto out = left_.first(std::min(n, left_.size()));
		left_ = left_.subspan(out.size());
		return out;
	}

  private:
	std::span<const uint8_t> left_;
};

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	Server server;
	server.volume.capacity = 1 << 20;
	Client all(server);
	Client reads(server, KAOS_FS_READ);
	(void)all.walk(0, "dir", 1, kAll, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_DIRECTORY, 0755);
	(void)all.walk(0, "file", 2, kAll, KAOS_FS_WALK_CREATE);
	(void)all.walk(1, "in", 3, kAll, KAOS_FS_WALK_CREATE);
	std::vector<uint64_t> given[2] = {{all.root}, {reads.root}}; // what each may hand over
	std::vector<uint8_t> area(8192);
	Input in(data, size);
	bool died = false;
	for (uint32_t calls = 0; in.more() && calls < 400; calls++) {
		const uint8_t what = in.byte();
		const uint32_t who = what % 8 < 4 ? 0 : what % 8 < 7 ? 1 : 2;
		if (what >= 250) {
			if (!died) { // what it had is in the state memory; a start takes its 10 ms
				server.start();
				died = true;
			}
			continue;
		}
		const uint64_t badge = who == 0   ? all.badge()
		                       : who == 1 ? reads.badge()
		                                  : uint64_t{KAOS_FS_BADGE_MASTER};
		const uint32_t before = server.volume.changes;
		if (what >= 160 && who != 2) {
			const uint64_t sizes = in.word();
			const kaos_fs_request q{.tag = 1,
			                        .op = in.byte(),
			                        .flags = uint16_t(in.byte() % 4),
			                        .fid = in.byte(),
			                        .offset = in.word(),
			                        .length = uint32_t(sizes),
			                        .area = 0,
			                        .name = uint32_t(sizes >> 32),
			                        .name_length = in.byte(),
			                        .reserved = {}};
			const auto from = in.bytes(in.byte());
			std::copy(from.begin(), from.end(), area.begin());
			std::vector<uint8_t> to(4096);
			(void)server.core->ring(badge, q, area, to);
		} else {
			const uint64_t words[4] = {in.word(), in.word(), in.word(), in.word()};
			const uint64_t tag = who == 2 ? KAOS_FS_SESSION + in.byte() % 70 : in.byte() % 64;
			const auto text = in.bytes(in.byte() % 64);
			const uint8_t with = in.byte();
			const auto& have = given[who == 2 ? 0 : who];
			const Answer a =
			    server.ask({.badge = badge,
				            .tag = tag,
				            .words = words,
				            .text = text,
				            .own_badge = with % 2 != 0,
				            .given = with % 2 != 0 ? have[with / 2 % have.size()] : 0});
			if (a.mint != 0 && who != 2 && given[who].size() < 64) {
				given[who].push_back(a.mint);
			}
		}
		if (who == 1 && server.volume.changes != before) {
			__builtin_trap();
		}
	}
	return 0;
}
