// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/driver/network_server.hpp>

namespace kaos::driver {

using ring::there;
using ring::Wait;
using service::Ask;
using service::kcall;

namespace {

constexpr uint64_t kSecond = 1'000'000'000;
constexpr uint64_t kBell = 1, kAgain = 2;     // of signal_
constexpr uint64_t kEnded = 1, kHopeless = 2; // of news_
constexpr uint32_t kRounds = 16, kInRow = 64; // before the loop looks at its other sources
constexpr uint16_t kShortest = 60;            // on the wire, without the checksum
constexpr size_t kPage = 4096;
constexpr uint64_t kMulticast = 1; // in an address's first byte
constexpr uint64_t kEveryone = 0xFFFF'FFFF'FFFF;

// The bytes in their order, the first the lowest.
uint64_t address_at(const void* at)
{
	uint64_t a = 0;
	__builtin_memcpy(&a, at, 6);
	return a;
}

} // namespace

Status NetworkServer::open(Device<P>& d, NetworkDevice& device, const NetLink& link)
{
	d_ = &d;
	device_ = &device;
	info_ = device.info();
	wrong(info_.mtu_max < 68 || info_.mtu_max + 18 > KAOS_NET_BUFFER - KAOS_NET_HEADROOM);
	address_ = address_at(info_.address);
	link_ = link;
	signal_ = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	news_ = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	if (signal_ == 0 || news_ == 0) {
		return Status::NoMemory;
	}
	Status s = thread_.loop.on_signal(signal_, kBell | kAgain, [this](uint64_t) { pump(); });
	if (s == Status::Ok) {
		s = d.loop.on_signal(news_, kEnded | kHopeless, [this](uint64_t bits) {
			if ((bits & kHopeless) != 0) {
				return d_->fail();
			}
			bool over = false;
			thread_.order([this, &over] { over = !open_; });
			if (over) { // else another has begun since
				drop();
			}
		});
	}
	return s == Status::Ok ? thread_.start() : s;
}

uint8_t NetworkServer::access(uint64_t tag)
{
	return tag == KAOS_NET_SESSION ? uint8_t(uint32_t{KAOS_ACCESS_READ} | KAOS_ACCESS_WRITE)
	       : tag == KAOS_NET_FILTER || tag == KAOS_NET_ADDRESS || tag == KAOS_NET_MODERATE
	           ? KAOS_ACCESS_CONTROL
			   : 0;
}

bool NetworkServer::probe(Ask& ask) const
{
	if ((ask.badge >> KAOS_DEVICE_BADGE_KIND_SHIFT & KAOS_DEVICE_BADGE_KIND_MASK) !=
	    KAOS_DEVICE_CLIENT) {
		return false;
	}
	ask.words[0] = KAOS_DEVICE_VERSION;
	ask.words[1] = KAOS_DEVICE_NETWORK;
	ask.words[2] = KAOS_NET_VERSION;
	ask.answer(KAOS_DEV_DONE, 3);
	return true;
}

void NetworkServer::serve(Ask& ask, const Client& c)
{
	switch (ask.tag) {
	case KAOS_NET_SESSION:
		return session(ask, c);
	case KAOS_DEV_INFO: {
		kaos_net_info i = info_;
		thread_.order([this, &i] { __builtin_memcpy(i.address, &address_, sizeof i.address); });
		ask.words[0] = KAOS_DEVICE_NETWORK;
		ask.words[1] = 0;
		ask.words[2] = 0;
		ask.words[3] = 1;
		__builtin_memcpy(&ask.words[4], &i, sizeof i);
		return ask.answer(KAOS_DEV_DONE, 4 + sizeof i / 8);
	}
	case KAOS_NET_LINK: {
		NetLink l;
		uint64_t changes = 0;
		thread_.order([this, &l, &changes] {
			l = link_;
			changes = link_changes_;
		});
		ask.words[0] = (l.up ? uint32_t{KAOS_NET_UP} : 0U) | l.flags;
		ask.words[1] = l.speed;
		ask.words[2] = changes;
		return ask.answer(KAOS_DEV_DONE, 3);
	}
	case KAOS_NET_FILTER:
		return filter(ask);
	case KAOS_NET_ADDRESS: {
		const uint64_t a = ask.words[0];
		if (ask.count != 1 || a == 0 || (a & kMulticast) != 0 || a > kEveryone) {
			return ask.answer(KAOS_DEV_BAD_REQUEST);
		}
		thread_.order([this, a] { address_ = a; });
		return ask.answer(KAOS_DEV_DONE);
	}
	case KAOS_NET_COUNTERS: {
		kaos_net_counters n{};
		thread_.order([this, &n] { n = counters_; });
		__builtin_memcpy(ask.words, &n, sizeof n);
		return ask.answer(KAOS_DEV_DONE, sizeof n / 8);
	}
	default:
		return ask.answer(KAOS_DEV_UNSUPPORTED);
	}
}

void NetworkServer::filter(Ask& ask)
{
	const uint64_t flags = ask.words[0], count = ask.words[1];
	constexpr uint32_t kKnown =
	    uint32_t{KAOS_NET_PROMISCUOUS} | KAOS_NET_ALL_MULTICAST | KAOS_NET_FILTER_MORE;
	if (ask.count < 2 || (flags & ~uint64_t{kKnown}) != 0 || count > KAOS_NET_FILTER_WORDS ||
	    ask.count != 2 + count) {
		return ask.answer(KAOS_DEV_BAD_REQUEST);
	}
	if (!more_) {
		coming_.count = 0;
		coming_.flags = 0;
	}
	coming_.flags |= static_cast<uint32_t>(flags) & ~uint32_t{KAOS_NET_FILTER_MORE};
	for (uint32_t i = 0; i < count; i++) {
		const uint64_t a = ask.words[2 + i];
		if ((a & kMulticast) == 0 || a > kEveryone) {
			more_ = false;
			return ask.answer(KAOS_DEV_BAD_REQUEST);
		}
		if (coming_.count == KAOS_NET_MULTICAST_MAX) {
			coming_.flags |= KAOS_NET_ALL_MULTICAST;
		} else {
			coming_.address[coming_.count++] = a;
		}
	}
	more_ = (flags & KAOS_NET_FILTER_MORE) != 0;
	if (!more_) {
		thread_.order([this] { filter_ = coming_; });
	}
	ask.words[0] = coming_.flags;
	ask.answer(KAOS_DEV_DONE, 1);
}

// ---- The session --------------------------------------------------------------------------------

void NetworkServer::session(Ask& ask, const Client& c)
{
	const uint64_t slots = ask.words[1], offloads = ask.words[3];
	uint64_t buffers = ask.words[2] & ~uint64_t{1};
	if (ask.count != 8 || ask.caps != 3 || slots < KAOS_NET_SLOTS_MIN ||
	    slots > KAOS_NET_SLOTS_MAX || (slots & (slots - 1)) != 0 ||
	    buffers < KAOS_NET_BUFFERS_MIN || ask.words[4] != 0) {
		return ask.answer(KAOS_DEV_BAD_REQUEST);
	}
	if (ask.words[0] != KAOS_NET_VERSION) {
		return ask.answer(KAOS_DEV_UNSUPPORTED);
	}
	if (s_.badge != 0) {
		return ask.answer(KAOS_DEV_BUSY);
	}
	buffers = buffers < KAOS_NET_BUFFERS_MAX ? buffers : uint64_t{KAOS_NET_BUFFERS_MAX};
	const uint64_t frames = kaos_net_frames_bytes(slots), done = kaos_net_done_bytes(slots),
	               size = kaos_net_region_bytes(slots);
	if (!s_.theirs.take(ask.got[0], size, KAOS_PROT_READ)) {
		return ask.answer(KAOS_DEV_BAD_REQUEST);
	}
	s_.badge = c.badge;
	s_.slots = static_cast<uint32_t>(slots);
	s_.buffers = static_cast<uint32_t>(buffers);
	s_.offloads = static_cast<uint32_t>(offloads) & info_.offloads;
	const Expected<DmaRegion> made = d_->dma(DmaKind::Buffer, buffers * KAOS_NET_BUFFER);
	s_.memory = made.value;
	const kaos_sysret bell = kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, signal_, kBell);
	s_.bell = bell.r1;
	kaos_handle_t ringer = bell.r2, view = 0, data = 0;
	const bool good =
	    made && bell.status == KAOS_OK && s_.mine.make(size) &&
	    Out::format(s_.mine.at, frames, sizeof(kaos_net_frame), slots, KAOS_NET_FRAMES) &&
	    Out::format(s_.mine.at + frames, done, sizeof(kaos_net_done), slots, KAOS_NET_DONE) &&
	    In::format(s_.mine.at + frames + done, kPage) &&
	    In::format(s_.mine.at + frames + done + kPage, kPage) && s_.mine.seal() &&
	    kcall(KAOS_SYS_MEM, KAOS_MEM_OP_SEAL, s_.memory.memory).status == KAOS_OK;
	if (good) {
		view = service::copy_for(s_.mine.memory, false);
		data = service::copy_for(s_.memory.memory, true);
		const std::byte* const theirs = s_.theirs.at;
		s_.send = In::attach(s_.mine.at + frames + done, kPage, theirs, frames,
		                     sizeof(kaos_net_frame), KAOS_NET_FRAMES);
		s_.free = In::attach(s_.mine.at + frames + done + kPage, kPage, theirs + frames, done,
		                     sizeof(kaos_net_done), KAOS_NET_DONE);
		s_.sent = Out::attach(s_.mine.at + frames, done, theirs + frames + done, kPage,
		                      sizeof(kaos_net_done), KAOS_NET_DONE);
		s_.received = Out::attach(s_.mine.at, frames, theirs + frames + done + kPage, kPage,
		                          sizeof(kaos_net_frame), KAOS_NET_FRAMES);
	}
	const bool rings = s_.send && s_.free && s_.sent && s_.received &&
	                   s_.send->slot_count() == slots && s_.free->slot_count() == slots;
	if (view == 0 || data == 0 || !rings) {
		service::close(ringer);
		service::close(view);
		service::close(data);
		drop();
		return ask.answer(good && view != 0 && data != 0 ? KAOS_DEV_BAD_REQUEST
		                                                 : KAOS_DEV_NO_MEMORY);
	}
	s_.pool = Buffer<P>(s_.memory);
	s_.frames = std::exchange(ask.got[1], 0);
	s_.link = std::exchange(ask.got[2], 0);
	more_ = false;
	ask.words[0] = slots;
	ask.words[1] = buffers;
	ask.words[2] = s_.offloads;
	ask.words[3] = size;
	ask.give(KAOS_DEV_DONE, view, 4);
	ask.also(ringer);
	ask.also(data);
	thread_.order([this] {
		core_.open(s_.buffers);
		filter_.flags = filter_.count = 0;
		open_ = true;
		pump(); // sets the thresholds
	});
}

