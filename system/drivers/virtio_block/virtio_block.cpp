// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// virtio's disk (virtio 1.2 §5.2) behind the block protocol (LLD-05.5). One queue.
#include <kaos/driver/block_server.hpp>
#include <kaos/driver/run.hpp>
#include <kaos/virtio/mmio.hpp>

using namespace kaos::driver;

namespace {

using P = SysPlatform;
using Queue = kaos::virtio::Queue<P>;
using kaos::virtio::Run;

constexpr uint32_t kDisk = 2, kSector = 512, kSlots = 64, kIdBytes = 20;
constexpr uint32_t kPieces = 128; // pages of one transfer: 512 KiB, if none are neighbours

enum Feature : uint64_t {
	kSizeMax = 1U << 1,
	kSegMax = 1U << 2,
	kReadOnly = 1U << 5,
	kBlockSize = 1U << 6,
	kFlush = 1U << 9,
	kTopology = 1U << 10,
	kDiscard = 1U << 13,
	kWriteZeroes = 1U << 14,
};
enum Type : uint32_t {
	kIn = 0,
	kOut = 1,
	kTypeFlush = 4,
	kGetId = 8,
	kTypeDiscard = 11,
	kTypeZeroes = 13
};
enum Config : uint32_t { // offsets
	kCapacity = 0,
	kConfigSizeMax = 8,
	kConfigSegMax = 12,
	kConfigBlockSize = 20,
	kPhysicalExponent = 24,
	kDiscardSectors = 36,
	kDiscardAlignment = 44,
	kZeroesSectors = 48,
};

struct Header {
	uint32_t type, reserved;
	uint64_t sector;
};
struct Extent { // of DISCARD and WRITE_ZEROES
	uint64_t sector;
	uint32_t count, flags;
};

class VirtioBlock final : public BlockDevice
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
		return t_.device_id() == kDisk ? t_.reset() : Status::NotFound;
	}
	Status attach(Device<P>& d);
	void detach(Device<P>&) {}
	static uint8_t access(uint64_t tag) { return BlockServer::access(tag); }
	void serve(kaos::service::Ask& ask, Client& c) { server_.serve(ask, c); }
	void closed(Client& c) { server_.closed(c); }
	void badge_gone(uint64_t badge) { server_.badge_gone(badge); }
	BlockServer& generic() { return server_; }

	BlockInfo info() override { return info_; }
	bool room() override { return used_ < kSlots && q_.room() >= pieces_ + 2; }
	Status start(const BlockWork& w, const Loan<P>* data) override;
	void kick() override
	{
		if (offered_ && q_.kick()) {
			t_.notify(0);
		}
		offered_ = false;
	}
	Status restart() override;

  private:
	Status set_up();
	Status geometry();
	Status serial();
	void fired();
	uint32_t slot() const
	{
		uint32_t i = 0;
		while (i + 1 < kSlots && busy_[i]) {
			i++;
		}
		return i;
	}

	Device<P>* d_ = nullptr;
	Mmio<P, 0x200> r_;
	kaos::virtio::Transport<P> t_;
	Queue q_;
	DmaRegion ring_;
	Shared<P, Header> headers_;
	Shared<P, Extent> extents_;
	Shared<P, uint8_t> status_;
	Shared<P, uint8_t> id_;
	uint64_t features_ = 0;
	uint32_t size_ = 0;         // of the queue
	uint32_t pieces_ = kPieces; // most in one request
	uint32_t piece_ = 0;        // bytes in one
	BlockInfo info_;
	uint32_t token_[kSlots]{}, used_ = 0;
	uint64_t first_[kSlots]{};
	bool busy_[kSlots]{}, offered_ = false;
	char serial_[kIdBytes]{};
	BlockServer server_;
};

Status VirtioBlock::set_up()
{
	const Expected<uint64_t> features = t_.begin(kSizeMax | kSegMax | kReadOnly | kBlockSize |
	                                             kFlush | kTopology | kDiscard | kWriteZeroes);
	if (!features) {
		return features.status;
	}
	features_ = features.value;
	size_ = kaos::virtio::kQueueMax;
	for (const uint32_t most = t_.queue_max(0); size_ > most;) {
		size_ /= 2;
	}
	if (size_ < 8) {
		return Status::Unsupported;
	}
	__builtin_memset(ring_.data, 0, ring_.size); // the device has let go of it
	q_.open(ring_, size_);
	return t_.queue(0, q_);
}

