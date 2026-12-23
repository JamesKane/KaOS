// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `crash.hostile` (LLD-03.7 §8): a team whose memory is the fuzzer's. Whatever it holds, the report
// ends, within its text.
#include <cstdint>
#include <cstring>
#include <kaos/crash/crash.hpp>
#include <memory>

using namespace kaos;
using namespace kaos::crash;

namespace {

struct Memory {
	const uint8_t* data;
	size_t words;
};
// Addresses begin at 4096, so that small numbers in the data can point into it; it repeats, so
// that chains find more.
bool read(void* self, uint64_t at, uint64_t* out, uint32_t n)
{
	const auto& m = *static_cast<const Memory*>(self);
	for (uint32_t i = 0; i < n; i++) {
		const uint64_t w = at / 8 + i;
		if (w < 512 || w >= 512 + 64 * m.words) {
			return false;
		}
		std::memcpy(&out[i], m.data + (w - 512) % m.words * 8, 8);
	}
	return true;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	constexpr size_t kHead = sizeof(kaos_regs) + 64;
	if (size < kHead + 64) {
		return 0;
	}
	kaos_regs regs{};
	Crash c;
	std::memcpy(&regs, data, sizeof regs);
	std::memcpy(c.fault, data + sizeof regs, 64);
	Memory m{data + kHead, (size - kHead) / 8};
	// The control block points to itself more often than chance has it.
	auto copy = std::make_unique<uint8_t[]>(m.words * 8);
	std::memcpy(copy.get(), m.data, m.words * 8);
	m.data = copy.get();
	if (m.words >= 24 && (regs.x[3] & 1) != 0) {
		regs.x[3] = 4096 + 128;
		std::memcpy(copy.get() + 120, &regs.x[3], 8);
	}
	const Reader reader{.read = read, .context = &m};
	static Images images;
	images.find(reader, regs.x[3]);
	const size_t room = 4096 + regs.x[5] % 60000;
	auto text = std::make_unique<char[]>(room);
	Text out(text.get(), room);
	c.regs = &regs;
	write_crash(out, reader, c);
	write_frames(out, reader, images, regs, kFramesMax, "");
	write_returns(out, reader, images, regs, 1);
	write_code(out, reader, regs.pc);
	write_stack(out, reader, regs, kStackBytes, 1);
	write_images(out, reader, images);
	for (size_t i = 0; i < out.size(); i++) {
		if (static_cast<uint8_t>(text[i]) < 0x20 && text[i] != '\n') {
			__builtin_trap();
		}
	}
	return 0;
}
