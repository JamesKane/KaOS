// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// virtio over registers (virtio 1.2 §4.2). Version 1 of the interface is refused.
#pragma once

#include <kaos/driver/mmio.hpp>
#include <kaos/virtio/queue.hpp>

namespace kaos::virtio {

using driver::Expected;
using driver::Reg;
using driver::RegArray;
using driver::WriteOnly;

inline constexpr uint32_t kMagicValue = 0x7472'6976;
inline constexpr uint64_t kVersion1 = uint64_t{1} << 32, kResetTime = 100'000'000;

namespace mmio {
struct Magic : Reg<0x00, uint32_t> {};
struct Version : Reg<0x04, uint32_t> {};
struct DeviceId : Reg<0x08, uint32_t> {};
struct DeviceFeatures : Reg<0x10, uint32_t> {};
struct DeviceFeaturesSel : WriteOnly<0x14, uint32_t> {};
struct DriverFeatures : WriteOnly<0x20, uint32_t> {};
struct DriverFeaturesSel : WriteOnly<0x24, uint32_t> {};
struct QueueSel : WriteOnly<0x30, uint32_t> {};
struct QueueNumMax : Reg<0x34, uint32_t> {};
struct QueueNum : WriteOnly<0x38, uint32_t> {};
struct QueueReady : Reg<0x44, uint32_t> {};
struct QueueNotify : WriteOnly<0x50, uint32_t> {};
struct InterruptStatus : Reg<0x60, uint32_t> {
	using Used = Bit<0>;
	using Config = Bit<1>;
};
struct InterruptAck : WriteOnly<0x64, uint32_t> {};
struct State : Reg<0x70, uint32_t> {
	using Acknowledge = Bit<0>;
	using Driver = Bit<1>;
	using DriverOk = Bit<2>;
	using FeaturesOk = Bit<3>;
	using NeedsReset = Bit<6>;
	using Failed = Bit<7>;
};
struct Address : driver::Reg<0x80, uint32_t, driver::Access::WriteOnly, 4, 10> {}; // of a queue
struct ConfigGeneration : Reg<0xFC, uint32_t> {};
inline constexpr uint32_t kConfig = 0x100;
} // namespace mmio

template <Platform P> class Transport
{
  public:
	using Registers = driver::Mmio<P, 0x200>;
	Transport() = default;
	explicit Transport(const Registers& r) : r_(r) {}

	// Status = 0, and 0 read back: the device has let go of all memory.
	Status reset() const
	{
		if (r_.template read<mmio::Magic>().word != kMagicValue ||
		    r_.template read<mmio::Version>().word != 2) {
			return Status::Unsupported;
		}
		r_.template write<mmio::State>(0U);
		return driver::poll_until<P>([&] { return r_.template read<mmio::State>().word == 0; },
		                             P::now() + kResetTime)
		           ? Status::Ok
				   : Status::TimedOut;
	}
	uint32_t device_id() const { return r_.template read<mmio::DeviceId>().word; }

	// After a reset. The features that both want; VERSION_1 is among them.
	Expected<uint64_t> begin(uint64_t wanted) const
	{
		r_.template update<mmio::State>([](auto& v) {
			v.template set<mmio::State::Acknowledge>(true);
			v.template set<mmio::State::Driver>(true);
		});
		uint64_t has = 0;
		for (uint32_t i = 0; i < 2; i++) {
			r_.template write<mmio::DeviceFeaturesSel>(i);
			has |= uint64_t{r_.template read<mmio::DeviceFeatures>().word} << (32 * i);
		}
		const uint64_t both = has & (wanted | kVersion1);
		if ((both & kVersion1) == 0) {
			return {Status::Unsupported, 0};
		}
		for (uint32_t i = 0; i < 2; i++) {
			r_.template write<mmio::DriverFeaturesSel>(i);
			r_.template write<mmio::DriverFeatures>(static_cast<uint32_t>(both >> (32 * i)));
		}
		r_.template update<mmio::State>(
		    [](auto& v) { v.template set<mmio::State::FeaturesOk>(true); });
		return {r_.template read<mmio::State>().template get<mmio::State::FeaturesOk>()
		            ? Status::Ok
					: Status::Unsupported,
		        both};
	}
	// 0: there is no such queue.
	uint32_t queue_max(uint32_t n) const
	{
		r_.template write<mmio::QueueSel>(n);
		return r_.template read<mmio::QueueReady>().word == 0
		           ? r_.template read<mmio::QueueNumMax>().word
				   : 0;
	}
	Status queue(uint32_t n, const Queue<P>& q) const
	{
		if (queue_max(n) < q.size()) {
			return Status::Unsupported;
		}
		r_.template write<mmio::QueueNum>(q.size());
		const uint64_t at[] = {q.descriptors(), 0, q.available(), 0, q.used()};
		for (uint32_t i = 0; i < 5; i += 2) { // 0x80, 0x90 and 0xA0
			r_.template write<mmio::Address>(static_cast<uint32_t>(at[i]), 2 * i);
			r_.template write<mmio::Address>(static_cast<uint32_t>(at[i] >> 32), 2 * i + 1);
		}
		r_.template write<mmio::QueueReady>(1U);
		return Status::Ok;
	}
	void start() const
	{
		r_.template update<mmio::State>(
		    [](auto& v) { v.template set<mmio::State::DriverOk>(true); });
	}
	void notify(uint32_t queue) const { r_.template write<mmio::QueueNotify>(queue); }
	// Why the line fired, and that is over in the device.
	driver::Value<mmio::InterruptStatus> interrupt() const
	{
		const auto why = r_.template read<mmio::InterruptStatus>();
		if (why.word != 0) {
			r_.template write<mmio::InterruptAck>(why.word);
		}
		return why;
	}
	// A field of the device's own part, or two words of one that may change under the reader.
	template <class W> W config(uint32_t offset) const
	{
		if constexpr (sizeof(W) == 8) {
			for (;;) {
				const uint32_t before = r_.template read<mmio::ConfigGeneration>().word;
				const uint64_t v = r_.template get<uint32_t>(mmio::kConfig + offset) |
				                   uint64_t{r_.template get<uint32_t>(mmio::kConfig + offset + 4)}
				                       << 32;
				if (r_.template read<mmio::ConfigGeneration>().word == before) {
					return v;
				}
			}
		} else {
			return r_.template get<W>(mmio::kConfig + offset);
		}
	}

  private:
	Registers r_;
};

} // namespace kaos::virtio
