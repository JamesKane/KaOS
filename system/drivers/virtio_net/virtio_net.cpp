// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// virtio's network card (virtio 1.2 §5.1) behind the network protocol (LLD-05.6). One queue each
// way. The header before each frame is in the driver's own memory, never in the client's pool.
#include <kaos/driver/network_server.hpp>
#include <kaos/driver/run.hpp>
#include <kaos/virtio/mmio.hpp>

using namespace kaos::driver;

namespace {

using P = SysPlatform;
using Queue = kaos::virtio::Queue<P>;
using kaos::virtio::Run;

constexpr uint32_t kCard = 1, kReceive = 0, kTransmit = 1, kHeaderBytes = 12, kMtu = 1500;

enum Feature : uint64_t {
	kChecksum = 1U << 0,
	kGuestChecksum = 1U << 1,
	kHasMtu = 1U << 3,
	kMac = 1U << 5,
	kLinkStatus = 1U << 16,
};
enum Config : uint32_t { kConfigMac = 0, kConfigStatus = 6, kConfigMtu = 10 };
enum : uint8_t { kNeedsChecksum = 1, kDataValid = 2 }; // Header.flags

struct Header {
	uint8_t flags, segment_type;
	uint16_t header_length, segment, checksum_start, checksum_offset, buffers;
	uint32_t unused; // so that none is in two pages, which need not be side by side
};
static_assert(sizeof(Header) == 16 && offsetof(Header, unused) == kHeaderBytes);

class VirtioNet final : public NetworkDevice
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
		}
		return t_.device_id() == kCard ? t_.reset() : Status::NotFound;
	}
	Status attach(Device<P>& d);
	void detach(Device<P>&) { server_.stop(); }
	static uint8_t access(uint64_t tag) { return NetworkServer::access(tag); }
	void serve(kaos::service::Ask& ask, Client& c) { server_.serve(ask, c); }
	void closed(Client& c) { server_.closed(c); }
	NetworkServer& generic() { return server_; }

	kaos_net_info info() override { return info_; }
	uint32_t send_room() override { return queue_[kTransmit].room() / 2; }
	uint32_t fill_room() override { return queue_[kReceive].room() / 2; }
	Status send(const NetSend& f) override
	{
		headers_.set(f.token, &Header::flags, f.checksum ? uint8_t{kNeedsChecksum} : uint8_t{0});
		headers_.set(f.token, &Header::checksum_start, f.checksum ? f.start : uint16_t{0});
		headers_.set(f.token, &Header::checksum_offset, f.checksum ? f.offset : uint16_t{0});
		const Run runs[] = {{header(f.token), kHeaderBytes, false}, {f.address, f.length, false}};
		return offer(kTransmit, runs, f.token);
	}
	Status fill(const NetFill& f) override
	{
		const Run runs[] = {{header(f.token), kHeaderBytes, true}, {f.address, f.length, true}};
		return offer(kReceive, runs, f.token);
	}
	void kick() override
	{
		for (uint32_t q = 0; q < 2; q++) {
			if (offered_[q] && queue_[q].kick()) {
				t_.notify(q);
			}
			offered_[q] = false;
		}
	}
	bool poll(uint32_t most) override;
	Status restart() override
	{
		const Status s = t_.reset();
		return s == Status::Ok ? set_up() : s;
	}

  private:
	uint64_t header(uint32_t token) const { return header_memory_.device(token * sizeof(Header)); }
	Status offer(uint32_t q, std::span<const Run> runs, uint32_t token)
	{
		const Status s = queue_[q].add(runs, token);
		offered_[q] = offered_[q] || s == Status::Ok;
		return s;
	}
	Status set_up();
	NetLink link() const
	{
		return {.up =
		            (features_ & kLinkStatus) == 0 || (t_.config<uint16_t>(kConfigStatus) & 1) != 0,
		        .flags = KAOS_NET_FULL_DUPLEX,
		        .speed = 0};
	}

	Device<P>* d_ = nullptr;
	Mmio<P, 0x200> r_;
	kaos::virtio::Transport<P> t_;
	Queue queue_[2];
	DmaRegion ring_[2];
	DmaRegion header_memory_;
	Shared<P, Header> headers_; // by token
	uint64_t features_ = 0;
	kaos_net_info info_{};
	bool offered_[2]{};
	NetworkServer server_;
};