void NetworkServer::closed(const Client& c)
{
	if (s_.badge == c.badge) {
		thread_.order([this] { let_go(); });
		drop();
	}
}

void NetworkServer::drop()
{
	if (s_.badge == 0) {
		return;
	}
	s_.send.reset();
	s_.free.reset();
	s_.sent.reset();
	s_.received.reset();
	s_.mine.drop();
	s_.theirs.drop();
	service::close(s_.bell);
	service::close(s_.frames);
	service::close(s_.link);
	s_.pool = {};
	if (s_.memory.size != 0) {
		P::drop(s_.memory);
	}
	s_.badge = 0;
}

// ---- The line thread ----------------------------------------------------------------------------

// The device gives everything back before the pool goes.
void NetworkServer::let_go()
{
	if (!open_) {
		return;
	}
	open_ = false;
	const bool stopped = device_->restart() == Status::Ok;
	for (Held& h : held_) {
		if (h.is != Held::Free) {
			(void)std::move(h.loan).take();
			h.is = Held::Free;
		}
	}
	sends_ = fills_ = sent_filled_ = received_filled_ = 0;
	ring_ = false;
	if (!stopped) {
		(void)kcall(KAOS_SYS_SIGNAL_RAISE, news_, kHopeless);
	}
}

uint32_t NetworkServer::token()
{
	while (held_[next_token_].is != Held::Free) { // sends_ + fills_ < kNetHeld
		next_token_ = (next_token_ + 1) % kNetHeld;
	}
	return next_token_;
}