// What the device says of itself is not to be trusted to make sense.
Status VirtioBlock::geometry()
{
	const auto has = [this](Feature f) { return (features_ & f) != 0; };
	BlockInfo i;
	i.block_size = has(kBlockSize) ? t_.config<uint32_t>(kConfigBlockSize) : kSector;
	if (i.block_size < kSector || i.block_size > 4096 || (i.block_size & (i.block_size - 1)) != 0) {
		return Status::Unsupported;
	}
	i.blocks = t_.config<uint64_t>(kCapacity) / (i.block_size / kSector);
	const uint32_t exponent = has(kTopology) ? t_.config<uint8_t>(kPhysicalExponent) : 0;
	i.physical_size = exponent <= 8 ? i.block_size << exponent : i.block_size;
	piece_ = has(kSizeMax) ? t_.config<uint32_t>(kConfigSizeMax) & ~uint32_t{4095} : 1U << 20;
	if (piece_ == 0) {
		return Status::Unsupported;
	}
	const uint32_t segments = has(kSegMax) ? t_.config<uint32_t>(kConfigSegMax) : 1;
	pieces_ = kPieces;
	pieces_ = pieces_ < size_ / 2 ? pieces_ : size_ / 2;
	pieces_ = pieces_ < segments ? pieces_ : segments;
	if (pieces_ == 0) {
		return Status::Unsupported;
	}
	i.transfer_blocks = pieces_ * 4096 / i.block_size;
	i.flags = KAOS_BLOCK_CACHE_KEPT; // a reset leaves what the host has
	i.flags |= has(kFlush) ? uint32_t{KAOS_BLOCK_CACHE} : 0U;
	i.flags |= has(kReadOnly) ? uint32_t{KAOS_BLOCK_READ_ONLY} : 0U;
	const uint32_t transfer = i.transfer_blocks * (i.block_size / kSector);
	if (has(kDiscard) && t_.config<uint32_t>(kDiscardSectors) >= transfer) {
		const uint32_t unit = t_.config<uint32_t>(kDiscardAlignment) / (i.block_size / kSector);
		i.flags |= KAOS_BLOCK_CAN_DISCARD;
		i.discard_blocks = unit != 0 ? unit : 1;
	}
	if (has(kWriteZeroes) && t_.config<uint32_t>(kZeroesSectors) >= transfer) {
		i.flags |= KAOS_BLOCK_ZEROES;
	}
	info_ = i;
	return i.blocks != 0 ? Status::Ok : Status::Unsupported;
}

