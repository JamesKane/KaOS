// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/driver/block_server.hpp>

namespace kaos::driver {

using ring::Wait;
using service::Ask;
using service::kcall;

namespace {

constexpr uint64_t kSecond = 1'000'000'000, kAgain = uint64_t{1} << kBlockSessions;
constexpr uint32_t kRounds = 16; // of the rings, before the loop looks at its other sources
constexpr size_t kPage = 4096;

void refuse(Ask& ask, uint32_t tag)
{
	ask.answer(tag);
}

} // namespace

Status BlockServer::open(Device<P>& d, BlockDevice& device)
{
	d_ = &d;
	device_ = &device;
	const BlockInfo i = device.info();
	wrong(i.block_size < 512 || i.block_size > 4096 || i.transfer_blocks == 0 ||
	      uint64_t{i.transfer_blocks} * i.block_size > KAOS_BLOCK_TRANSFER_MAX);
	core_.device(i);
	generic_.add(0, *this);
	signal_ = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	const Expected<DmaRegion> pool = d.dma(DmaKind::Buffer, kRegionSize);
	if (signal_ == 0 || !pool) {
		return signal_ == 0 ? Status::NoMemory : pool.status;
	}
	Session& s = sessions_[kGeneric];
	s.open = true;
	s.memory = pool.value;
	s.pool = Buffer<P>(pool.value);
	core_.open(kGeneric, {.first = 0, .count = i.blocks, .access = KAOS_ACCESS_ALL}, 1,
	           kRegionSize);
	return d.loop.on_signal(signal_, kAgain * 2 - 1, [this](uint64_t) { pump(); });
}

uint8_t BlockServer::access(uint64_t tag)
{
	return tag == KAOS_BLOCK_SESSION ? KAOS_ACCESS_READ
	       : tag == KAOS_BLOCK_RANGE ? KAOS_ACCESS_CONTROL
	                                 : GenericServer::access(tag);
}

void BlockServer::serve(Ask& ask, const Client& c)
{
	switch (ask.tag) {
	case KAOS_BLOCK_SESSION:
		return session(ask, c);
	case KAOS_BLOCK_RANGE:
		return range(ask, c);
	case KAOS_DEV_INFO:
		return info_of(ask, c);
	default:
		Client copy = c;
		(void)generic_.serve(ask, copy);
	}
}

// ---- Ranges and what is told of them ----

bool BlockServer::range_of(const Client& c, BlockRange& out) const
{
	if (!Clients::own(c.badge)) {
		out = {.first = 0, .count = core_.info().blocks, .access = c.access};
		return true;
	}
	for (const Range& r : ranges_) {
		if (r.badge == c.badge) {
			out = r.range;
			return true;
		}
	}
	return false;
}

void BlockServer::range(Ask& ask, const Client& c)
{
	const uint64_t first = ask.words[0], count = ask.words[1], access = ask.words[2];
	BlockRange from;
	if (ask.count != 3 || ask.caps != 0 || !range_of(c, from) || count == 0 || first > from.count ||
	    count > from.count - first || access == 0) {
		return refuse(ask, KAOS_DEV_BAD_REQUEST);
	}
	if ((access & ~uint64_t{from.access}) != 0) {
		return refuse(ask, KAOS_DEV_NOT_ALLOWED);
	}
	for (Range& r : ranges_) {
		if (r.badge != 0) {
			continue;
		}
		const uint64_t badge = d_->clients.next_own() | KAOS_DEVICE_BADGE_OWN |
		                       access << KAOS_DEVICE_BADGE_ACCESS_SHIFT |
		                       uint64_t{c.index} << KAOS_DEVICE_BADGE_INDEX_SHIFT;
		const kaos_sysret m = kcall(KAOS_SYS_BADGE_MINT, d_->endpoint, badge);
		if (m.status != KAOS_OK) {
			return refuse(ask, KAOS_DEV_LIMIT);
		}
#ifdef KAOS_BLOCK_FLAW_RANGE
		const uint64_t start = first;
#else
		const uint64_t start = from.first + first;
#endif
		r = {.badge = badge,
		     .range = {.first = start, .count = count, .access = static_cast<uint8_t>(access)}};
		return ask.give(KAOS_DEV_DONE, m.r1, 0); // if it does not arrive, BADGE_GONE comes
	}
	refuse(ask, KAOS_DEV_LIMIT);
}

void BlockServer::badge_gone(uint64_t badge)
{
	for (Range& r : ranges_) {
		if (r.badge == badge) {
			r = {};
		}
	}
}

void BlockServer::info_of(Ask& ask, const Client& c)
{
	BlockRange r;
	if (!range_of(c, r)) {
		return refuse(ask, KAOS_DEV_GONE);
	}
	const BlockInfo& i = core_.info();
	const kaos_block_info out{.blocks = r.count,
	                          .block_size = i.block_size,
	                          .physical_size = i.physical_size,
	                          .atomic_blocks = i.atomic_blocks,
	                          .transfer_blocks = i.transfer_blocks,
	                          .flags = i.flags,
	                          .discard_blocks = i.discard_blocks,
	                          .cut_first =
	                              static_cast<uint32_t>(r.first % (i.physical_size / i.block_size)),
	                          .start_number = d_->header().start_number,
	                          .reserved = {},
	                          .device_blocks = i.blocks};
	ask.words[0] = KAOS_DEVICE_BLOCK;
	ask.words[1] = 0;
	ask.words[2] = r.count * i.block_size;
	ask.words[3] = i.block_size;
	__builtin_memcpy(&ask.words[4], &out, sizeof out);
	ask.answer(KAOS_DEV_DONE, 4 + sizeof out / 8);
}

// ---- Sessions ----

void BlockServer::session(Ask& ask, const Client& c)
{
	const uint64_t depth = ask.words[1];
	uint64_t pool = ask.words[2] & ~uint64_t{kPage - 1};
	BlockRange r;
	if (ask.count != 5 || ask.caps != 2 || depth == 0 || depth > KAOS_BLOCK_DEPTH_MAX ||
	    (depth & (depth - 1)) != 0 || pool < KAOS_BLOCK_POOL_MIN) {
		return refuse(ask, KAOS_DEV_BAD_REQUEST);
	}
	if (ask.words[0] != KAOS_BLOCK_VERSION) {
		return refuse(ask, KAOS_DEV_UNSUPPORTED);
	}
	if (!range_of(c, r)) {
		return refuse(ask, KAOS_DEV_GONE);
	}
	uint32_t n = kGeneric;
	for (uint32_t i = 0; i < kGeneric; i++) {
		if (sessions_[i].open && sessions_[i].badge == c.badge) {
			return refuse(ask, KAOS_DEV_EXISTS);
		}
		n = !sessions_[i].open && !sessions_[i].held && n == kGeneric ? i : n;
	}
	const uint64_t left = kPoolsMax - pools_;
	pool = pool < KAOS_BLOCK_POOL_MAX ? pool : uint64_t{KAOS_BLOCK_POOL_MAX};
	pool = pool < left ? pool : left;
	if (n == kGeneric || pool < KAOS_BLOCK_POOL_MIN) {
		return refuse(ask, KAOS_DEV_LIMIT);
	}
	Session& s = sessions_[n];
	const uint64_t requests = kaos_block_requests_bytes(depth),
	               completions = kaos_block_completions_bytes(depth);
	if (!s.theirs.take(ask.got[0], requests + kPage, KAOS_PROT_READ)) {
		return refuse(ask, KAOS_DEV_BAD_REQUEST);
	}
	const Expected<DmaRegion> made = d_->dma(DmaKind::Buffer, pool);
	s.memory = made.value;
	pools_ += s.memory.size;
	s.held = true; // so that end() gives back what there is
	const kaos_sysret bell =
	    kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, signal_, uint64_t{1} << n);
	s.bell = bell.r1;
	kaos_handle_t ringer = bell.r2, view = 0, data = 0;
	bool good = made && bell.status == KAOS_OK && s.mine.make(completions + kPage) &&
	            Out::format(s.mine.at, completions, sizeof(kaos_block_completion), depth,
	                        KAOS_BLOCK_COMPLETIONS) &&
	            In::format(s.mine.at + completions, kPage) && s.mine.seal() &&
	            kcall(KAOS_SYS_MEM, KAOS_MEM_OP_SEAL, s.memory.memory).status == KAOS_OK;
	if (good) {
		view = service::copy_for(s.mine.memory, false);
		data = service::copy_for(s.memory.memory, true);
		good = view != 0 && data != 0;
	}
	if (good) {
		s.out = Out::attach(s.mine.at, completions, s.theirs.at + requests, kPage,
		                    sizeof(kaos_block_completion), KAOS_BLOCK_COMPLETIONS);
		s.in = In::attach(s.mine.at + completions, kPage, s.theirs.at, requests,
		                  sizeof(kaos_block_request), KAOS_BLOCK_REQUESTS);
	}
	const bool rings = s.in && s.out && s.in->slot_count() == depth;
	if (!good || !rings) {
		service::close(ringer);
		service::close(view);
		service::close(data);
		end(n);
		return refuse(ask, good ? KAOS_DEV_BAD_REQUEST : KAOS_DEV_NO_MEMORY);
	}
	s.pool = Buffer<P>(s.memory);
	s.ringer = ask.got[1];
	ask.got[1] = 0;
	s.badge = c.badge;
	s.depth = static_cast<uint32_t>(depth);
	s.filled = 0;
	s.ring = false;
	s.open = true;
	core_.open(n, r, s.depth, pool);
	ask.words[0] = depth;
	ask.words[1] = pool;
	ask.words[2] = completions + kPage;
	ask.give(KAOS_DEV_DONE, view, 3);
	ask.also(ringer);
	ask.also(data);
	pump(); // sets the thresholds
}