void NetworkServer::back(uint32_t buffer, uint32_t status)
{
	const kaos_net_done done{.buffer = buffer, .status = status};
	core_.give(buffer);
	there(s_.sent).put(sent_filled_++, &done);
}

// A slot is taken only if there will be a place for what becomes of it.
bool NetworkServer::take_sends()
{
	const uint64_t ready = there(s_.send).ready(), room = there(s_.sent).space();
	uint64_t took = 0;
	bool good = true;
	while (good && took < ready && uint64_t{sends_} + sent_filled_ < room &&
	       device_->send_room() != 0 && sends_ + fills_ < kNetHeld) {
		kaos_net_frame f{};
		there(s_.send).get(took++, &f); // once
		if (!core_.take(f.buffer)) {
			good = false;
			break;
		}
		if (const uint32_t status = NetCore::check(f, s_.offloads, info_.mtu_max);
		    status != KAOS_DEV_DONE) {
			back(f.buffer, status);
			continue;
		}
		if (!link_.up) { // it would be old when the link is up again
			back(f.buffer, KAOS_DEV_DONE);
			continue;
		}
		const size_t start = size_t{f.buffer} * KAOS_NET_BUFFER;
		uint32_t offset = f.offset;
		const uint16_t length = f.length < kShortest ? kShortest : f.length;
		if (f.length < kShortest) {
			std::byte* const b = s_.pool.bytes(start, KAOS_NET_BUFFER).data();
			if (offset + kShortest > KAOS_NET_BUFFER) {
				__builtin_memmove(b, b + offset, f.length);
				offset = 0;
			}
			__builtin_memset(b + offset + f.length, 0, size_t{kShortest} - f.length);
		}
		const uint32_t t = token();
		Held& h = held_[t];
		h.loan = s_.pool.lend(start, KAOS_NET_BUFFER, Handover::DeviceReads);
		h.buffer = f.buffer;
		const Status s = h.loan.status() != Status::Ok
		                     ? h.loan.status()
		                     : device_->send({.token = t,
		                                      .address = h.loan.device() + offset,
		                                      .length = length,
		                                      .checksum = (f.flags & KAOS_NET_CHECKSUM) != 0,
		                                      .start = f.checksum_start,
		                                      .offset = f.checksum_offset});
		if (s != Status::Ok) {
			(void)std::move(h.loan).take();
			counters_.errors_out++;
			back(f.buffer, KAOS_DEV_IO_ERROR);
			continue;
		}
		progress_ = sends_ == 0 ? P::now() : progress_;
		h.is = Held::Sends;
		sends_++;
		counters_.frames_out++;
		counters_.bytes_out += length;
	}
	if (took != 0) {
		ring_ = there(s_.send).release(took) || ring_;
	}
	return good;
}

