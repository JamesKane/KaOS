// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Everything of a block driver but the device (LLD-05.5 §4): sessions with their rings and pools,
// ranges, a device that stops answering, and the calls of LLD-05.4. What it decides is BlockCore's.
// One thread: the loop's.
#pragma once

#include <kaos/driver/block_core.hpp>
#include <kaos/driver/device.hpp>
#include <kaos/driver/generic_server.hpp>
#include <kaos/ring/user_world.hpp>
#include <kaos/service/shared.hpp>

namespace kaos::driver {

class BlockDevice
{
  public:
	virtual BlockInfo info() = 0;
	virtual bool room() = 0; // for one more
	// `data` are the bytes, lent to the device; nullptr for FLUSH, DISCARD and WRITE_ZEROES. It
	// ends with done(), later; or now, with what is answered here.
	virtual Status start(const BlockWork& w, const Loan<SysPlatform>* data) = 0;
	virtual void kick() {} // after one start() or several
	// Stops the device and sets it up again. It forgets all that it had.
	virtual Status restart() = 0;

  protected:
	~BlockDevice() = default;
};

class BlockServer final : GenericDevice
{
  public:
	using P = SysPlatform;
	static constexpr uint32_t kGeneric = kBlockSessions - 1; // the session of READ and WRITE
	static constexpr uint32_t kRanges = 64;
	static constexpr uint64_t kPoolsMax = 32 << 20, kDeviceTime = 10'000'000'000,
	                          kMinute = 60'000'000'000;

	// The device is ready. The node's index in this driver is 0.
	Status open(Device<P>& d, BlockDevice& device);
	static uint8_t access(uint64_t tag);
	bool probe(service::Ask& ask) const { return generic_.probe(ask); }
	void serve(service::Ask& ask, const Client& c);
	void closed(const Client& c);
	void badge_gone(uint64_t badge);

	// A request of the device's is over; `block` counts from its start. After one or several of
	// these, pump().
	void done(uint32_t token, uint32_t status, uint64_t block = 0)
	{
		over(token, status, block, BlockCore::From::Device);
	}
	void pump();

  private:
	using In = ring::Consumer<ring::UserWorld>;
	using Out = ring::Producer<ring::UserWorld>;
	struct Session {
		bool open = false, held = false; // held: the device still has something of its pool
		uint64_t badge = 0;
		uint32_t depth = 0, filled = 0; // completions that are not published
		bool ring = false;
		service::Mapped mine, theirs;
		kaos_handle_t bell = 0, ringer = 0;
		std::optional<In> in;
		std::optional<Out> out;
		Buffer<P> pool;
		DmaRegion memory;
	};
	struct Range {
		uint64_t badge = 0;
		BlockRange range;
	};
	enum class Generic : uint8_t { Idle, Asked, Ready };

	void session(service::Ask& ask, const Client& c);
	void range(service::Ask& ask, const Client& c);
	void info_of(service::Ask& ask, const Client& c);
	bool range_of(const Client& c, BlockRange& out) const;
	void end(uint32_t n);
	void release(uint32_t n);
	void take(uint32_t n);
	bool sleep(uint32_t n);
	void start(const BlockWork& w);
	void over(uint32_t token, uint32_t status, uint64_t block, BlockCore::From from);
	void complete(uint32_t n, const kaos_block_completion& c);
	void watch();
	void look();
	void reset();

	// Of LLD-05.4: one request at a time, whose client comes back for the answer.
	Info info() override;
	Expected<uint32_t> read(const Client& c, uint64_t offset, std::span<std::byte> to) override;
	Expected<uint32_t> write(const Client& c, uint64_t offset,
	                         std::span<const std::byte> from) override;
	Expected<uint32_t> control(const Client& c, uint32_t op, std::span<const std::byte> in,
	                           std::span<std::byte> out) override;
	uint8_t access(uint32_t op) override;
	void left(const Client& c) override;
	Expected<uint32_t> ask(const Client& c, uint16_t op, uint64_t offset, uint32_t length,
	                       const std::byte* from);

	Device<P>* d_ = nullptr;
	BlockDevice* device_ = nullptr;
	BlockCore core_;
	GenericServer generic_;
	kaos_handle_t signal_ = 0;
	Session sessions_[kBlockSessions];
	Range ranges_[kRanges];
	uint64_t pools_ = 0;
	Loan<P> loans_[BlockCore::kFlushToken];
	uint64_t since_[BlockCore::kFlushToken + 1]{}; // when the device got it; 0: it has it not
	uint32_t with_device_ = 0;
	bool watching_ = false;
	uint64_t resets_[2]{}; // when the last two were

	Generic state_ = Generic::Idle;
	uint64_t asker_ = 0, asked_offset_ = 0, ready_at_ = 0;
	uint32_t asked_length_ = 0, result_ = 0;
	uint16_t asked_op_ = 0;
};

} // namespace kaos::driver
