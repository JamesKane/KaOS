// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// libdriver over models (LLD-05.2 §8): registers, the order of accesses, and memory that a device
// uses, on machines whose caches it does not see.
#include "../../libs/drivermodel/model_platform.hpp"
#include "../core/hw_rig.hpp"

#include <kaos/driver/mmio.hpp>
#include <kaos/ktest/ktest.hpp>
#include <random>

namespace drv = kaos::driver;
using drv::Handover;
using drv::Upkeep;
using kaos::test::Model;
using kaos::test::ModelPlatform;
using Status_ = drv::Status;

namespace {

enum class Mode : uint8_t { Off, Slow, Fast, Turbo };
struct Low : drv::Reg<0x00, uint32_t> {
	using First = Bit<0>;
	using Middle = Field<4, 8>;
	using Last = Bit<31>;
	using All = Field<0, 32>;
};
struct Half : drv::Reg<0x2A, uint16_t> {
	using Divider = Field<8, 8>;
	using How = Field<0, 2, Mode>;
};
struct Wide : drv::Reg<0x38, uint64_t> {
	using High = Field<40, 24>;
	using All = Field<0, 64>;
};
struct Slot : drv::RegArray<0x10, 0x4, 4, uint8_t> {
	using Bit7 = Bit<7>;
};
struct Command : drv::WriteOnly<0x30, uint32_t> {
	using Go = Bit<3>;
};
struct Cause : drv::ReadClears<0x34, uint32_t> {
	using Done = Bit<0>;
};

struct Bank : kaos::test::ModelDevice {
	uint8_t bytes[64]{};
	uint64_t read(uint32_t offset, uint32_t size) override
	{
		uint64_t v = 0;
		std::memcpy(&v, bytes + offset, size);
		return v;
	}
	void write(uint32_t offset, uint32_t size, uint64_t v) override
	{
		std::memcpy(bytes + offset, &v, size);
	}
};

struct With {
	Model model;
	With() { ModelPlatform::g = &model; }
	~With() { ModelPlatform::g = nullptr; }
	With(const With&) = delete;
	With& operator=(const With&) = delete;
	std::string did() { return std::exchange(model.trace, {}); }
};

} // namespace

