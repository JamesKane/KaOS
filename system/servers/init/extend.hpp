// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The volume's part of the service table, when another takes its place (LLD-03.2 §4.5): each
// service keeps its slot, which is its number for everybody, and an entry without a name is a free
// one. Pure: `init` asks which services must end first, and then makes the table.
#pragma once

#include <kaos/servicetable/servicetable.hpp>

namespace kaos::init {

using servicetable::Entry;
using servicetable::kServicesMax;

class Extension
{
  public:
	// `next` begins with the same `boot` entries as `now`; its others are numbered as they were
	// read. Afterwards slot(j) is where next[j] goes, and every number in `next` is a slot.
	void plan(const Entry* now, uint32_t boot, Entry* next, uint32_t next_count)
	{
		uint64_t taken = 0;
		count_ = next_count;
		for (uint32_t j = 0; j < next_count; j++) {
			slot_[j] = j < boot ? j : kFree;
			for (uint32_t i = boot; j >= boot && i < kServicesMax; i++) {
				if (now[i].name.size() != 0 && now[i].name == next[j].name) {
					slot_[j] = i;
				}
			}
			taken |= slot_[j] != kFree ? uint64_t{1} << slot_[j] : 0;
		}
		// The place of one that ends too: the table is made when all of those have ended.
		uint32_t free = boot;
		for (uint32_t j = boot; j < next_count; j++) {
			while (slot_[j] == kFree && (taken >> free & 1) != 0) {
				free++;
			}
			if (slot_[j] == kFree) {
				slot_[j] = free;
				taken |= uint64_t{1} << free;
			}
		}
		for (uint32_t j = boot; j < next_count; j++) {
			next[j].needs = moved(next[j].needs);
			next[j].uses = moved(next[j].uses);
		}
	}
	uint32_t slot(uint32_t j) const { return slot_[j]; }

	// Whether the service in slot `i` goes on as it is.
	bool stays(const Entry* now, uint32_t i, const Entry* next) const
	{
		for (uint32_t j = 0; j < count_; j++) {
			if (slot_[j] == i) {
				return same(now[i], next[j]);
			}
		}
		return false;
	}

	static bool same(const Entry& a, const Entry& b)
	{
		if (a.arg_count != b.arg_count) {
			return false;
		}
		for (uint32_t n = 0; n < a.arg_count; n++) {
			if (!(a.args[n] == b.args[n])) {
				return false;
			}
		}
		const auto amount = [](const servicetable::Amount& x, const servicetable::Amount& y) {
			return x.value == y.value && x.percent == y.percent;
		};
		return a.name == b.name && a.image == b.image && a.signature == b.signature &&
		       a.needs == b.needs && a.uses == b.uses && a.authority == b.authority &&
		       a.may_give == b.may_give && a.grants == b.grants && a.ready == b.ready &&
		       a.stop == b.stop && amount(a.reserve, b.reserve) && amount(a.limit, b.limit) &&
		       a.objects == b.objects && a.origin == b.origin && a.policy == b.policy &&
		       a.endpoint == b.endpoint && a.faults == b.faults && a.profile == b.profile;
	}

  private:
	static constexpr uint32_t kFree = ~uint32_t{0};
	uint64_t moved(uint64_t bits) const
	{
		uint64_t out = 0;
		for (uint32_t j = 0; j < count_; j++) {
			out |= (bits >> j & 1) != 0 ? uint64_t{1} << slot_[j] : 0;
		}
		return out;
	}
	uint32_t slot_[kServicesMax]{};
	uint32_t count_ = 0;
};

} // namespace kaos::init