// Its open requests run to their end in the device, and only then is the pool given back.
void BlockServer::end(uint32_t n)
{
	Session& s = sessions_[n];
	if (s.open) {
		core_.close(n);
	}
	s.open = false;
	s.held = true;
	s.badge = 0;
	s.in.reset();
	s.out.reset();
	s.mine.drop();
	s.theirs.drop();
	service::close(s.bell);
	service::close(s.ringer);
	release(n);
}
void BlockServer::release(uint32_t n)
{
	Session& s = sessions_[n];
	if (s.open || !s.held || !core_.idle(n)) {
		return;
	}
	if (s.memory.size != 0) {
		pools_ -= s.memory.size;
		s.pool = {};
		P::drop(s.memory);
	}
	s.held = false;
}

void BlockServer::closed(const Client& c)
{
	for (uint32_t n = 0; n < kGeneric; n++) {
		if (sessions_[n].open && sessions_[n].badge == c.badge) {
			end(n);
		}
	}
	generic_.closed(c);
	pump();
}

// ---- The rings ----

void BlockServer::complete(uint32_t n, const kaos_block_completion& c)
{
	if (n != kGeneric) {
		Session& s = sessions_[n];
#ifdef KAOS_BLOCK_TEST_LIES // what a client has to stand
		kaos_block_completion lie = c;
		lie.tag ^= 1;
		ring::there(s.out).put(s.filled++, &lie);
#else
		ring::there(s.out).put(s.filled++, &c); // there is room: take() has seen to it
#endif
		return;
	}
	result_ = c.status;
	ready_at_ = P::now();
	state_ = asker_ != 0 ? Generic::Ready : Generic::Idle;
	generic_.readable(0);
	generic_.writable(0);
}

