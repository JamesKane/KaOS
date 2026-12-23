// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A driver for QEMU's disk and its random numbers, over libdriver and system/libs/virtio (LLD-05.1
// §8 `devices.*`, LLD-05.2 §8 `driver.qemu`). Its clients are in service_virtio.cpp.
#include "fake.hpp"

#include <kaos/driver/run.hpp>
#include <kaos/virtio/mmio.hpp>

using namespace kaos::driver;

namespace {

using P = SysPlatform;
using Queue = kaos::virtio::Queue<P>;

constexpr uint32_t kSlots = 32, kSlotBytes = 64 * 1024, kReadBytes = 4096;
constexpr uint32_t kDisk = 2, kSectorBytes = 512;
constexpr uint8_t kPattern = 0xA5;

struct Header { // of a disk's request
	uint32_t type, reserved;
	uint64_t sector;
};

class VirtioTest
{
  public:
	Status stop_device(Device<P>& d)
	{
		const Status s = open(d);
		return s == Status::Ok ? t_.reset() : s;
	}
	Status attach(Device<P>& d);
	void detach(Device<P>&)
	{
		q_.abandon([this](uint32_t slot) { reply(slot, Status::Gone, 0); });
	}
	static uint8_t access(uint64_t tag)
	{
		return tag == fake::kDie || tag == fake::kRun ? KAOS_ACCESS_WRITE : KAOS_ACCESS_READ;
	}
	void serve(kaos::service::Ask& ask, Client&);

  private:
	Status open(Device<P>& d)
	{
		if (d_ != nullptr) {
			return Status::Ok;
		}
		d_ = &d;
		const Status s = d.map(r_);
		t_ = kaos::virtio::Transport<P>(r_);
		return s;
	}
	bool disk() const { return t_.device_id() == kDisk; }
	Status request(uint32_t slot, uint64_t sector, uint32_t bytes, uint64_t token);
	void fired();
	void reply(uint32_t slot, Status s, uint64_t value)
	{
		if (token_[slot] == 0) {
			return;
		}
		uint64_t* const w = kaos::service::me().words;
		w[0] = static_cast<uint64_t>(s);
		w[1] = value;
		(void)kaos::service::kcall(KAOS_SYS_IPC_REPLY, token_[slot], KAOS_DEV_DONE,
		                           kaos_meta(2, 0));
		token_[slot] = 0;
	}

