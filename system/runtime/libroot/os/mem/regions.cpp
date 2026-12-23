// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors

#include "regions.hpp"

namespace kaos::root {

bool Regions::reserve()
{
	constexpr uint32_t kNeed = 4;
	if (free_region_count_ < kNeed) {
		auto* const r = static_cast<Region*>(more_(1));
		if (r == nullptr) {
			return false;
		}
		for (uint32_t i = 0; i < Region::kPage / sizeof(Region); i++) {
			r[i] = {};
			r[i].less = free_regions_;
			free_regions_ = &r[i];
			free_region_count_++;
		}
	}
	if (free_backing_count_ < kNeed) {
		auto* const b = static_cast<Backing*>(more_(1));
		if (b == nullptr) {
			return false;
		}
		for (uint32_t i = 0; i < Region::kPage / sizeof(Backing); i++) {
			b[i].regions = reinterpret_cast<uint64_t>(free_backings_);
			free_backings_ = &b[i];
			free_backing_count_++;
		}
	}
	return true;
}

Backing* Regions::add_backing(uint64_t handle)
{
	Backing* const b = free_backings_;
	free_backings_ = reinterpret_cast<Backing*>(b->regions);
	free_backing_count_--;
	*b = {.handle = handle, .regions = 0};
	return b;
}

void Regions::add(uint64_t start, uint64_t pages, Backing* backing, uint64_t first, uint32_t prot)
{
	Region* const r = free_regions_;
	free_regions_ = r->less;
	free_region_count_--;
	// xorshift: the weights need only be unlike the addresses.
	weights_ ^= weights_ << 13;
	weights_ ^= weights_ >> 17;
	weights_ ^= weights_ << 5;
	*r = {.start = start,
	      .pages = pages,
	      .backing = backing,
	      .first = first,
	      .prot = prot,
	      .weight = weights_};
	backing->regions++;
	count_++;
	insert(root_, r);
}

// Regions below `start` to `low`, the others to `high`.
void Regions::divide(Region* root, uint64_t start, Region*& low, Region*& high)
{
	Region **l = &low, **h = &high;
	while (root != nullptr) {
		if (root->start < start) {
			*l = root;
			l = &root->more;
			root = root->more;
		} else {
			*h = root;
			h = &root->less;
			root = root->less;
		}
	}
	*l = *h = nullptr;
}

Region* Regions::join(Region* low, Region* high)
{
	Region* root = nullptr;
	Region** at = &root;
	while (low != nullptr && high != nullptr) {
		if (low->weight > high->weight) {
			*at = low;
			at = &low->more;
			low = low->more;
		} else {
			*at = high;
			at = &high->less;
			high = high->less;
		}
	}
	*at = low != nullptr ? low : high;
	return root;
}

void Regions::insert(Region*& root, Region* r)
{
	Region** at = &root;
	while (*at != nullptr && (*at)->weight >= r->weight) {
		at = r->start < (*at)->start ? &(*at)->less : &(*at)->more;
	}
	Region* const below = *at;
	*at = r;
	divide(below, r->start, r->less, r->more);
}

Region* Regions::at_or_after(uint64_t address) const
{
	Region* best = nullptr;
	for (Region* r = root_; r != nullptr;) {
		if (r->end() > address) {
			best = r;
			r = r->less;
		} else {
			r = r->more;
		}
	}
	return best;
}

void Regions::split(uint64_t address)
{
	Region* const r = at_or_after(address);
	if (r == nullptr || r->start >= address) {
		return;
	}
	const uint64_t keep = (address - r->start) / Region::kPage;
	const uint64_t rest = r->pages - keep;
	r->pages = keep;
	add(address, rest, r->backing, r->first + keep, r->prot);
}

uint64_t Regions::remove(Region* r)
{
	Region** at = &root_;
	while (*at != r) {
		at = r->start < (*at)->start ? &(*at)->less : &(*at)->more;
	}
	*at = join(r->less, r->more);
	Backing* const b = r->backing;
	*r = {};
	r->less = free_regions_;
	free_regions_ = r;
	free_region_count_++;
	count_--;
	if (--b->regions != 0) {
		return 0;
	}
	const uint64_t handle = b->handle;
	*b = {.handle = 0, .regions = reinterpret_cast<uint64_t>(free_backings_)};
	free_backings_ = b;
	free_backing_count_++;
	return handle;
}

} // namespace kaos::root
