// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What check-driver-code compiles (LLD-05.2 §8). Without WRONG: one access of each kind over the
// real SysPlatform, whose instructions are in driver.table. With WRONG=<n>: a mistake that the
// compiler must find; the script has its words.
#include <kaos/driver/mmio.hpp>
#include <kaos/driver/sys_platform.hpp>

using namespace kaos::driver;

struct Control : Reg<0x10, uint32_t> {};
struct Start : WriteOnly<0x14, uint32_t> {};
struct Causes : ReadClears<0x18, uint32_t> {};
struct Wide : Reg<0x20, uint64_t> {};
using Speed = Control::Field<4, 3>;
struct Outside : Reg<0x100, uint32_t> {};
struct Other : Reg<0x1C, uint32_t> {};
using OfOther = Other::Bit<0>;

using Window = Mmio<SysPlatform, 0x100>;

#ifndef WRONG

namespace {
DmaRegion block(std::byte* at)
{
	DmaRegion m;
	m.data = at;
	m.size = 4096;
	m.block = 64;
	m.kind = DmaKind::Buffer;
	m.upkeep = Upkeep::User;
	return m;
}
} // namespace

extern "C" {
uint32_t read_register(const Window& w)
{
	return w.read<Control>().word;
}
uint64_t read_wide(const Window& w)
{
	return w.read<Wide>().word;
}
void write_register(const Window& w, uint32_t v)
{
	w.write<Start>(v);
}
uint32_t read_unordered(const Window& w)
{
	return w.read_relaxed<Control>().word;
}
void update_register(const Window& w)
{
	w.update<Control>([](Value<Control>& v) { v.set<Speed>(5); });
}
// Of one block, where the program itself keeps the cache.
void lend_block(const void* at)
{
	SysPlatform::clean(at);
	SysPlatform::fence_io();
}
void take_block(const void* at)
{
	SysPlatform::fence_io();
	SysPlatform::flush(at);
	SysPlatform::fence_memory();
}
// The same through the library, whose rules they are.
void lend_whole(std::byte* at)
{
	(void)before<SysPlatform>(block(at), {.offset = 0, .length = 64}, Way::BeforeRead);
}
void lend_to_write(std::byte* at)
{
	(void)before<SysPlatform>(block(at), {.offset = 0, .length = 64}, Way::BeforeWrite);
}
void take_whole(std::byte* at)
{
	(void)after_write<SysPlatform>(block(at), {.offset = 0, .length = 64});
}
void take_coherent(std::byte* at)
{
	DmaRegion m = block(at);
	m.upkeep = Upkeep::None;
	(void)after_write<SysPlatform>(m, {.offset = 0, .length = 64});
}
void publish()
{
	Shared<SysPlatform, uint32_t>::publish();
}
void consume()
{
	Shared<SysPlatform, uint32_t>::consume();
}
}

#else

void wrong_code(const Window& w, const Buffer<SysPlatform>& b)
{
	(void)w;
	(void)b;
#if WRONG == 1   // a field of another register
	(void)w.read<Control>().get<OfOther>();
#elif WRONG == 2 // outside the window
	(void)w.read<Outside>();
#elif WRONG == 3 // it cannot be read back
	(void)w.read<Start>();
#elif WRONG == 4
	w.update<Start>([](Value<Start>&) {});
#elif WRONG == 5  // reading it has an effect
	w.update<Causes>([](Value<Causes>&) {});
#elif WRONG == 6  // two registers' values
	w.write<Control>(w.read<Other>());
#elif WRONG == 7  // too large for the field
	Value<Control> v;
	v.set<Speed>(9);
#elif WRONG == 8  // the bytes of what the device has
	auto loan = b.lend(0, 64, Handover::DeviceReads);
	(void)loan.bytes();
#elif WRONG == 9  // two who take it back
	auto loan = b.lend(0, 64, Handover::DeviceReads);
	auto second = loan;
#elif WRONG == 10 // it is taken once
	auto loan = b.lend(0, 64, Handover::DeviceReads);
	(void)loan.take();
#endif
}

#endif