// The buffer of the token goes to the device, to be filled.
bool NetworkServer::lend(uint32_t t)
{
	Held& h = held_[t];
	h.loan =
	    s_.pool.lend(size_t{h.buffer} * KAOS_NET_BUFFER, KAOS_NET_BUFFER, Handover::DeviceWrites);
	const Status s = h.loan.status() == Status::Ok
	                     ? device_->fill({.token = t,
	                                      .address = h.loan.device() + KAOS_NET_HEADROOM,
	                                      .length = uint16_t{KAOS_NET_BUFFER - KAOS_NET_HEADROOM}})
	                     : h.loan.status();
	if (s != Status::Ok) {
		(void)std::move(h.loan).take();
		return false;
	}
	h.is = Held::Fills;
	fills_++;
	return true;
}

bool NetworkServer::take_free()
{
	const uint64_t ready = there(s_.free).ready(), room = there(s_.received).space();
	uint64_t took = 0;
	bool good = true;
	while (good && took < ready && uint64_t{fills_} + received_filled_ < room &&
	       device_->fill_room() != 0 && sends_ + fills_ < kNetHeld) {
		kaos_net_done f{};
		there(s_.free).get(took++, &f);
		good = core_.take(f.buffer);
		if (good) {
			const uint32_t t = token();
			held_[t].buffer = f.buffer;
			good = lend(t); // no driver refuses what it has room for
		}
	}
	if (took != 0) {
		ring_ = there(s_.free).release(took) || ring_;
	}
	return good;
}

void NetworkServer::sent(uint32_t t, bool good)
{
	if (t >= kNetHeld || held_[t].is != Held::Sends) {
		return;
	}
	Held& h = held_[t];
	(void)std::move(h.loan).take();
	h.is = Held::Free;
	sends_--;
	progress_ = P::now();
	counters_.errors_out += good ? 0 : 1;
	back(h.buffer, good ? KAOS_DEV_DONE : KAOS_DEV_IO_ERROR);
}

bool NetworkServer::wanted(std::span<const std::byte> frame) const
{
	const uint64_t to = address_at(frame.data());
	if (to == address_ || to == kEveryone || (filter_.flags & KAOS_NET_PROMISCUOUS) != 0) {
		return true;
	}
	if ((to & kMulticast) == 0) {
		return false;
	}
	for (uint32_t i = 0; i < filter_.count; i++) {
		if (filter_.address[i] == to) {
			return true;
		}
	}
	return (filter_.flags & KAOS_NET_ALL_MULTICAST) != 0;
}