	Device<P>* d_ = nullptr;
	Mmio<P, 0x200> r_;
	kaos::virtio::Transport<P> t_;
	Queue q_;
	Shared<P, Header> header_;
	Shared<P, uint8_t> status_;
	Buffer<P> data_;
	Loan<P> loan_[kSlots];
	uint64_t token_[kSlots]{};
	bool busy_[kSlots]{};
};

Status VirtioTest::attach(Device<P>& d)
{
	if (const Status s = open(d); s != Status::Ok) { // the control has not stopped it
		return s;
	}
	if (d.header().start_number > 1) {
		P::sleep_until(P::now() + 50'000'000); // the pages of the last one are free by then
	}
	constexpr uint32_t kSize = 128; // three runs for each slot
	const Expected<DmaRegion> ring = d.dma(DmaKind::Shared, Queue::bytes(kSize)),
	                          small = d.dma(DmaKind::Shared, kSlots * (sizeof(Header) + 1)),
	                          data = d.dma(DmaKind::Buffer, size_t{kSlots} * kSlotBytes,
							               {.align = kSlotBytes, .run = kSlotBytes});
	if (!ring || !small || !data) {
		return !ring ? ring.status : !small ? small.status : data.status;
	}
	data_ = Buffer<P>(data.value);
	header_ = {small.value, 0, kSlots};
	status_ = {small.value, kSlots * sizeof(Header), kSlots};
	if (disk() && d.header().start_number > 1) {
		// The pages of the driver before this one are free, and these are likely the same. If its
		// device still has requests, it writes here.
		const std::span<std::byte> all = data_.bytes(0, size_t{kSlots} * kSlotBytes);
		for (std::byte& b : all) {
			b = std::byte{kPattern};
		}
		P::sleep_until(P::now() + 500'000'000);
		for (const std::byte& b : all) {
			if (*const_cast<const volatile std::byte*>(&b) != std::byte{kPattern}) {
				d.log(3, "FAIL a page that was free is written");
				return Status::IoError;
			}
		}
	}
	kaos_cap_info info{};
	(void)kaos::service::kcall(KAOS_SYS_CAP_INFO, ring.value.memory,
	                           reinterpret_cast<uint64_t>(&info));
	kaos::service::TextOf<80> t;
	t << (disk() ? "disk" : "random") << ": rings "
	  << ((info.aux1 & KAOS_MEM_ATTR_UNCACHED) != 0 ? "uncached" : "cached") << ", buffers "
	  << (data.value.upkeep == Upkeep::None ? "as they are" : "lent");
	d.log(3, t.view());
	const Expected<uint64_t> features = t_.begin(0);
	if (!features) {
		return features.status;
	}
	uint32_t size = kSize;
	for (const uint32_t most = t_.queue_max(0); size > most;) {
		size /= 2;
	}
	if (size == 0) {
		return Status::Unsupported;
	}
	q_.open(ring.value, size);
	if (const Status s = t_.queue(0, q_); s != Status::Ok) {
		return s;
	}
	const Expected<SysLine> line = d.line();
	if (!line) {
		return line.status;
	}
	const Status s = d.loop.on(line.value, [this](uint64_t, bool& cause) {
		cause = t_.interrupt().word != 0;
		fired();
	});
	if (s != Status::Ok) {
		return s;
	}
	t_.start();
	return d
	    .publish({.device_class = disk() ? uint32_t{KAOS_DEVICE_BLOCK} : KAOS_DEVICE_RANDOM,
	              .index = 0,
	              .access = KAOS_ACCESS_ALL,
	              .leaf = "",
	              .vendor = "QEMU",
	              .model = disk() ? "disk" : "random",
	              .serial = ""})
	    .status;
}

Status VirtioTest::request(uint32_t slot, uint64_t sector, uint32_t bytes, uint64_t token)
{
	loan_[slot] = data_.lend(size_t{slot} * kSlotBytes, bytes, Handover::DeviceWrites);
	if (loan_[slot].status() != Status::Ok) {
		return loan_[slot].status();
	}
	kaos::virtio::Run runs[3];
	uint32_t n = 0;
	if (disk()) {
		header_.set(slot, &Header::type, 0U);
		header_.set(slot, &Header::reserved, 0U);
		header_.set(slot, &Header::sector, sector);
		runs[n++] = {header_.device() + slot * sizeof(Header), sizeof(Header), false};
	}
	runs[n++] = {loan_[slot].device(), bytes, true};
	if (disk()) {
		status_.set(slot, uint8_t{0xFF});
		runs[n++] = {status_.device() + slot, 1, true};
	}
	busy_[slot] = true;
	token_[slot] = token;
	return q_.add({runs, n}, slot);
}

void VirtioTest::fired()
{
	for (uint32_t slot = 0, length = 0; q_.completed(slot, length);) {
		const std::span<std::byte> bytes = std::move(loan_[slot]).take();
		busy_[slot] = false;
		uint64_t h = fake::kHashStart;
		const bool good = disk() ? status_.get(slot) == 0 : length != 0;
		for (size_t i = 0; i < (disk() ? bytes.size() : length) && token_[slot] != 0; i++) {
			h = fake::hash(h, static_cast<uint8_t>(bytes[i]));
		}
		reply(slot, good ? Status::Ok : Status::IoError, h);
	}
}

void VirtioTest::serve(kaos::service::Ask& ask, Client&)
{
	switch (ask.tag) {
	case fake::kDie:
		(void)kaos::service::kcall(KAOS_SYS_DOMAIN_KILL,
		                           kaos::service::self().startup.slot(KAOS_SLOT_DOMAIN), 8);
		return;
	case fake::kWho:
		ask.words[0] = KAOS_DEV_DONE;
		ask.words[1] = d_->header().start_number;
		return ask.answer(KAOS_DEV_DONE, 2);
	case fake::kRead:
	case fake::kRun: {
		// Every slot, and nobody waits. No two are neighbours, or QEMU makes one of them.
		const bool all = ask.tag == fake::kRun;
		const uint64_t sector = ask.words[0];
		Status s = Status::Busy;
		for (uint32_t i = 0; i < kSlots && (all || s == Status::Busy); i++) {
			if (!busy_[i]) {
				const uint64_t token = all ? 0 : ask.take_token();
				s = request(i, all ? uint64_t{i} * (2 * kSlotBytes / kSectorBytes) : sector,
				            all ? kSlotBytes : kReadBytes, token);
				if (s != Status::Ok) {
					reply(i, s, 0);
				}
			}
		}
		if (q_.kick()) {
			t_.notify(0);
		}
		ask.words[0] = static_cast<uint64_t>(s);
		return ask.answer(KAOS_DEV_DONE, 1); // if it is still to be answered
	}
	default:
		return;
	}
}

} // namespace

int kaos::service::service_main()
{
	return kaos::driver::run<VirtioTest>();
}