// After a reset. The device runs, and has nothing to send or to fill.
Status VirtioNet::set_up()
{
	const Expected<uint64_t> features =
	    t_.begin(kChecksum | kGuestChecksum | kHasMtu | kMac | kLinkStatus);
	if (!features) {
		return features.status;
	}
	features_ = features.value;
	for (uint32_t q = 0; q < 2; q++) {
		uint32_t size = kaos::virtio::kQueueMax;
		for (const uint32_t most = t_.queue_max(q); size > most;) {
			size /= 2;
		}
		if (size < 8) {
			return Status::Unsupported;
		}
		__builtin_memset(ring_[q].data, 0, ring_[q].size);
		queue_[q].open(ring_[q], size);
		if (const Status s = t_.queue(q, queue_[q]); s != Status::Ok) {
			return s;
		}
		offered_[q] = false;
	}
	t_.start();
	return Status::Ok;
}

Status VirtioNet::attach(Device<P>& d)
{
	static_assert(kNetHeld >= kaos::virtio::kQueueMax); // half of each queue
	for (DmaRegion& m : ring_) {
		const Expected<DmaRegion> made =
		    d.dma(DmaKind::Shared, Queue::bytes(kaos::virtio::kQueueMax));
		if (!made) {
			return made.status;
		}
		m = made.value;
	}
	const Expected<DmaRegion> headers = d.dma(DmaKind::Shared, kNetHeld * sizeof(Header));
	if (!headers) {
		return headers.status;
	}
	header_memory_ = headers.value;
	headers_ = {header_memory_, 0, kNetHeld};
	if (const Status s = set_up(); s != Status::Ok) {
		return s;
	}
	if ((features_ & kMac) != 0) {
		for (uint32_t i = 0; i < 6; i++) {
			info_.address[i] = t_.config<uint8_t>(kConfigMac + i);
		}
	} else { // of this start alone (§4.7)
		const uint64_t x = P::now() * 0x9E37'79B9'7F4A'7C15;
		__builtin_memcpy(info_.address, reinterpret_cast<const std::byte*>(&x) + 2, 6);
		info_.flags = KAOS_NET_MADE_UP;
	}
	if (info_.flags != 0 || (info_.address[0] & 1) != 0) {
		info_.address[0] = static_cast<uint8_t>((info_.address[0] & 0xFCU) | 2U);
	}
	const uint32_t mtu = (features_ & kHasMtu) != 0 ? t_.config<uint16_t>(kConfigMtu) : kMtu;
	info_.mtu_max = static_cast<uint16_t>(mtu >= 68 && mtu < kMtu ? mtu : kMtu);
	info_.offloads = ((features_ & kChecksum) != 0 ? uint32_t{KAOS_NET_CHECKSUM_OUT} : 0U) |
	                 ((features_ & kGuestChecksum) != 0 ? uint32_t{KAOS_NET_CHECKSUM_IN} : 0U);
	info_.ring_sets = 1;

	const Expected<SysLine> line = d.line();
	if (!line) {
		return line.status;
	}
	Status s = server_.thread().loop.on(line.value, [this](uint64_t, bool& cause) {
		const auto why = t_.interrupt();
		cause = why.word != 0;
		if (why.get<kaos::virtio::mmio::InterruptStatus::Config>()) {
			server_.link(link());
		}
		server_.pump();
	});
	s = s == Status::Ok ? server_.open(d, *this, link()) : s;
	if (s != Status::Ok) {
		return s;
	}
	return d
	    .publish({.device_class = KAOS_DEVICE_NETWORK,
	              .index = 0,
	              .access = KAOS_ACCESS_ALL,
	              .leaf = "",
	              .vendor = "virtio",
	              .model = "Network Card",
	              .serial = {}})
	    .status;
}

bool VirtioNet::poll(uint32_t most)
{
	uint32_t token = 0, length = 0, n = 0;
	while (n < most && queue_[kTransmit].completed(token, length)) {
		server_.sent(token, true);
		n++;
	}
	bool more = n == most;
	for (n = 0; n < most && queue_[kReceive].completed(token, length); n++) {
		// Either way nobody has to look at the checksum again.
		const bool right = token < kNetHeld && (headers_.get(token, &Header::flags) &
		                                        (uint32_t{kNeedsChecksum} | kDataValid)) != 0;
#ifdef KAOS_NET_FLAW_LENGTH
		length += kHeaderBytes;
#endif
		server_.received(token, length < kHeaderBytes ? 0 : length - kHeaderBytes, true,
		                 right ? uint16_t{KAOS_NET_CHECKSUM} : uint16_t{0});
	}
	return more || n == most;
}

} // namespace

int kaos::service::service_main()
{
	return kaos::driver::run<VirtioNet>();
}