// A request is taken only if its completion will have a place: a client that does not read stops
// itself alone.
void BlockServer::take(uint32_t n)
{
	Session& s = sessions_[n];
	const uint64_t room = ring::there(s.out).space(), ready = ring::there(s.in).ready();
	uint64_t took = 0;
	while (took < ready && uint64_t{core_.open_jobs(n)} + s.filled < room) {
		kaos_block_request r{};
		ring::there(s.in).get(took++, &r); // once
		uint32_t status = 0;
		if (!core_.submit(n, r, status)) {
			complete(n,
			         {.tag = r.tag, .status = status, .reserved = 0, .block = 0, .reserved1 = 0});
		}
	}
	if (took != 0) {
		s.ring = ring::there(s.in).release(took) || s.ring;
	}
}

// Publishes, and says when to ring. False: there is more to do already.
bool BlockServer::sleep(uint32_t n)
{
	Session& s = sessions_[n];
	if (s.filled != 0) {
		s.ring = ring::there(s.out).publish(s.filled) || s.ring;
		s.filled = 0;
	}
	if (s.ring) {
		(void)kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, s.ringer);
		s.ring = false;
	}
	const uint32_t open = core_.open_jobs(n);
	if (open == s.depth) {
		return true; // the device's next answer is what counts
	}
	const uint64_t room = ring::there(s.out).space();
	return (open < room ? ring::there(s.in).prepare_wait(1)
	                    : ring::there(s.out).prepare_wait(open + 1)) == Wait::sleep;
}

