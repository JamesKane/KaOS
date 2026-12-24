// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A serial port of the ns16550 family, or the K1's, with a far end that sends back what it gets
// (LLD-05.4 §8 `serial.model`; the fake_console of LLD-12.2 §4.9). When the driver lowers DTR the
// far end sends what goes wrong on a line: a byte with a parity error, one with a framing error,
// and more bytes at once than the FIFO holds. A break comes back as one. The caller has a lock.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <string>

namespace kaos::hosttest {

class Uart
{
  public:
	explicit Uart(bool k1 = false) : k1_(k1) {}

	uint32_t read(uint32_t offset, uint32_t size)
	{
		switch (reg(offset, size)) {
		case 0: {
			if (divisor_) {
				return divide_ & 0xFF;
			}
			if (fifo_.empty()) {
				return 0;
			}
			const Byte b = fifo_.front();
			fifo_.pop_front();
			told_ = false;
			fill();
			return b.value;
		}
		case 1:
			return divisor_ ? divide_ >> 8 : enable_;
		case 2: {
			const uint32_t c = cause();
			if (c == 2) {
				room_ = false; // reading it takes it back
			}
			return c | 0xC0U;
		}
		case 3:
			return format_ | (divisor_ ? 0x80U : 0U);
		case 4:
			return modem_;
		case 5: {
			uint32_t s = overrun_ ? 2U : 0U;
			overrun_ = false;
			if (!fifo_.empty()) {
				s |= 1U | (told_ ? 0U : fifo_.front().errors);
				told_ = true;
			}
			s |= 0x20;
			s |= busy_ == 0 ? 0x40U : 0U;
			busy_ -= busy_ != 0 ? 1 : 0;
			return s;
		}
		case 6: // CTS follows RTS, DSR and DCD follow DTR
			return ((modem_ & 2) != 0 ? 0x10U : 0U) | ((modem_ & 1) != 0 ? 0xA0U : 0U);
		default:
			return 0;
		}
	}
	void write(uint32_t offset, uint32_t size, uint32_t v)
	{
		switch (reg(offset, size)) {
		case 0:
			if (divisor_) {
				divide_ = (divide_ & 0xFF00) | (v & 0xFF);
				return;
			}
			if (!on()) {
				return;
			}
			sent += char(v);
			busy_ = 3;
			room_ = true;
			wire_.push_back({uint8_t(v), 0});
			fill();
			return;
		case 1:
			if (divisor_) {
				divide_ = (divide_ & 0xFF) | (v & 0xFF) << 8;
				return;
			}
			room_ = room_ || ((v & 2) != 0 && (enable_ & 2) == 0);
			enable_ = v & 0xFF;
			fill();
			return;
		case 2:
			if ((v & 2) != 0) {
				fifo_.clear();
				told_ = false;
			}
			return;
		case 3:
			if ((v & 0x40) != 0 && (format_ & 0x40) == 0) {
				wire_.push_back({0, 0x10});
			}
			divisor_ = (v & 0x80) != 0;
			format_ = v & 0x7F;
			fill();
			return;
		case 4: {
			const bool falls = (modem_ & 1) != 0 && (v & 1) == 0;
			modem_ = v & 0xFF;
			if (falls && on()) {
				wire_.push_back({'p', 4});
				wire_.push_back({'f', 8});
				fill();
				while (fifo_.size() < kFifo()) {
					fifo_.push_back({'o', 0});
				}
				overrun_ = true;
			}
			return;
		}
		default:
			return;
		}
	}
	bool line() const { return (modem_ & 8) != 0 && cause() != 1; }
	void as_firmware_left_it(uint32_t divide, uint32_t format)
	{
		divide_ = divide;
		format_ = format;
	}
	std::string sent;

  private:
	struct Byte {
		uint8_t value;
		uint8_t errors; // of the status register
	};
	size_t kFifo() const { return k1_ ? 64 : 16; }
	bool on() const { return !k1_ || (enable_ & 0x40) != 0; }
	void fill()
	{
		while (on() && !divisor_ && !wire_.empty() && fifo_.size() < kFifo()) {
			fifo_.push_back(wire_.front());
			wire_.pop_front();
		}
	}
	uint32_t cause() const
	{
		if (!on() || divisor_) {
			return 1;
		}
		const bool wrong = overrun_ || (!fifo_.empty() && !told_ && fifo_.front().errors != 0);
		if ((enable_ & 4) != 0 && wrong) {
			return 6;
		}
		if ((enable_ & 1) != 0 && fifo_.size() >= kFifo() / 2) {
			return 4;
		}
		if ((enable_ & (k1_ ? 0x10U : 1U)) != 0 && !fifo_.empty()) {
			return 0xC;
		}
		return (enable_ & 2) != 0 && room_ ? 2 : 1;
	}
	uint32_t reg(uint32_t offset, uint32_t size) const
	{
		if (size != (k1_ ? 4 : 1) || (k1_ && offset % 4 != 0)) {
			std::fprintf(stderr, "FAIL an access of %u bytes at %#x of a serial port\n", size,
			             offset);
			std::abort();
		}
		return k1_ ? offset / 4 : offset;
	}

	bool k1_;
	std::deque<Byte> fifo_, wire_;
	uint32_t enable_ = 0, format_ = 0, modem_ = 0, divide_ = 0, busy_ = 0;
	bool divisor_ = false, told_ = false, overrun_ = false, room_ = false;
};

} // namespace kaos::hosttest
