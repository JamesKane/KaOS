// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The devices of a machine (LLD-05.1 §4.1 to §4.4): a devicetree and the driver table become parts,
// each one driver's, with what each needs of others, and an order in which they may start. No calls
// and no heap, so it runs on a host over any blob.
#pragma once

#include <kaos/abi/hw.h>
#include <kaos/devices/block.h>
#include <kaos/devices/manager.h>
#include <kaos/drivertable/drivertable.hpp>
#include <kaos/fdt/fdt.hpp>
#include <kaos/service/text.hpp>
#include <span>

namespace kaos::devices {

inline constexpr uint32_t kTreeNodesMax = 4096, kPartNodesMax = 16, kFeedsMax = 8;
inline constexpr uint32_t kNone = ~uint32_t{0};

enum class State : uint8_t {
	Waiting = KAOS_PART_WAITING,
	NoDriver = KAOS_PART_NO_DRIVER,
	Disabled = KAOS_PART_DISABLED,
	Stuck = KAOS_PART_STUCK,
	Feeding = KAOS_PART_FEEDING,
	Starting = KAOS_PART_STARTING,
	Adopting = KAOS_PART_ADOPTING,
	Running = KAOS_PART_RUNNING,
	Cleaning = KAOS_PART_CLEANING,
	Stopping = KAOS_PART_STOPPING,
	Failed = KAOS_PART_FAILED,
};

// One device's driver-to-be, or several devices that share one.
struct Part {
	uint32_t driver = kNone; // in the table
	State state = State::Waiting;
	uint8_t why = 0;          // KAOS_WHY_*, if Failed or Stuck
	uint32_t culprit = kNone; // Stuck: the provider's node
	uint32_t first_feed = 0;  // its feeds' numbers follow each other
	std::span<const kaos_device_instance> instances;
	std::span<const kaos_device_range> ranges;
	std::span<const kaos_device_line> lines;
	std::span<const kaos_device_stream> streams;
	std::span<const kaos_device_feed> feeds;
	std::span<const kaos_device_input> inputs;
	std::span<const uint32_t> providers; // a part for each feed, or kNone
	kaos_lease_spec spec{};
	// Has it registers, a line or DMA? If not, it has no lease.
	bool leases() const { return spec.mmio[0].pages != 0 || spec.wires[0].count != 0; }
};

enum class GraphError : uint8_t { Ok, BadTree, TooManyNodes, NoMemory };

class Graph
{
  public:
	// The device behind a virtio-mmio page: its id, 0 for an empty slot (§4.2).
	struct ProbeVirtio {
		uint32_t (*look)(void* context, uint64_t page) = nullptr;
		void* context = nullptr;
	};
	// Bytes that build() needs; of zeros, at 8-byte alignment.
	static size_t space(const fdt::Blob& tree);
	// `tree` is a valid one. It, the table and the memory stay as long as the graph.
	GraphError build(const fdt::Blob& tree, const drivertable::DriverTable& table,
	                 ProbeVirtio virtio, std::span<std::byte> memory);

	uint32_t parts() const { return part_count_; }
	const Part& part(uint32_t i) const { return parts_[i]; }
	// Works out again who can never run. A part leaves Failed and Stuck never.
	void set(uint32_t part, State state, uint8_t why = 0);
	// The next part above `after` (kNone: the first) that waits, with every provider running.
	uint32_t next_ready(uint32_t after) const;
	// Every disk's part, with all that it needs, runs or never will.
	bool storage_settled() const;
	// Does a part that runs or is about to take something from `part`?
	bool needed(uint32_t part, bool (*counts)(State)) const;

	// The part that has the feed of that number, and the feed's index in it.
	uint32_t feed_owner(uint32_t number, uint32_t& index) const;
	uint32_t feeds() const { return feed_count_; }

	// The nodes that are no part's: with a `compatible`, and NoDriver or Disabled. `i` counts all
	// nodes of the tree; the next one from `i` on, or kNone.
	uint32_t next_other(uint32_t i, State& state) const;
	uint32_t offset(uint32_t i) const { return nodes_[i].at; }
	// The part and instance with that device id, for the list of trusted drivers.
	uint32_t find_stream(uint64_t id, uint32_t& instance) const;
	// The tree path of the node at `at`; its front is cut if it does not fit.
	void path(uint32_t at, service::Text& out) const;
	// The block of §3.5: its size, or 0 if `out` is too small.
	size_t block(uint32_t part, uint32_t start_number, std::span<std::byte> out) const;

  private:
	class Maker;
	struct Node {
		uint32_t at, parent, phandle; // `parent`: an index, kNone for the root's
		uint32_t driver, part;
		uint32_t virtio; // the id of what is behind it
		uint16_t instance, number;
		uint8_t match;
		bool okay, compatible;
	};
	uint32_t index_of(uint32_t at) const; // the node there, or kNone
	void work_out();

	const fdt::Blob* tree_ = nullptr;
	const drivertable::DriverTable* table_ = nullptr;
	Node* nodes_ = nullptr;
	Part* parts_ = nullptr;
	uint32_t node_count_ = 0, part_count_ = 0, feed_count_ = 0;
};

const char* why_text(uint8_t why);

} // namespace kaos::devices