KTEST_CASE(driver, regs)
{
	With w;
	Bank bank;
	w.model.windows = {&bank};
	w.model.sizes = {64};
	const auto at = ModelPlatform::window(0, 64);
	REQUIRE(bool(at));
	CHECK(ModelPlatform::window(0, 65).status == Status_::TooSmall);
	const drv::Mmio<ModelPlatform, 64> regs(at.value);

	regs.write(drv::Value<Low>{}.set<Low::First>(true).set<Low::Middle>(0xFF).set<Low::Last>(true));
	CHECK(w.did() == "w,o S4 " && bank.read(0, 4) == 0x8000'0FF1);
	const auto low = regs.read<Low>();
	CHECK(w.did() == "L4 i,ir ");
	CHECK(low.get<Low::First>() && low.get<Low::Middle>() == 0xFF && low.get<Low::Last>());
	CHECK(low.get<Low::All>() == 0x8000'0FF1);
	regs.update<Low>([](auto& v) { v.template set<Low::Middle>(0x81); });
	CHECK_MSG(w.did() == "L4 i,ir w,o S4 ", "update is one load and one store");
	CHECK(bank.read(0, 4) == 0x8000'0811);

	regs.write(drv::Value<Half>{}.set<Half::Divider>(4).set<Half::How>(Mode::Fast));
	CHECK(w.did() == "w,o S2 " && bank.read(0x2A, 2) == 0x0402 && bank.read(0x28, 2) == 0);
	CHECK(regs.read<Half>().get<Half::How>() == Mode::Fast);
	regs.write(drv::Value<Wide>{}.set<Wide::All>(1).set<Wide::High>(0xABCDEF));
	CHECK(bank.read(0x38, 8) == 0xABCD'EF00'0000'0001);
	(void)w.did();
	for (uint32_t i = 0; i < 4; i++) {
		regs.write<Slot>(uint8_t(0x80 + i), i);
	}
	CHECK(w.did() == "w,o S1 w,o S1 w,o S1 w,o S1 ");
	CHECK(bank.read(0x1C, 1) == 0x83 && regs.read<Slot>(3).get<Slot::Bit7>());
	regs.write(drv::Value<Command>{}.set<Command::Go>(true));
	CHECK(regs.read<Cause>().get<Cause::Done>() == false && bank.read(0x30, 4) == 8);
	(void)w.did();
	regs.write_relaxed(low);
	(void)regs.read_relaxed<Low>();
	CHECK(w.did() == "S4 L4 ");
	regs.put<uint32_t>(3 << 2, 7);
	CHECK(regs.get<uint8_t>(3 << 2) == 7 && w.did() == "w,o S4 L1 i,ir ");
	CHECK(!drv::poll_until<ModelPlatform>([] { return false; }, w.model.time + 5'000'000));
}

KTEST_CASE(driver, reach)
{
	// The K1's EMAC: two windows of its bus. Then a limit of the device's own below the second.
	With w;
	w.model.reach = {{0, 0x7FFF'FFFF}, {0x8000'0000, 0xFFFF'FFFF}};
	const auto both = ModelPlatform::dma(0, drv::DmaKind::Shared, size_t{8} * 4096, {});
	REQUIRE(bool(both));
	uint32_t runs = 0;
	uint64_t bytes = 0;
	both.value.runs(100, size_t{5} * 4096, [&](uint64_t device, size_t offset, size_t n) {
		CHECK(device == both.value.device(offset) && n <= 4096);
		runs++;
		bytes += n;
	});
	CHECK(runs == 6 && bytes == size_t{5} * 4096);
	CHECK(ModelPlatform::dma(0, drv::DmaKind::Shared, size_t{2} * 4096, {.highest = 0x7FFF'FFFF})
	          .status == Status_::NoReach);
	w.model.reach.resize(1);
	CHECK(bool(
	    ModelPlatform::dma(0, drv::DmaKind::Shared, size_t{2} * 4096, {.highest = 0x7FFF'FFFF})));
	const auto one =
	    ModelPlatform::dma(0, drv::DmaKind::Buffer, size_t{8} * 4096, {.run = size_t{8} * 4096});
	REQUIRE(bool(one));
	runs = 0;
	one.value.runs(4000, size_t{7} * 4096, [&](uint64_t, size_t, size_t) { runs++; });
	CHECK(runs == 1);
}

namespace {

// Random lends and takes. `dma` is the model that sees the cache operations, and `pa` where the
// region is in it.
void lend_and_take(kaos::ktest::Context& kt_, const drv::DmaRegion& m, host::DmaModel& dma,
                   uint64_t pa, uint32_t seed)
{
	constexpr uint32_t kPieces = 16;
	const size_t piece = m.size / kPieces;
	const drv::Buffer<ModelPlatform> buffer(m);
	struct Piece {
		drv::Loan<ModelPlatform> loan;
		bool lent = false;
		Handover how = Handover::Both;
	} p[kPieces];
	std::mt19937 rng(seed);
	dma.configure(64, seed + 1, 20'000);
	dma.declare_noncoherent(pa, m.size);
	const auto fill = [&](size_t at, size_t n) {
		dma.cpu_write(pa + at, n);
		std::memset(m.data + at, int(rng() & 0xFF), n);
	};
	const auto lend = [&](uint32_t i, drv::Batch<ModelPlatform>* batch) {
		p[i].how = Handover(rng() % 3);
		const size_t n = (1 + rng() % (piece / 64)) * 64;
		p[i].loan = batch != nullptr ? batch->lend(i * piece, n, p[i].how)
		                             : buffer.lend(i * piece, n, p[i].how);
		p[i].lent = true;
	};
	for (uint32_t step = 0; step < 4000; step++) {
		const uint32_t i = rng() % kPieces;
		if (!p[i].lent) {
			if (rng() % 2 == 0) {
				fill(i * piece + rng() % 64, 1 + rng() % (piece - 64));
			} else if (rng() % 4 != 0) {
				lend(i, nullptr);
				CHECK(p[i].loan.status() == Status_::Ok);
			} else {
				drv::Batch<ModelPlatform> batch(buffer);
				for (uint32_t k = i; k < kPieces && k < i + 3 && !p[k].lent; k++) {
					lend(k, &batch);
				}
				CHECK(batch.done() == Status_::Ok);
			}
			continue;
		}
		const size_t at = i * piece, n = p[i].loan.size();
		if (rng() % 2 == 0) {
			if (p[i].how != Handover::DeviceWrites) {
				dma.device_read(pa + at, n);
			}
			if (p[i].how != Handover::DeviceReads) {
				dma.device_write(pa + at, n);
			}
			continue;
		}
		const std::span<std::byte> data = std::move(p[i].loan).take();
		p[i].lent = false;
		CHECK(data.data() == m.data + at && data.size() == n);
		dma.cpu_read(pa + at, n);
	}
	for (Piece& x : p) {
		if (x.lent) {
			(void)std::move(x.loan).take();
		}
	}
	CHECK(dma.violations().empty());
	if (!dma.violations().empty()) {
		std::fprintf(stderr, "dma: %s\n", dma.violations().front().c_str());
	}
	CHECK(dma.warnings().empty());
}

} // namespace

KTEST_CASE(driver, cache)
{
	for (uint32_t seed = 0; seed < 20; seed++) {
		With w;
		w.model.upkeep = Upkeep::User;
		const auto r = ModelPlatform::dma(0, drv::DmaKind::Buffer, size_t{4} * 4096, {});
		REQUIRE(bool(r));
		lend_and_take(kt_, r.value, w.model.dma, reinterpret_cast<uint64_t>(r.value.data), seed);
	}
	// A coherent stream: no operation on the cache, and none of the kernel's.
	With w;
	const auto r = ModelPlatform::dma(0, drv::DmaKind::Buffer, 4096, {});
	REQUIRE(bool(r));
	const drv::Buffer<ModelPlatform> b(r.value);
	auto loan = b.lend(0, 64, Handover::Both);
	CHECK(w.did().empty() && loan.status() == Status_::Ok);
	(void)std::move(loan).take();
	CHECK(w.did() == "i,ir ");
}

// D-78: the third column of §4.4, with the kernel's own STREAM_SYNC under the library.
KAOS_HOST_TEST(driver, cache_kernel, MachineBuilder::qemu_virt().cores(1))
{
	With w;
	HwRig r(m);
	r.k.noncoherent = 5;
	Party& p = r.driver();
	crucible::cache::set_facts({.cbom_block = 64});
	const uint64_t s = r.run(p, op(KAOS_LEASE_OP_STREAM, r.lease(p), 5)).r1;
	const uint64_t memory = r.pages_of(p, 4, uint64_t{KAOS_MEM_EAGER} | KAOS_MEM_CONTIGUOUS);
	const uint64_t id = r.attach(p, s, memory, 0, 4).r1;
	const uint64_t pa = mem::pa_of(r.frame(p, memory, 0));
	uint64_t table[4];
	for (uint32_t i = 0; i < 4; i++) {
		table[i] = r.address(i);
	}
	uint32_t calls = 0;
	w.model.sync = [&](const drv::DmaRegion&, drv::Range range, drv::Way way) {
		calls++;
		const uint64_t how = way == drv::Way::BeforeRead    ? KAOS_SYNC_TO_DEVICE
		                     : way == drv::Way::BeforeWrite ? KAOS_SYNC_BEFORE_DEVICE_WRITE
		                                                    : KAOS_SYNC_AFTER_DEVICE_WRITE;
		return drv::status_of(r.run(p, user_call(KAOS_SYS_LEASE, KAOS_LEASE_OP_STREAM_SYNC, s, id,
		                                         range.offset, range.length, how))
		                          .status);
	};
	drv::DmaRegion region;
	region.data = static_cast<std::byte*>(m.phys(pa, size_t{4} * 4096));
	region.size = size_t{4} * 4096;
	region.kind = drv::DmaKind::Buffer;
	region.upkeep = Upkeep::Kernel;
	region.addresses = table;
	lend_and_take(kt_, region, m.dma(), pa, 7);
	CHECK(calls > 1000);
	crucible::cache::set_facts({});
}
