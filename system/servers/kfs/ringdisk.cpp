// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "ringdisk.hpp"

#include <algorithm>
#include <cstring>
#include <kaos/fs/protocol.h>
#include <kaos/kfs/format.hpp>
#include <kaos/kfs/node.hpp>
#include <kaos/service/service.hpp>

namespace kaos::kfs {
namespace {

constexpr u64 kUnit = KAOS_BLOCK_POOL_UNIT;
constexpr u64 kMillisecond = 1'000'000;
constexpr u64 kAskAgain = 100 * kMillisecond; // the vfs, while the driver starts
constexpr u64 kAskTime = 5000 * kMillisecond;
// With more kept than this, a flush of this class's own is sent.
#if defined(KAOS_KFS_TEST_ORDERS)
[[maybe_unused]] constexpr u64 kKeptMost = u64{64} << 10;
#else
[[maybe_unused]] constexpr u64 kKeptMost = u64{32} << 20;
#endif

} // namespace

BlockInfo RingDisk::info() const
{
	return {.units = info_.blocks,
	        .unit = info_.block_size,
	        .cache = (info_.flags & KAOS_BLOCK_CACHE) != 0,
	        .fua = (info_.flags & KAOS_BLOCK_FUA) != 0,
	        .discard = (info_.flags & KAOS_BLOCK_CAN_DISCARD) != 0};
}

void RingDisk::expect(const u8 (&uuid)[16])
{
	std::copy_n(uuid, 16, uuid_);
	expects_ = true;
}

// ---- Requests ----

u64 RingDisk::bytes_of(const BlockRequest& r) const
{
	const bool data = r.op == BlockRequest::Read || r.op == BlockRequest::Write;
	return data ? u64{r.units} * info_.block_size : 0;
}

bool RingDisk::submit(const BlockRequest& r)
{
	u32 slot = 0;
	while (slot < kSlots && open_[slot].busy) {
		slot++;
	}
	if (slot == kSlots) {
		return false;
	}
	open_[slot] = {.request = r, .covers = last_kept_};
	if (!start(slot)) {
		return false;
	}
	send();
	return true;
}

// Its bytes go to the pool and its pieces to the queue. False: the pool has no room.
bool RingDisk::start(u32 slot)
{
	Open& o = open_[slot];
	const BlockRequest& r = o.request;
	const u64 bytes = bytes_of(r);
	o.units = (bytes + kUnit - 1) / kUnit;
	if (!place(o.units, o.at)) {
		return false;
	}
	if (r.op == BlockRequest::Write) {
		std::memcpy(disk_.pool().data() + o.at * kUnit, r.data, bytes);
	}
	constexpr u16 kOps[] = {KAOS_BLOCK_READ, KAOS_BLOCK_WRITE, KAOS_BLOCK_FLUSH,
	                        KAOS_BLOCK_DISCARD};
	// No more in one request than the driver takes (LLD-05.5 §3.2): a long one goes in pieces,
	// and is done when the last of them is.
	const u32 most = bytes == 0                   ? r.units
	                 : info_.transfer_blocks != 0 ? info_.transfer_blocks
	                                              : 128;
	o.left = 0;
	for (u32 done = 0; done < r.units || o.left == 0;) {
		const u32 n = std::min(r.units - done, most);
		queue_.push_back({.tag = slot,
		                  .op = kOps[r.op],
		                  .flags = u16((r.fua ? uint32_t{KAOS_BLOCK_WITH_FUA} : 0U) |
		                               (r.sync ? uint32_t{KAOS_BLOCK_SYNC} : 0U)),
		                  .blocks = n,
		                  .first = r.first + done,
		                  .offset = o.at * kUnit + u64{done} * info_.block_size,
		                  .reserved = {}});
		done += n;
		o.left++;
	}
	std::fill_n(used_.begin() + ptrdiff_t(o.at), o.units, true);
	o.busy = o.ok = true;
	o.medium = true;
	return true;
}

bool RingDisk::next(BlockCompletion& out)
{
	send();
	for (kaos_block_completion c{}; disk_.next(c);) {
		if (c.tag == kOwnFlush && own_flush_) {
			own_flush_ = false;
			if (c.status == KAOS_DEV_DONE) {
				flushed(own_covers_);
			} else {
				flush_lost_ = true;
			}
			continue;
		}
		if (c.tag >= kSlots || !open_[c.tag].busy) {
			continue;
		}
		Open& o = open_[c.tag];
		o.ok = o.ok && c.status == KAOS_DEV_DONE;
		// The medium's fault only if no part of it failed for another reason.
		o.medium = o.medium && (c.status == KAOS_DEV_DONE || c.status == KAOS_BLOCK_MEDIUM);
		if (--o.left != 0) {
			continue;
		}
		if (o.request.op == BlockRequest::Read && o.ok) {
			std::memcpy(o.request.data, disk_.pool().data() + o.at * kUnit, bytes_of(o.request));
		} else if (o.request.op == BlockRequest::Write && o.ok) {
			keep(o);
		} else if (o.request.op == BlockRequest::Flush) {
			o.ok = o.ok && !flush_lost_;
			if (o.ok) {
				flushed(o.covers);
			}
		}
		out = {.id = o.request.id, .ok = o.ok, .medium = o.medium && !o.ok};
		std::fill_n(used_.begin() + ptrdiff_t(o.at), o.units, false);
		o.busy = false;
		send();
		return true;
	}
	return false;
}

// As many of the pieces that wait as the driver's ring has room for.
void RingDisk::send()
{
	bool any = false;
	while (!queue_.empty() && disk_.submit(queue_.front())) {
		queue_.pop_front();
		any = true;
	}
	if (any) {
		disk_.ring();
	}
}

// The first run of free units that is long enough.
bool RingDisk::place(u64 units, u64& at) const
{
	u64 run = 0;
	for (u64 i = 0; i < used_.size() && units != 0; i++) {
		run = used_[i] ? 0 : run + 1;
		if (run == units) {
			at = i + 1 - units;
			return true;
		}
	}
	at = 0;
	return units == 0;
}

// ---- What a cache may lose ----

bool RingDisk::keeps() const
{
	return vfs_ != 0 && (info_.flags & KAOS_BLOCK_CACHE) != 0 &&
	       (info_.flags & KAOS_BLOCK_CACHE_KEPT) == 0;
}

void RingDisk::keep(const Open& o)
{
#if !defined(KAOS_KFS_FLAW_FORGET)
	if (!keeps() || o.request.fua) {
		return;
	}
	const u64 bytes = bytes_of(o.request);
	kept_.push_back(
	    {++last_kept_, o.request.first, std::vector<u8>(o.request.data, o.request.data + bytes)});
	kept_bytes_ += bytes;
	if (kept_bytes_ > kKeptMost && !own_flush_) {
		own_flush_ = true;
		own_covers_ = last_kept_;
		queue_.push_back({.tag = kOwnFlush,
		                  .op = KAOS_BLOCK_FLUSH,
		                  .flags = 0,
		                  .blocks = 0,
		                  .first = 0,
		                  .offset = 0,
		                  .reserved = {}});
	}
#else
	(void)o;
#endif
}

void RingDisk::flushed(u64 covers)
{
	while (!kept_.empty() && kept_.front().number <= covers) {
		kept_bytes_ -= kept_.front().bytes.size();
		kept_.pop_front();
	}
}

// ---- The driver's life ----

uint32_t RingDisk::connect(const Caller& me, kaos_block_info& info)
{
	uint32_t tag = disk_.info(me, info);
	if (tag == KAOS_DEV_DONE) {
		tag = disk_.open(me, KAOS_BLOCK_DEPTH,
		                 vfs_ != 0 ? u64{KAOS_BLOCK_POOL_MAX} : u64{KAOS_BLOCK_POOL_MIN});
	}
	if (tag == KAOS_DEV_DONE) {
		used_.assign(disk_.pool().size() / kUnit, false);
		if (set_ != 0) {
			(void)disk_.watch_end(set_, cookie_ + 1);
		}
	}
	return tag;
}

bool RingDisk::open(const Caller& me)
{
	for (;;) {
		const uint32_t tag = connect(me, info_);
		if (tag == KAOS_DEV_DONE) {
			return true;
		}
		if (tag != KAOS_DEV_NOT_READY || !again(me)) {
			return false;
		}
	}
}

// A badge for the range at the driver that runs now, or will. False: the disk is gone.
bool RingDisk::again(const Caller& me)
{
	disk_.end();
	while (vfs_ != 0) {
		const kaos_sysret r =
		    kaos_syscall_short(KAOS_SYS_IPC_CALL, vfs_, KAOS_VFS_RANGE, kaos_meta(0, 0),
			                   service::now(*me.support) + kAskTime, 0);
		if (r.status == KAOS_OK && r.r1 == KAOS_FS_DONE && kaos_meta_recv_caps(r.r2) == 1) {
			disk_.use(me.words[0]);
			return true;
		}
		if (r.status == KAOS_OK ? r.r1 != KAOS_FS_NOT_READY : r.status != KAOS_TIMED_OUT) {
			return false;
		}
		service::sleep_until(service::now(*me.support) + kAskAgain);
	}
	return false;
}

void RingDisk::watch(kaos_handle_t set, uint64_t cookie)
{
	set_ = set;
	cookie_ = cookie;
	(void)disk_.watch_end(set, cookie + 1);
}

bool RingDisk::sleep(const Caller& me, bool& dead)
{
	dead = false;
	send();
	if (disk_.sleep(set_, cookie_)) {
		return true;
	}
	if (disk_.ended()) {
		dead = !wait(me);
	}
	return false;
}

bool RingDisk::wait(const Caller& me)
{
	send();
	if (disk_.wait(0) == KAOS_DEV_DONE) {
		return true;
	}
	while (again(me)) {
		const Try t = resume(me);
		if (t != Try::Again) {
			return t == Try::Done;
		}
	}
	return false;
}

// §4.7, 3 to 5, at a driver that has just been given.
RingDisk::Try RingDisk::resume(const Caller& me)
{
	kaos_block_info now{};
	if (const uint32_t tag = connect(me, now); tag != KAOS_DEV_DONE) {
		return tag == KAOS_DEV_NOT_READY ? Try::Again : Try::Over;
	}
	if (now.blocks != info_.blocks || now.block_size != info_.block_size) {
		return Try::Over;
	}
	const bool lost = keeps(); // as the old driver said, for what it had completed
	info_ = now;
	queue_.clear();
	if (const Try t = same_volume(me); t != Try::Done) {
		return t;
	}
	if (lost) {
		if (const Try t = replay(me); t != Try::Done) {
			return t;
		}
	}
	u32 count = 0;
	for (Open& o : open_) {
		if (o.busy) {
			if (!start(u32(&o - open_))) {
				return Try::Over; // the pool is smaller than it was
			}
			count++;
		}
	}
	if (own_flush_) {
		own_flush_ = false; // the next write that is kept sends another
	}
	send();
	if (log) {
		log("the disk's driver is back: " + std::to_string(count) + " requests again, " +
		    std::to_string(lost ? kept_.size() : 0) + " writes that its cache had");
	}
	return Try::Done;
}

// One request at the pool's begin, before anything else is open.
RingDisk::Try RingDisk::one(const Caller& /*me*/, u16 op, u64 first, u32 blocks, bool& ok)
{
	if (!disk_.submit({.tag = 0,
	                   .op = op,
	                   .flags = 0,
	                   .blocks = blocks,
	                   .first = first,
	                   .offset = 0,
	                   .reserved = {}})) {
		return Try::Again;
	}
	kaos_block_completion c{};
	while (!disk_.next(c)) {
		if (disk_.wait(0) != KAOS_DEV_DONE) {
			return Try::Again;
		}
	}
	ok = c.status == KAOS_DEV_DONE;
	return Try::Done;
}

// The newest superblock that is whole has the volume's UUID.
RingDisk::Try RingDisk::same_volume(const Caller& me)
{
	const u64 bytes = info_.blocks * info_.block_size;
	Superblock newest{};
	bool found = false;
	for (unsigned slot = 0; expects_ && slot < 4; slot++) {
		bool ok = false;
		if (const Try t = one(me, KAOS_BLOCK_READ, slot_place(bytes, slot) / info_.block_size,
		                      u32(kSuperSize / info_.block_size), ok);
		    t != Try::Done) {
			return t;
		}
		alignas(8) u8 block[kSuperSize];
		std::memcpy(block, disk_.pool().data(), kSuperSize);
		Superblock sb{};
		if (ok &&
		    check_superblock(std::span<const u8, kSuperSize>(block), bytes, slot, sb) ==
		        Damage::None &&
		    (!found || sb.txn > newest.txn)) {
			newest = sb;
			found = true;
		}
	}
	return !expects_ || (found && std::memcmp(newest.uuid, uuid_, 16) == 0) ? Try::Done : Try::Over;
}

// One after the other, in the order in which they were completed.
RingDisk::Try RingDisk::replay(const Caller& me)
{
	const u32 most = std::min<u32>(info_.transfer_blocks != 0 ? info_.transfer_blocks : 128,
	                               u32(disk_.pool().size() / info_.block_size));
	for (const Kept& k : kept_) {
		const u32 blocks = u32(k.bytes.size() / info_.block_size);
		for (u32 done = 0; done < blocks;) {
			const u32 n = std::min(blocks - done, most);
			std::memcpy(disk_.pool().data(), k.bytes.data() + size_t{done} * info_.block_size,
			            size_t{n} * info_.block_size);
			bool ok = false;
			if (const Try t = one(me, KAOS_BLOCK_WRITE, k.first + done, n, ok); t != Try::Done) {
				return t;
			}
			flush_lost_ = flush_lost_ || !ok;
			done += n;
		}
	}
	return Try::Done;
}

} // namespace kaos::kfs
