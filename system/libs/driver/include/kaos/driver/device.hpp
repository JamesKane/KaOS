// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a driver knows of its device and may ask for it: the device block, the devicetree, the
// device_manager, and the drivers that this one needs (LLD-05.2 §4.6, LLD-05.8 §3.3).
#pragma once

#include <kaos/devices/block.h>
#include <kaos/devices/manager.h>
#include <kaos/devices/provider.h>
#include <kaos/driver/clients.hpp>
#include <kaos/driver/loop.hpp>
#include <kaos/driver/mmio.hpp>
#include <kaos/fdt/fdt.hpp>
#include <kaos/logclient/logclient.hpp>
#include <kaos/service/lock.hpp>
#include <kaos/service/text.hpp>

namespace kaos::driver {

class Part;

// Something that the device takes from another driver. One that the devicetree does not have is
// empty: its calls answer NotFound.
class Input
{
  public:
	Input() = default;
	Input(Part& part, const kaos_device_input* in) : part_(&part), in_(in) {}
	explicit operator bool() const { return in_ != nullptr; }
	const kaos_device_input* specifier() const { return in_; }

  protected:
	// A call with the item and `n` words after it. The reply's words are in service::me().words.
	Status call(uint64_t tag, const uint64_t* words, uint32_t n, kaos_handle_t give = 0) const;
	Expected<uint64_t> value(uint64_t tag, const uint64_t* words, uint32_t n) const;
	Part* part_ = nullptr;
	const kaos_device_input* in_ = nullptr;
};
class Clock : public Input
{
  public:
	using Input::Input;
	Expected<uint64_t> rate() const { return set_rate(0, 0); }
	// The highest there is of at most `highest` Hz.
	Expected<uint64_t> set_rate(uint64_t lowest, uint64_t highest) const;
	Status enable(bool on) const;
};
class Reset : public Input
{
  public:
	using Input::Input;
	Status hold() const;
	Status release() const;
};
class Regulator : public Input // a voltage, or a GPIO line that switches one
{
  public:
	using Input::Input;
	Expected<uint64_t> set_voltage(uint64_t lowest_uv, uint64_t highest_uv) const;
	Status enable(bool on) const;
};
class Pins // the settings of one state
{
  public:
	Pins() = default;
	Pins(Part& part, uint32_t property) : part_(&part), property_(property) {}
	Status apply() const;

  private:
	Part* part_ = nullptr;
	uint32_t property_ = 0;
};
class Gpio : public Input // 1 means active, whatever the level
{
  public:
	using Input::Input;
	Expected<uint64_t> get() const;
	Status set(bool active) const;
	Status input() const;
	Status output(bool active) const;
	// `f` in the loop, some time after an edge: it looks at the level. Once more too when the
	// driver of the lines has started again.
	Status events(Loop& loop, uint32_t edges, Call<> f) const;
};
class Field : public Input
{
  public:
	using Input::Input;
	// Changes the bits of `mask` in the word, or in the one after it; the word as it was.
	Expected<uint64_t> change(uint32_t mask, uint32_t to, bool next = false) const;
	Status unlock() const;
};
class I2c : public Input
{
  public:
	using Input::Input;
	Status transfer(std::span<const std::byte> write, std::span<std::byte> read) const;
};

struct Node { // to be published
	uint32_t device_class = 0, index = 0, access = 0;
	uint32_t instance = 0; // whose number the name has
	kstd::StrView leaf, vendor, model, serial;
};

class Part
{
  public:
	// Steps 1 and 2 of §4.6: the block, the tree, a badge for each feed.
	Status open();

	const kaos_device_header& header() const { return *block_; }
	std::span<const kaos_device_instance> instances() const { return instances_; }
	std::span<const kaos_device_range> ranges() const { return ranges_; }
	std::span<const kaos_device_line> lines() const { return lines_; }
	std::span<const kaos_device_stream> streams() const { return streams_; }
	std::span<const kaos_device_input> inputs() const { return inputs_; }
	const fdt::Blob& tree() const { return tree_; }

