// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The driver's rings as the engine's device (LLD-05.5). A request's bytes are in the pool from
// its submission to its completion (§4.3); the engine's own buffers stay its own.
//
// The driver may die (§4.7). The engine does not see it: the vfs is asked for the range at the
// next driver, and what was open is submitted again. If the disk may have lost its cache, the
// writes since the last good flush go before that: a copy of each is kept until then.
#pragma once

#include <deque>
#include <functional>
#include <kaos/deviceclient/disk.hpp>
#include <kaos/devices/block.h>
#include <kaos/kfs/device.hpp>
#include <string>
#include <vector>

namespace kaos::kfs {

class RingDisk final : public BlockDevice
{
  public:
	// `vfs`: whom to ask for the range at another driver; 0: the first one's end is the end.
	RingDisk(kaos_handle_t range, kaos_handle_t vfs) : disk_(range), vfs_(vfs) {}

	bool open(const Caller& me);
	const kaos_block_info& driver() const { return info_; }
	void expect(const u8 (&uuid)[16]); // the volume that must be there after a driver's death
	std::function<void(const std::string&)> log;

	BlockInfo info() const override;
	bool submit(const BlockRequest& r) override;
	bool next(BlockCompletion& out) override;
	// Until a completion may be there. False: the disk is gone, or it is another one.
	bool wait(const Caller& me);
	// The loop's wait set hears of completions (`cookie`) and of the driver's end (`cookie + 1`).
	void watch(kaos_handle_t set, uint64_t cookie);
	// True: the loop may sleep. False: there may be a completion already. If the driver has ended,
	// this finds another one; `dead`: there is none.
	bool sleep(const Caller& me, bool& dead);

  private:
	static constexpr u32 kSlots = KAOS_BLOCK_DEPTH;
	static constexpr u32 kOwnFlush = kSlots; // a tag that is no slot's
	struct Open {
		BlockRequest request{};
		u64 at = 0, units = 0;
		u64 covers = 0; // a flush: the writes up to this one
		u32 left = 0;   // pieces that are not done yet
		bool busy = false, ok = true, medium = false;
	};
	struct Kept {
		u64 number, first;
		std::vector<u8> bytes;
	};
	enum class Try : u8 { Done, Again, Over };

	u64 bytes_of(const BlockRequest& r) const;
	bool start(u32 slot);
	void send();
	bool place(u64 units, u64& at) const;
	void keep(const Open& o);
	void flushed(u64 covers);
	bool keeps() const;

	uint32_t connect(const Caller& me, kaos_block_info& info);
	bool again(const Caller& me);
	Try resume(const Caller& me);
	Try one(const Caller& me, u16 op, u64 first, u32 blocks, bool& ok);
	Try same_volume(const Caller& me);
	Try replay(const Caller& me);

	devices::Disk disk_;
	kaos_handle_t vfs_;
	kaos_block_info info_{};
	kaos_handle_t set_ = 0; // the loop's
	uint64_t cookie_ = 0;
	std::vector<bool> used_; // the pool's units
	std::deque<kaos_block_request> queue_;
	Open open_[kSlots];
	std::deque<Kept> kept_; // completed, and no good flush since
	u64 kept_bytes_ = 0, last_kept_ = 0, own_covers_ = 0;
	bool own_flush_ = false;  // one of this class is open
	bool flush_lost_ = false; // the next flush of the engine fails: some write may be lost
	bool expects_ = false;
	u8 uuid_[16]{};
};

} // namespace kaos::kfs