// Before there are others in the queue.
Status VirtioBlock::serial()
{
	headers_.set(0, &Header::type, uint32_t{kGetId});
	headers_.set(0, &Header::reserved, 0U);
	headers_.set(0, &Header::sector, 0U);
	const Run runs[] = {{headers_.device(), sizeof(Header), false},
	                    {id_.device(), kIdBytes, true},
	                    {status_.device(), 1, true}};
	if (q_.add(runs, 0) != Status::Ok) {
		return Status::Ok;
	}
	if (q_.kick()) {
		t_.notify(0);
	}
	uint32_t token = 0, length = 0;
	const bool came =
	    poll_until<P>([&] { return q_.completed(token, length); }, P::now() + 1'000'000'000);
	for (uint32_t i = 0; came && status_.get(0) == 0 && i < kIdBytes - 1; i++) {
		const auto c = static_cast<char>(id_.get(i));
		if (c <= ' ' || c > '~') {
			break;
		}
		serial_[i] = c;
	}
	return came ? Status::Ok : restart(); // else its answer could come for another
}

Status VirtioBlock::attach(Device<P>& d)
{
	const size_t small = kSlots * (sizeof(Header) + sizeof(Extent) + 1) + kIdBytes;
	const Expected<DmaRegion> ring = d.dma(DmaKind::Shared, Queue::bytes(kaos::virtio::kQueueMax)),
	                          parts = d.dma(DmaKind::Shared, small);
	if (!ring || !parts) {
		return !ring ? ring.status : parts.status;
	}
	ring_ = ring.value;
	size_t at = 0;
	headers_ = {parts.value, at, kSlots};
	at += kSlots * sizeof(Header);
	extents_ = {parts.value, at, kSlots};
	at += kSlots * sizeof(Extent);
	status_ = {parts.value, at, kSlots};
	id_ = {parts.value, at + kSlots, kIdBytes};
	Status s = set_up();
	s = s == Status::Ok ? geometry() : s;
	if (s != Status::Ok) {
		return s;
	}
	t_.start();
	if (s = serial(); s != Status::Ok) {
		return s;
	}
	const Expected<SysLine> line = d.line();
	if (!line) {
		return line.status;
	}
	s = d.loop.on(line.value, [this](uint64_t, bool& cause) {
		cause = t_.interrupt().word != 0;
		fired();
	});
	s = s == Status::Ok ? server_.open(d, *this) : s;
	if (s != Status::Ok) {
		return s;
	}
	uint32_t length = 0;
	while (serial_[length] != 0) {
		length++;
	}
	return d
	    .publish({.device_class = KAOS_DEVICE_BLOCK,
	              .index = 0,
	              .access = (info_.flags & KAOS_BLOCK_READ_ONLY) != 0
	                            ? uint32_t{KAOS_ACCESS_READ} | KAOS_ACCESS_CONTROL
	                            : uint32_t{KAOS_ACCESS_ALL},
	              .leaf = "",
	              .vendor = "virtio",
	              .model = "Disk",
	              .serial = {serial_, length}})
	    .status;
}

Status VirtioBlock::start(const BlockWork& w, const Loan<P>* data)
{
	const uint32_t i = slot();
	const uint64_t sector = w.first * (info_.block_size / kSector);
	const uint32_t type = w.op == KAOS_BLOCK_READ      ? kIn
	                      : w.op == KAOS_BLOCK_WRITE   ? kOut
	                      : w.op == KAOS_BLOCK_FLUSH   ? kTypeFlush
	                      : w.op == KAOS_BLOCK_DISCARD ? kTypeDiscard
	                                                   : kTypeZeroes;
	const bool extent = w.op == KAOS_BLOCK_DISCARD || w.op == KAOS_BLOCK_WRITE_ZEROES;
	headers_.set(i, &Header::type, type);
	headers_.set(i, &Header::reserved, 0U);
	headers_.set(i, &Header::sector, data != nullptr ? sector : 0);
	status_.set(i, uint8_t{0xFF});

	Run runs[kPieces + 2];
	uint32_t n = 0;
	runs[n++] = {headers_.device() + i * sizeof(Header), sizeof(Header), false};
	bool fits = true;
	if (data != nullptr) {
		data->runs([&](uint64_t at, size_t length) {
			while (length != 0 && fits) {
				const size_t some = length < piece_ ? length : size_t{piece_};
				fits = n <= pieces_;
				if (fits) {
					runs[n++] = {at, static_cast<uint32_t>(some), w.op == KAOS_BLOCK_READ};
				}
				at += some;
				length -= some;
			}
		});
	} else if (extent) {
		extents_.set(i, &Extent::sector, sector);
		extents_.set(i, &Extent::count, w.blocks * (info_.block_size / kSector));
		extents_.set(i, &Extent::flags, 0U);
		runs[n++] = {extents_.device() + i * sizeof(Extent), sizeof(Extent), false};
	}
	runs[n++] = {status_.device() + i, 1, true};
	const Status s = fits ? q_.add({runs, n}, i) : Status::BadRequest;
	if (s == Status::Ok) {
		busy_[i] = true;
		token_[i] = w.token;
		first_[i] = w.first;
		used_++;
		offered_ = true;
	}
	return s;
}

void VirtioBlock::fired()
{
	for (uint32_t i = 0, length = 0; q_.completed(i, length);) {
		if (i >= kSlots || !busy_[i]) {
			continue;
		}
		const uint8_t status = status_.get(i); // 0 good, 1 an error, 2 unsupported
		busy_[i] = false;
		used_--;
		server_.done(token_[i],
		             status == 0   ? uint32_t{KAOS_DEV_DONE}
		             : status == 2 ? uint32_t{KAOS_DEV_UNSUPPORTED}
		                           : uint32_t{KAOS_DEV_IO_ERROR},
		             first_[i]);
	}
	server_.pump();
}

Status VirtioBlock::restart()
{
	if (const Status s = t_.reset(); s != Status::Ok) {
		return s;
	}
	for (bool& b : busy_) {
		b = false;
	}
	used_ = 0;
	offered_ = false;
	const Status s = set_up();
	if (s == Status::Ok) {
		t_.start();
	}
	return s;
}

} // namespace

int kaos::service::service_main()
{
	return kaos::driver::run<VirtioBlock>();
}