void BlockServer::pump()
{
	bool more = true;
	for (uint32_t round = 0; more && round < kRounds; round++) {
		more = false;
		for (uint32_t n = 0; n < kGeneric; n++) {
			Session& s = sessions_[n];
			if (s.open) {
				take(n);
			}
			if (s.open && (ring::there(s.in).broken() || ring::there(s.out).broken())) {
				end(n); // for good; the badge may open another
			}
		}
		for (BlockWork w; device_->room() && core_.next(w);) {
			start(w);
		}
		device_->kick();
		for (uint32_t n = 0; n < kGeneric; n++) {
			more = (sessions_[n].open && !sleep(n)) || more;
		}
	}
	if (more) {
		(void)kcall(KAOS_SYS_SIGNAL_RAISE, signal_, kAgain);
	}
	watch();
}

// ---- The device ----

void BlockServer::start(const BlockWork& w)
{
	since_[w.token] = P::now();
	with_device_++;
	Status s = Status::Ok;
	const Loan<P>* data = nullptr;
	if (w.op == KAOS_BLOCK_READ || w.op == KAOS_BLOCK_WRITE) {
		Loan<P>& l = loans_[w.token];
		l = sessions_[w.session].pool.lend(w.offset, size_t{w.blocks} * core_.info().block_size,
		                                   w.op == KAOS_BLOCK_READ ? Handover::DeviceWrites
		                                                           : Handover::DeviceReads);
		s = l.status();
		data = &l;
	}
	s = s == Status::Ok ? device_->start(w, data) : s;
	if (s != Status::Ok) {
		over(w.token, KAOS_DEV_IO_ERROR, w.first, BlockCore::From::Server);
	}
}

void BlockServer::over(uint32_t token, uint32_t status, uint64_t block, BlockCore::From from)
{
	wrong(token > BlockCore::kFlushToken || since_[token] == 0);
	since_[token] = 0;
	with_device_--;
	if (token != BlockCore::kFlushToken && loans_[token].size() != 0) {
		(void)std::move(loans_[token]).take();
		if (loans_[token].status() != Status::Ok) {
			status = KAOS_DEV_IO_ERROR;
			from = from == BlockCore::From::Device ? BlockCore::From::Server : from;
		}
		loans_[token] = {};
	}
	core_.finish(
	    token, status, block,
	    [this](uint32_t n, const kaos_block_completion& c) { complete(n, c); }, from);
	if (token != BlockCore::kFlushToken) {
		release(token / KAOS_BLOCK_DEPTH_MAX);
	} else {
		for (uint32_t n = 0; n < kGeneric; n++) {
			release(n);
		}
	}
}

void BlockServer::watch()
{
	if (!watching_ && (with_device_ != 0 || state_ == Generic::Ready)) {
		watching_ = d_->loop.at(P::now() + kSecond, [this] { look(); });
	}
}
void BlockServer::look()
{
	watching_ = false;
	const uint64_t now = P::now();
	bool late = false;
	for (const uint64_t t : since_) {
		late = late || (t != 0 && now - t >= kDeviceTime);
	}
	if (late) {
		reset();
	}
	if (state_ == Generic::Ready && now - ready_at_ >= kSecond) {
		state_ = Generic::Idle; // it does not come back for it, and others wait
		generic_.readable(0);
		generic_.writable(0);
	}
	if (!d_->failed) {
		pump();
	}
}

// It does not answer (§4.6). The first time in a minute all is given to it once more, the second
// time what it had ends with IO_ERROR, and the third time it is the next driver's.
void BlockServer::reset()
{
	const uint64_t now = P::now();
	const auto recent = [now](uint64_t t) { return t != 0 && now - t < kMinute; };
	d_->log(3, "the disk does not answer: reset");
	if ((recent(resets_[0]) && recent(resets_[1])) || device_->restart() != Status::Ok) {
		return d_->fail();
	}
	const bool second = recent(resets_[1]);
	resets_[0] = resets_[1];
	resets_[1] = now;
	for (uint32_t t = 0; t <= BlockCore::kFlushToken; t++) {
		if (since_[t] == 0) {
			continue;
		}
		if (second) {
			over(t, KAOS_DEV_IO_ERROR, 0, BlockCore::From::Last);
			continue;
		}
		since_[t] = 0;
		with_device_--;
		if (t != BlockCore::kFlushToken && loans_[t].size() != 0) {
			(void)std::move(loans_[t]).take();
			loans_[t] = {};
		}
		core_.again(t);
		if (t != BlockCore::kFlushToken) {
			release(t / KAOS_BLOCK_DEPTH_MAX);
		}
	}
}

