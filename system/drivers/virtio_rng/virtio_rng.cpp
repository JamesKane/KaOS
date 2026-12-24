// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// virtio's entropy device (virtio 1.2 §5.4), as the class `random` (LLD-05.4 §4.4): a read answers
// what the device gave, each byte once, and never makes any up.
#include <kaos/driver/generic_server.hpp>
#include <kaos/driver/run.hpp>
#include <kaos/virtio/mmio.hpp>

using namespace kaos::driver;

namespace {

using P = SysPlatform;
using Queue = kaos::virtio::Queue<P>;

constexpr uint32_t kRandom = 4, kBytes = 1024, kSlots = 2; // one request at a time

class VirtioRng final : public GenericDevice
{
  public:
	Status stop_device(Device<P>& d)
	{
		if (d_ == nullptr) {
			if (const Status s = d.map(r_); s != Status::Ok) {
				return s;
			}
			d_ = &d;
			t_ = kaos::virtio::Transport<P>(r_);
			server_.add(0, *this);
		}
		return t_.device_id() == kRandom ? t_.reset() : Status::NotFound;
	}
	Status attach(Device<P>& d);
	void detach(Device<P>&) {}
	static uint8_t access(uint64_t tag) { return GenericServer::access(tag); }
	void serve(kaos::service::Ask& ask, Client& c) { (void)server_.serve(ask, c); }
	void closed(Client& c) { server_.closed(c); }
	GenericServer& generic() { return server_; }

	Info info() override { return {.device_class = KAOS_DEVICE_RANDOM}; }
	Expected<uint32_t> read(const Client&, uint64_t, std::span<std::byte> to) override;

  private:
	Status ask_for_more();
	void fired();

	Device<P>* d_ = nullptr;
	Mmio<P, 0x200> r_;
	kaos::virtio::Transport<P> t_;
	Queue q_;
	Buffer<P> data_;
	Loan<P> loan_;
	std::byte ready_[kBytes]{};
	uint32_t at_ = 0, end_ = 0;
	bool asked_ = false;
	GenericServer server_;
};

Status VirtioRng::attach(Device<P>& d)
{
	const Expected<DmaRegion> ring = d.dma(DmaKind::Shared, Queue::bytes(kSlots)),
	                          data = d.dma(DmaKind::Buffer, kBytes);
	if (!ring || !data) {
		return !ring ? ring.status : data.status;
	}
	data_ = Buffer<P>(data.value);
	if (const Expected<uint64_t> features = t_.begin(0); !features) {
		return features.status;
	}
	if (t_.queue_max(0) < kSlots) {
		return Status::Unsupported;
	}
	q_.open(ring.value, kSlots);
	if (const Status s = t_.queue(0, q_); s != Status::Ok) {
		return s;
	}
	const Expected<SysLine> line = d.line();
	if (!line) {
		return line.status;
	}
	if (const Status s = d.loop.on(line.value,
	                               [this](uint64_t, bool& cause) {
		                               cause = t_.interrupt().word != 0;
		                               fired();
	                               });
	    s != Status::Ok) {
		return s;
	}
	t_.start();
	if (const Status s = ask_for_more(); s != Status::Ok) {
		return s;
	}
	return d
	    .publish({.device_class = KAOS_DEVICE_RANDOM,
	              .index = 0,
	              .access = KAOS_ACCESS_READ,
	              .leaf = "",
	              .vendor = "virtio",
	              .model = "Entropy",
	              .serial = ""})
	    .status;
}

Status VirtioRng::ask_for_more()
{
	if (asked_) {
		return Status::Ok;
	}
	loan_ = data_.lend(0, kBytes, Handover::DeviceWrites);
	asked_ = true;
	const kaos::virtio::Run run{loan_.device(), kBytes, true};
	Status s = loan_.status();
	s = s == Status::Ok ? q_.add({&run, 1}, 0) : s;
	if (s != Status::Ok) {
		(void)std::move(loan_).take();
		asked_ = false;
		return s;
	}
	if (q_.kick()) {
		t_.notify(0);
	}
	return Status::Ok;
}

void VirtioRng::fired()
{
	uint32_t token = 0, length = 0;
	while (q_.completed(token, length)) {
		const std::span<std::byte> bytes = std::move(loan_).take();
		asked_ = false;
		at_ = 0;
		end_ = length < kBytes ? length : kBytes; // its own account
		__builtin_memcpy(ready_, bytes.data(), end_);
		__builtin_memset(bytes.data(), 0, bytes.size());
		if (end_ == 0) {
			(void)ask_for_more();
		}
	}
	if (at_ != end_) {
		server_.readable(0);
	}
}

Expected<uint32_t> VirtioRng::read(const Client&, uint64_t, std::span<std::byte> to)
{
	if (at_ == end_) {
		const Status s = ask_for_more();
		return {s == Status::Ok ? Status::WouldBlock : s, 0};
	}
	const auto n = static_cast<uint32_t>(to.size() < end_ - at_ ? to.size() : size_t{end_ - at_});
	__builtin_memcpy(to.data(), ready_ + at_, n);
	__builtin_memset(ready_ + at_, 0, n); // nobody gets them twice
#ifndef KAOS_RNG_FLAW_TWICE
	at_ += n;
#endif
	if (at_ == end_) {
		(void)ask_for_more();
	}
	return {Status::Ok, n};
}

} // namespace

int kaos::service::service_main()
{
	return kaos::driver::run<VirtioRng>();
}