	// By their names in the devicetree, for one node of the part. An empty name: the first.
	Clock clock(kstd::StrView name = {}, uint32_t instance = 0);
	Reset reset(kstd::StrView name = {}, uint32_t instance = 0);
	Regulator regulator(kstd::StrView name, uint32_t instance = 0);
	Pins pins(kstd::StrView state, uint32_t instance = 0);
	Gpio gpio(kstd::StrView name = {}, uint32_t instance = 0);
	Field field(kstd::StrView property, uint32_t instance = 0);
	I2c i2c(uint32_t instance = 0);

	Expected<uint32_t> publish(const Node& n);   // n of its name
	Expected<uint64_t> withdraw(uint32_t index); // the last serial that was given out for it
	void log(uint32_t level, kstd::StrView text);

	// A call to a provider, with §4.6's rule for one that ends. `give` stays the caller's.
	Status call(uint32_t feed, uint64_t tag, const uint64_t* words, uint32_t n,
	            kaos_handle_t give = 0, uint32_t* reply_words = nullptr);
	// True while a request of a consumer's is served: then nothing waits for a provider.
	bool serving = false;

  private:
	friend class Pins;
	Status peer(uint32_t feed, kaos_handle_t& badge);
	Status renew(uint32_t feed, kaos_handle_t dead, kaos_handle_t& badge);
	const kaos_device_input* find(uint32_t instance, uint8_t kind, uint8_t kind2,
	                              kstd::StrView property, uint32_t index);
	uint32_t named(uint32_t instance, kstd::StrView names, kstd::StrView name);

	const kaos_device_header* block_ = nullptr;
	std::span<const kaos_device_instance> instances_;
	std::span<const kaos_device_range> ranges_;
	std::span<const kaos_device_line> lines_;
	std::span<const kaos_device_stream> streams_;
	std::span<const kaos_device_feed> feeds_;
	std::span<const kaos_device_input> inputs_;
	fdt::Blob tree_;
	kaos_handle_t manager_ = 0;
	service::Lock lock_; // of the two below
	kaos_handle_t peers_[8]{};
	log::Writer log_;
	service::Lock log_lock_;
};

template <Platform P> class Device : public Part
{
  public:
	P platform;
	Loop loop;
	Clients clients;
	kaos_handle_t endpoint = 0; // to mint badges on
	bool failed = false;

	// The device is beyond help: the driver ends with a failure, and the manager starts another.
	void fail()
	{
		failed = true;
		loop.stop();
	}

	// The node `index` is gone: `closed(Client&)` for each that had it open, and GONE to those that
	// come with a badge for it.
	template <class F> Status withdraw(uint8_t index, F&& closed)
	{
		const Expected<uint64_t> last = Part::withdraw(index);
		if (last) {
			clients.withdrawn(index, last.value, closed);
		}
		return last.status;
	}

	// Registers of a node of the part: its `range`th, as an Mmio of that many bytes.
	template <uint32_t Size>
	Status map(Mmio<P, Size>& out, uint32_t instance = 0, uint32_t range = 0)
	{
		const kaos_device_instance& i = instances()[instance];
		if (range >= i.ranges) {
			return Status::BadTree;
		}
		const Expected<uintptr_t> at = platform.window(i.first_range + range, Size);
		out = Mmio<P, Size>(at.value);
		return at.status;
	}
	Expected<typename P::Line> line(uint32_t instance = 0, uint32_t index = 0)
	{
		const kaos_device_instance& i = instances()[instance];
		return index < i.lines ? platform.line(i.first_line + index)
		                       : Expected<typename P::Line>{Status::NotFound, {}};
	}
	Expected<DmaRegion> dma(DmaKind kind, size_t bytes, DmaLimits limits = {},
	                        uint32_t instance = 0)
	{
		const uint16_t s = instances()[instance].stream;
		return s != KAOS_DEVICE_NO_STREAM ? platform.dma(s, kind, bytes, limits)
		                                  : Expected<DmaRegion>{Status::NotFound, {}};
	}
};

} // namespace kaos::driver
