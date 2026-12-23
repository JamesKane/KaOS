// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The table of a team's mappings that mmap made (LLD-10.1 §4.6): regions that do not overlap, in
// order of address, in a treap. It knows nothing of the kernel, so the host tests it. Its nodes
// are not from malloc, which maps memory itself: the user of the table gives it pages for them.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace kaos::root {

// A Memory that regions show parts of. It goes with the last of them.
struct Backing {
	uint64_t handle = 0;
	uint64_t regions = 0;
};

struct Region {
	uint64_t start = 0;
	uint64_t pages = 0;
	Backing* backing = nullptr;
	uint64_t first = 0;     // page of the backing
	uint32_t prot = 0;      // PROT_*; none: the hole lies here in place of the backing
	uint32_t weight = 0;    // the treap's
	Region* less = nullptr; // and its branches; `less` also links the free nodes
	Region* more = nullptr;

	static constexpr uint64_t kPage = 4096;
	uint64_t end() const { return start + pages * kPage; }
};

class Regions
{
  public:
	// Zeroed room for more nodes, or null. Never given back.
	using MorePages = void* (*)(uint64_t pages);
	constexpr explicit Regions(MorePages more) : more_(more) {}

	// Makes sure that the next operations have nodes: one operation takes four at most.
	bool reserve();

	Backing* add_backing(uint64_t handle);
	void add(uint64_t start, uint64_t pages, Backing* backing, uint64_t first, uint32_t prot);
	// The region with the lowest address that ends after `address`, or null.
	Region* at_or_after(uint64_t address) const;
	// Cuts regions so that none crosses `address`.
	void split(uint64_t address);
	// Takes a region out. Its backing's handle if that was the last to use it, else 0.
	uint64_t remove(Region* r);
	uint64_t count() const { return count_; }

  private:
	static void insert(Region*& root, Region* r);
	static Region* join(Region* low, Region* high);
	static void divide(Region* root, uint64_t start, Region*& low, Region*& high);

	MorePages more_;
	Region* root_ = nullptr;
	Region* free_regions_ = nullptr;
	Backing* free_backings_ = nullptr; // linked through `regions`
	uint32_t free_region_count_ = 0;
	uint32_t free_backing_count_ = 0;
	uint32_t weights_ = 0x9e3779b9;
	uint64_t count_ = 0;
};

} // namespace kaos::root
