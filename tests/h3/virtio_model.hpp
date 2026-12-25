// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// virtio devices over registers for the tests' board (virtio 1.2 §4.2, §2.7), written from the
// standard and not from the driver. A device does its work inside the write that notifies it, for
// the clock of a SysHost leaps while nobody runs. It holds the driver to the rules: what it breaks
// is a line with FAIL.
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <kaos/syshost/syshost.hpp>
#include <mutex>
#include <utility>
#include <vector>

namespace kaos::hosttest {

class VirtioModel
{
  public:
	struct Piece {
		uint64_t address;
		uint32_t length;
		bool writes; // the device
	};
	using Chain = std::vector<Piece>;

	VirtioModel(uint32_t id, uint64_t features, uint32_t queues)
	    : id_(id), features_(features | uint64_t{1} << 32), queues_(queues)
	{
	}
	virtual ~VirtioModel() = default;
	VirtioModel(const VirtioModel&) = delete;
	VirtioModel& operator=(const VirtioModel&) = delete;

	SysHost* host = nullptr;
	uint32_t source = 0; // its interrupt

	uint64_t read(uint32_t offset, uint32_t size)
	{
		const std::scoped_lock l(mu_);
		if (offset >= 0x100) {
			uint64_t v = 0;
			if (offset - 0x100 + size <= config.size()) {
				std::memcpy(&v, &config[offset - 0x100], size);
			}
			return v;
		}
		Queue& q = queues_[select_ < queues_.size() ? select_ : 0];
		switch (offset) {
		case 0x00:
			return 0x7472'6976;
		case 0x04:
			return 2;
		case 0x08:
			return id_;
		case 0x10:
			return feature_select_ < 2 ? uint32_t(features_ >> (32 * feature_select_)) : 0;
		case 0x34:
			return select_ < queues_.size() ? 256 : 0;
		case 0x44:
			return q.ready ? 1 : 0;
		case 0x60:
			return interrupt_;
		case 0x70:
			return state_;
		default:
			return 0;
		}
	}
	void write(uint32_t offset, uint32_t value)
	{
		std::unique_lock l(mu_);
		Queue& q = queues_[select_ < queues_.size() ? select_ : 0];
		const auto half = [value](uint64_t& to, bool high) {
			to = high ? (to & 0xFFFF'FFFF) | uint64_t{value} << 32 : (to >> 32 << 32) | value;
		};
		switch (offset) {
		case 0x14:
			feature_select_ = value;
			break;
		case 0x20:
			if (accept_select_ < 2) {
				half(accepted_, accept_select_ == 1);
			}
			break;
		case 0x24:
			accept_select_ = value;
			break;
		case 0x30:
			select_ = value;
			break;
		case 0x38:
			q.size = value;
			break;
		case 0x44:
			q.ready = value != 0;
			break;
		case 0x50:
			if ((state_ & 4) == 0) {
				fail("a notification before DRIVER_OK");
			} else if (value < queues_.size()) {
				notified(value);
				tell(l);
			}
			break;
		case 0x64:
			interrupt_ &= ~value;
			if (interrupt_ == 0) {
				l.unlock();
				host->lower(source);
			}
			break;
		case 0x70:
			if (value == 0) {
				state_ = 0;
				interrupt_ = 0;
				accepted_ = 0;
				for (Queue& each : queues_) {
					each = {};
				}
				resets++;
				reset();
				l.unlock();
				host->lower(source);
				return;
			}
			if ((value & 8) != 0 && (accepted_ & ~features_) != 0) {
				value &= ~8U;
			}
			state_ = value;
			break;
		case 0x80:
		case 0x84:
			half(q.descriptors, offset == 0x84);
			break;
		case 0x90:
		case 0x94:
			half(q.available, offset == 0x94);
			break;
		case 0xA0:
		case 0xA4:
			half(q.used, offset == 0xA4);
			break;
		default:
			fail("a write to a register that is none");
		}
	}
	uint32_t resets = 0;
	virtual void step() {} // by the board's hardware thread

  protected:
	virtual void notified(uint32_t queue) = 0; // with the lock
	virtual void reset() {}
	bool accepted(uint32_t bit) const { return (accepted_ >> bit & 1) != 0; }
	static void fail(const char* what) { std::fprintf(stderr, "FAIL virtio: %s\n", what); }

	template <class T> T get(uint64_t at) const
	{
		T v{};
		host->dma_read(at, &v, sizeof v);
		return v;
	}
	template <class T> void put(uint64_t at, T v) const { host->dma_write(at, &v, sizeof v); }

	// The next that the driver offers in the queue. False: there is none.
	bool take(uint32_t queue, uint16_t& head, Chain& chain)
	{
		Queue& q = queues_[queue];
		chain.clear();
		if (!q.ready || get<uint16_t>(q.available + 2) == q.seen) {
			return false;
		}
		head = get<uint16_t>(q.available + 4 + uint64_t{2} * (q.seen % q.size));
		q.seen++;
		bool wrote = false;
		for (uint32_t i = head;;) {
			if (i >= q.size || chain.size() >= q.size) {
				fail("a descriptor outside the queue, or a circle");
				return true;
			}
			const uint64_t at = q.descriptors + uint64_t{16} * i;
			const auto flags = get<uint16_t>(at + 12);
			const Piece p{get<uint64_t>(at), get<uint32_t>(at + 8), (flags & 2) != 0};
			if (p.length == 0 || (wrote && !p.writes)) {
				fail("an empty piece, or one to read after one to write");
			}
			wrote = wrote || p.writes;
			chain.push_back(p);
			if ((flags & 1) == 0) {
				return true;
			}
			i = get<uint16_t>(at + 14);
		}
	}
	void give(uint32_t queue, uint16_t head, uint32_t length)
	{
		Queue& q = queues_[queue];
		const uint64_t at = q.used + 4 + uint64_t{8} * (q.done % q.size);
		put<uint32_t>(at, head);
		put<uint32_t>(at + 4, length);
		put<uint16_t>(q.used + 2, ++q.done);
		interrupt_ |= 1;
	}
	// Raises the line, if there is a cause, without the lock.
	void tell(std::unique_lock<std::mutex>& l) const
	{
		const bool up = interrupt_ != 0;
		l.unlock();
		if (up) {
			host->raise(source);
		}
	}

	std::mutex mu_;
	std::vector<uint8_t> config;
	uint32_t interrupt_ = 0;

  private:
	struct Queue {
		uint32_t size = 256;
		bool ready = false;
		uint64_t descriptors = 0, available = 0, used = 0;
		uint16_t seen = 0, done = 0;
	};
	uint32_t id_;
	uint64_t features_, accepted_ = 0;
	std::vector<Queue> queues_;
	uint32_t select_ = 0, feature_select_ = 0, accept_select_ = 0, state_ = 0;
};

// A disk (§5.2) that starts as tools/qemu-run makes one: sector n holds the bytes n, n + 1, ...
class VirtioDisk final : public VirtioModel
{
  public:
	static constexpr uint32_t kSectors = 8192;
	uint32_t deaf_from_open = 0; // after its GET_ID, it hears nothing until so many more resets
	uint32_t bad_sector = ~0U;   // it cannot be read or written
	std::map<uint64_t, uint64_t> worn; // sectors that take no write: the first; behind the last
	uint32_t refused = 0;              // writes that met them
	// It answers nothing for so long: from its first request on, or from the first read on.
	std::chrono::milliseconds quiet_from_start{0}, quiet_from_read{0};
	// And after each flush, which is still answered: the superblock's write has to wait.
	std::chrono::milliseconds quiet_from_flush{0};