void NetworkServer::received(uint32_t t, uint32_t length, bool good, uint16_t flags)
{
	if (t >= kNetHeld || held_[t].is != Held::Fills) {
		return;
	}
	Held& h = held_[t];
	const std::span<const std::byte> bytes = std::move(h.loan).take().subspan(KAOS_NET_HEADROOM);
	h.is = Held::Free;
	fills_--;
	const bool right = good && length >= KAOS_NET_FRAME_MIN && length <= info_.mtu_max + 18U;
	if (!right || !wanted(bytes)) {
		(right ? counters_.filtered : counters_.errors_in)++;
		if (lend(t)) { // it has room: this one just left
			return;
		}
		length = 0; // the client has its buffer back all the same
	}
	const kaos_net_frame f{.buffer = h.buffer,
	                       .offset = KAOS_NET_HEADROOM,
	                       .length = static_cast<uint16_t>(length),
	                       .flags = (s_.offloads & KAOS_NET_CHECKSUM_IN) != 0 ? flags : uint16_t{0},
	                       .checksum_start = 0,
	                       .checksum_offset = 0,
	                       .segment = 0,
	                       .header = 0,
	                       .vlan = 0,
	                       .hash = 0,
	                       .time_ns = 0};
	counters_.frames_in += length != 0 ? 1 : 0;
	counters_.bytes_in += length;
	core_.give(h.buffer);
	there(s_.received).put(received_filled_++, &f);
}

void NetworkServer::publish()
{
	bool tell = false;
	if (sent_filled_ != 0) {
		tell = there(s_.sent).publish(sent_filled_);
		sent_filled_ = 0;
	}
	if (received_filled_ != 0) {
		tell = there(s_.received).publish(received_filled_) || tell;
		received_filled_ = 0;
	}
	if (tell || ring_) {
		(void)kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, s_.frames);
		ring_ = false;
	}
}

// Says when to ring for each way. False: there is more to do already. Where the device is what
// there is no room in, its next interrupt is what counts.
bool NetworkServer::sleep()
{
	bool quiet = true;
	if (device_->send_room() != 0 && sends_ < s_.slots) {
		quiet = (there(s_.sent).space() <= sends_ ? there(s_.sent).prepare_wait(sends_ + 1)
		                                          : there(s_.send).prepare_wait(1)) == Wait::sleep;
	}
#ifndef KAOS_NET_FLAW_DRY
	if (device_->fill_room() != 0 && fills_ < s_.slots) {
		quiet = (there(s_.received).space() <= fills_
		             ? there(s_.received).prepare_wait(fills_ + 1)
		             : there(s_.free).prepare_wait(1)) == Wait::sleep &&
		        quiet;
	}
#endif
	return quiet;
}

void NetworkServer::pump()
{
	bool more = true;
	for (uint32_t round = 0; more && round < kRounds; round++) {
		more = device_->poll(kInRow);
		if (!open_) {
			break;
		}
		bool good = take_sends();
		good = take_free() && good;
		device_->kick();
		publish();
		if (!good || there(s_.send).broken() || there(s_.free).broken() ||
		    there(s_.sent).broken() || there(s_.received).broken()) {
			let_go(); // for good; the client may open another
			(void)kcall(KAOS_SYS_SIGNAL_RAISE, news_, kEnded);
			more = false;
			break;
		}
		more = !sleep() || more;
	}
	if (more) {
		(void)kcall(KAOS_SYS_SIGNAL_RAISE, signal_, kAgain);
	}
	if (!watching_ && sends_ != 0) {
		watching_ = thread_.loop.at(P::now() + kSecond, [this] { look(); });
	}
}

void NetworkServer::link(const NetLink& l)
{
	if (l.up == link_.up && l.flags == link_.flags && l.speed == link_.speed) {
		return;
	}
	link_ = l;
	link_changes_++;
	if (open_) {
		(void)kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, s_.link);
	}
}

// ---- A device that stops (§6) -------------------------------------------------------------------

void NetworkServer::look()
{
	watching_ = false;
	if (sends_ != 0 && P::now() - progress_ >= kDeviceTime) {
		restart();
	}
	pump(); // and it is watched on
}

// What it was to send comes back; what it was to fill, it gets again.
void NetworkServer::restart()
{
	d_->log(3, "the device does not send: reset");
	counters_.resets++;
	if (device_->restart() != Status::Ok) {
		let_go();
		(void)kcall(KAOS_SYS_SIGNAL_RAISE, news_, uint64_t{kEnded} | kHopeless);
		return;
	}
	for (uint32_t t = 0; t < kNetHeld; t++) {
		if (held_[t].is == Held::Sends) {
			sent(t, false);
		} else if (held_[t].is == Held::Fills) {
			(void)std::move(held_[t].loan).take();
			held_[t].is = Held::Free;
			fills_--;
			wrong(!lend(t));
		}
	}
}

} // namespace kaos::driver