// ---- READ, WRITE and CONTROL ----

Info BlockServer::info()
{
	const BlockInfo& i = core_.info();
	return {
	    .device_class = KAOS_DEVICE_BLOCK, .size = i.blocks * i.block_size, .unit = i.block_size};
}
uint8_t BlockServer::access(uint32_t op)
{
	return op == KAOS_BLOCK_OP_FLUSH ? KAOS_ACCESS_WRITE : KAOS_ACCESS_CONTROL;
}

Expected<uint32_t> BlockServer::ask(const Client& c, uint16_t op, uint64_t offset, uint32_t length,
                                    const std::byte* from)
{
	const uint32_t unit = core_.info().block_size;
	BlockRange r;
	if (!range_of(c, r)) {
		return {Status::Gone, 0};
	}
	if (op != KAOS_BLOCK_FLUSH) {
		const uint64_t end = r.count * unit, most = uint64_t{core_.info().transfer_blocks} * unit;
		if (offset >= end || length == 0) {
			return {Status::Ok, 0};
		}
		const uint64_t there = end - offset < most ? end - offset : most;
		length = length < there ? length : static_cast<uint32_t>(there);
		offset += r.first * unit;
	}
	const auto mine = [&] {
		return state_ == Generic::Ready && asker_ == c.badge && asked_op_ == op &&
		       asked_offset_ == offset && asked_length_ == length;
	};
	if (state_ == Generic::Idle) {
		if (from != nullptr) {
			__builtin_memcpy(sessions_[kGeneric].pool.bytes(0, length).data(), from, length);
		}
		uint32_t status = 0;
		if (!core_.submit(kGeneric,
		                  {.tag = 0,
		                   .op = op,
		                   .flags = 0,
		                   .blocks = length / unit,
		                   .first = offset / unit,
		                   .offset = 0,
		                   .reserved = {}},
		                  status)) {
			return {static_cast<Status>(status), 0};
		}
		state_ = Generic::Asked;
		asker_ = c.badge;
		asked_op_ = op;
		asked_offset_ = offset;
		asked_length_ = length;
		pump();
	}
	if (!mine()) {
		return {Status::WouldBlock, 0};
	}
	state_ = Generic::Idle;
	generic_.readable(0); // for the others
	generic_.writable(0);
	return {result_ == KAOS_DEV_DONE   ? Status::Ok
	        : result_ <= KAOS_DEV_GONE ? static_cast<Status>(result_)
	                                   : Status::IoError,
	        length};
}

Expected<uint32_t> BlockServer::read(const Client& c, uint64_t offset, std::span<std::byte> to)
{
	const Expected<uint32_t> r =
	    ask(c, KAOS_BLOCK_READ, offset, static_cast<uint32_t>(to.size()), nullptr);
	if (r && r.value != 0) {
		__builtin_memcpy(to.data(), sessions_[kGeneric].pool.bytes(0, r.value).data(), r.value);
	}
	return r;
}
Expected<uint32_t> BlockServer::write(const Client& c, uint64_t offset,
                                      std::span<const std::byte> from)
{
	return ask(c, KAOS_BLOCK_WRITE, offset, static_cast<uint32_t>(from.size()), from.data());
}
Expected<uint32_t> BlockServer::control(const Client& c, uint32_t op, std::span<const std::byte> in,
                                        std::span<std::byte>)
{
	if (op != KAOS_BLOCK_OP_FLUSH) {
		return {Status::Unsupported, 0};
	}
	return in.empty() ? ask(c, KAOS_BLOCK_FLUSH, 0, 0, nullptr)
	                  : Expected<uint32_t>{Status::BadRequest, 0};
}
void BlockServer::left(const Client& c)
{
	if (asker_ != c.badge) {
		return;
	}
	asker_ = 0;
	if (state_ == Generic::Ready) {
		state_ = Generic::Idle;
		generic_.readable(0);
		generic_.writable(0);
	}
}

} // namespace kaos::driver