	explicit VirtioDisk(uint32_t sectors = kSectors)
	    : VirtioModel(2, 1U << 2 | 1U << 6 | 1U << 9 | 1U << 13 | 1U << 14, 1), sectors_(sectors)
	{
		config.resize(60);
		set(0, sectors);
		set(12, 126);
		set(20, 512);
		set(36, sectors);
		set(40, 1);
		set(44, 8);
		set(48, sectors);
		set(52, 1);
		bytes_.resize(size_t{sectors} * 512);
		for (size_t i = 0; i < bytes_.size(); i++) {
			bytes_[i] = uint8_t(i / 512 + i % 512);
		}
	}
	uint32_t flushes = 0;
	std::vector<uint8_t>& bytes() { return bytes_; } // before the machine starts
	void step() override
	{
		std::unique_lock l(mu_);
		if (waiting_ && Clock::now() >= quiet_until_) {
			waiting_ = false;
			notified(0);
			tell(l);
		}
	}

  private:
	void set(uint32_t at, uint32_t v) { std::memcpy(&config[at], &v, 4); }
	void reset() override
	{
		deaf_ -= deaf_ != 0 ? 1 : 0;
		waiting_ = false;
	}
	void notified(uint32_t) override
	{
		if (deaf_ != 0) {
			return;
		}
		if (quiet_from_start.count() != 0) {
			quiet_until_ = Clock::now() + std::exchange(quiet_from_start, {});
		}
		if (Clock::now() < quiet_until_) {
			waiting_ = true;
			return;
		}
		std::vector<std::pair<uint16_t, Chain>> all;
		uint16_t head = 0;
		for (Chain c; take(0, head, c);) {
			all.emplace_back(head, c);
		}
		for (auto i = all.rbegin(); i != all.rend(); ++i) { // in any order it likes
			serve(i->first, i->second);
		}
	}
	void serve(uint16_t head, const Chain& c)
	{
		if (c.size() < 2 || c[0].length != 16 || c[0].writes || !c.back().writes ||
		    c.back().length != 1) {
			return fail("a disk's request");
		}
		const auto type = get<uint32_t>(c[0].address);
		if (type == 0 && quiet_from_read.count() != 0) { // this one is still answered
			quiet_until_ = Clock::now() + std::exchange(quiet_from_read, {});
		}
		uint64_t at = get<uint64_t>(c[0].address + 8) * 512;
		uint32_t wrote = 1;
		uint8_t status = 0;
		if (type == 4) {
			flushes++;
			if (quiet_from_flush.count() != 0) {
				quiet_until_ = Clock::now() + quiet_from_flush;
			}
		} else if (type == 8) {
			deaf_ = std::exchange(deaf_from_open, 0);
			host->dma_write(c[1].address, "model-0001\0\0\0\0\0\0\0\0\0", 20);
		} else if (type == 11 || type == 13) {
			const auto first = get<uint64_t>(c[1].address);
			const auto count = get<uint32_t>(c[1].address + 8);
			if (c.size() != 3 || first + count > sectors_) {
				return fail("sectors outside the disk");
			}
			std::memset(&bytes_[first * 512], 0, size_t{count} * 512);
		} else if (type <= 1) {
			for (size_t i = 1; i + 1 < c.size(); i++) {
				const Piece& p = c[i];
				if (p.writes != (type == 0) || p.length % 512 != 0 ||
				    at + p.length > bytes_.size()) {
					fail("sectors outside the disk");
					status = 1;
					break;
				}
				const auto w = worn.lower_bound((at + p.length) / 512);
				if (bad_sector >= at / 512 && bad_sector < (at + p.length) / 512) {
					status = 1;
				} else if (type == 1 && w != worn.begin() && std::prev(w)->second > at / 512) {
					status = 1;
					refused++;
				} else if (type == 0) {
					host->dma_write(p.address, &bytes_[at], p.length);
					wrote += p.length;
				} else {
					host->dma_read(p.address, &bytes_[at], p.length);
				}
				at += p.length;
			}
		} else {
			status = 2;
		}
		put<uint8_t>(c.back().address, status);
		give(0, head, wrote);
	}
	using Clock = std::chrono::steady_clock;
	std::vector<uint8_t> bytes_;
	uint32_t sectors_;
	bool waiting_ = false; // requests of a quiet time
	Clock::time_point quiet_until_{};
	uint32_t deaf_ = 0;
};

// A network card (§5.1) on a wire that brings every frame back to it. A frame for which there is no
// buffer is lost. Frames of three types have an effect: kPull takes the wire out for a while, kStop
// makes it send nothing more before a reset, and kFlood has it send `length` frames of its own,
// each as soon as there is a buffer.
class VirtioNetModel final : public VirtioModel
{
  public:
	static constexpr uint16_t kPull = 0x88B6, kStop = 0x88B7, kFlood = 0x88B8;
	VirtioNetModel() : VirtioModel(1, 1U << 0 | 1U << 1 | 1U << 5 | 1U << 16, 2)
	{
		config = {0x52, 0x54, 0, 0x12, 0x34, 0x56, 1, 0, 0, 0, 0, 0};
	}
	uint32_t lost = 0;

	void step() override
	{
		std::unique_lock l(mu_);
		if (out_for_ == 0) {
			return;
		}
		out_for_--;
		if (out_for_ == 0) {
			wire(true);
			tell(l);
		}
	}

  private:
	using Bytes = std::vector<uint8_t>;
	void wire(bool in)
	{
		config[6] = in ? 1 : 0;
		interrupt_ |= 2;
	}
	void reset() override
	{
		stopped_ = false;
		flood_ = 0;
	}
	void notified(uint32_t queue) override
	{
		uint16_t head = 0;
		for (Chain c; queue == 1 && !stopped_ && take(1, head, c);) {
			sends(c);
			give(1, head, 0);
		}
		for (; flood_ != 0; flood_--) {
			Bytes f(100);
			std::copy_n(config.begin(), 6, f.begin());
			f[12] = kFlood >> 8;
			f[13] = uint8_t(kFlood & 0xFF);
			std::memcpy(&f[14], &flood_, 4);
			if (!receives(f)) {
				return;
			}
		}
	}
	void sends(const Chain& c)
	{
		if (c.size() < 2 || c[0].length != 12 || c[0].writes) {
			return fail("a card's header");
		}
		uint8_t h[12];
		host->dma_read(c[0].address, h, sizeof h);
		Bytes f;
		for (size_t i = 1; i < c.size(); i++) {
			const size_t at = f.size();
			f.resize(at + c[i].length);
			host->dma_read(c[i].address, &f[at], c[i].length);
			if (c[i].writes) {
				fail("a frame to send that the device writes");
			}
		}
		if (f.size() < 60 || f.size() > 1518) {
			return fail("a frame's size");
		}
		if ((h[0] & 1) != 0) {
			const size_t start = h[6] + size_t{h[7]} * 256, at = start + h[8] + size_t{h[9]} * 256;
			if (start < 14 || at + 2 > f.size()) {
				return fail("a checksum outside the frame");
			}
			uint32_t sum = 0;
			for (size_t i = start; i < f.size(); i++) {
				sum += (i - start) % 2 == 0 ? uint32_t{f[i]} << 8 : f[i];
			}
			sum = (sum & 0xFFFF) + (sum >> 16);
			sum = ~((sum & 0xFFFF) + (sum >> 16));
			f[at] = uint8_t(sum >> 8);
			f[at + 1] = uint8_t(sum);
		}
		switch (uint32_t{f[12]} * 256 + f[13]) {
		case kPull:
			wire(false);
			out_for_ = 20;
			return;
		case kStop:
			stopped_ = true;
			return;
		case kFlood:
			std::memcpy(&flood_, &f[14], 4);
			return;
		default:
			lost += receives(f) ? 0 : 1;
		}
	}
	bool receives(const Bytes& f)
	{
		uint16_t head = 0;
		Chain c;
		if (!take(0, head, c)) {
			return false;
		}
		if (c.size() != 2 || c[0].length != 12 || !c[0].writes || c[1].length < f.size()) {
			fail("a buffer for a frame");
			return true;
		}
		const uint8_t h[12] = {2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0}; // the checksum is right
		host->dma_write(c[0].address, h, sizeof h);
		host->dma_write(c[1].address, f.data(), f.size());
		give(0, head, uint32_t(f.size() + 12));
		return true;
	}
	uint32_t out_for_ = 0, flood_ = 0;
	bool stopped_ = false;
};

} // namespace kaos::hosttest
