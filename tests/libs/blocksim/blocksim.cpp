// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "blocksim.hpp"

#include <algorithm>
#include <cstring>
#include <set>

namespace kaos::test {

using kfs::BlockRequest;

BlockSim::BlockSim(const SimOptions& options)
    : options_(options), image_(options.units * options.unit), rng_(options.seed)
{
}

BlockSim::BlockSim(const SimOptions& options, std::vector<u8> image)
    : options_(options), image_(std::move(image)), rng_(options.seed)
{
	options_.units = image_.size() / options_.unit;
}

kfs::BlockInfo BlockSim::info() const
{
	return {.units = options_.units,
	        .unit = options_.unit,
	        .cache = options_.cache,
	        .fua = options_.fua,
	        .discard = false};
}

bool BlockSim::submit(const BlockRequest& r)
{
	if (pending_.size() >= options_.depth) {
		return false;
	}
	if (r.op == BlockRequest::Write) {
		writes_++;
		bool worn = false;
		for (const auto& [from, to] : spoiled_) {
			worn = worn || (r.first < to && from < r.first + r.units);
		}
		worn_[r.id] = worn;
		const bool fails = writes_ == fail_write_ || worn;
		failing_[r.id] = fails;
		if (!fails) {
			run_.contents.emplace_back(r.data, r.data + std::size_t{r.units} * options_.unit);
			run_.events.push_back({.kind = Event::Write,
			                       .fua = r.fua && options_.fua,
			                       .id = r.id,
			                       .first = r.first,
			                       .units = r.units,
			                       .data = u32(run_.contents.size() - 1),
			                       .mark = 0});
			std::memcpy(image_.data() + r.first * options_.unit, r.data,
			            std::size_t{r.units} * options_.unit);
		}
	} else if (r.op == BlockRequest::Flush) {
		flushes_++;
		const bool fails = flushes_ == fail_flush_;
		failing_[r.id] = fails;
		if (!fails && !lie_) {
			run_.events.push_back({.kind = Event::Flush,
			                       .fua = false,
			                       .id = r.id,
			                       .first = 0,
			                       .units = 0,
			                       .data = 0,
			                       .mark = 0});
		}
	}
	pending_.push_back(r);
	return true;
}

bool BlockSim::next(kfs::BlockCompletion& out)
{
	if (pending_.empty()) {
		return false;
	}
	const std::size_t at = options_.in_order ? 0 : rng_() % pending_.size();
	const BlockRequest r = pending_[at];
	pending_.erase(pending_.begin() + std::ptrdiff_t(at));
	out = {.id = r.id, .ok = true, .medium = false};
	const bool fails = failing_.contains(r.id) && failing_[r.id];
	failing_.erase(r.id);
	if (fails) {
		out.ok = false;
		out.medium = (medium_ || worn_[r.id]) && r.op == BlockRequest::Write;
		return true;
	}
	if (r.op == BlockRequest::Read) {
		std::memcpy(r.data, image_.data() + r.first * options_.unit,
		            std::size_t{r.units} * options_.unit);
	} else if (r.op == BlockRequest::Write) {
		run_.events.push_back({.kind = Event::WriteDone,
		                       .fua = r.fua && options_.fua,
		                       .id = r.id,
		                       .first = r.first,
		                       .units = r.units,
		                       .data = 0,
		                       .mark = 0});
	} else if (r.op == BlockRequest::Flush && !lie_) {
		run_.events.push_back({.kind = Event::FlushDone,
		                       .fua = false,
		                       .id = r.id,
		                       .first = 0,
		                       .units = 0,
		                       .data = 0,
		                       .mark = 0});
	}
	return true;
}

void BlockSim::mark(u64 what)
{
	run_.events.push_back({.kind = Event::Mark,
	                       .fua = false,
	                       .id = 0,
	                       .first = 0,
	                       .units = 0,
	                       .data = 0,
	                       .mark = what});
}

void DiskState::read(u64 unit, u32 units, u8* to) const
{
	for (u32 i = 0; i < units; i++) {
		const auto it = over_.find(unit + i);
		std::memcpy(to + std::size_t{i} * unit_,
		            it != over_.end() ? it->second : base_->data() + (unit + i) * unit_, unit_);
	}
}

std::vector<u8> DiskState::image() const
{
	std::vector<u8> out = *base_;
	for (const auto& [unit, bytes] : over_) {
		std::memcpy(out.data() + unit * unit_, bytes, unit_);
	}
	return out;
}

void for_each_state(const std::vector<u8>& start, const CrashRun& run, const CutOptions& options,
                    const std::function<bool(const DiskState&)>& visit)
{
	struct W {
		const Event* e;
		std::size_t done = SIZE_MAX; // the place of its WriteDone
		bool durable = false;
	};
	const std::vector<Event>& ev = run.events;
	std::unordered_map<u32, std::size_t> by_id;
	std::vector<W> writes;
	for (std::size_t i = 0; i < ev.size(); i++) {
		if (ev[i].kind == Event::Write) {
			by_id[ev[i].id] = writes.size();
			writes.push_back({.e = &ev[i]});
		} else if (ev[i].kind == Event::WriteDone) {
			writes[by_id[ev[i].id]].done = i;
		}
	}
	// The durable part: the start, then durable writes in the order of their completion. A
	// write that becomes durable late must not cover one that completed after it.
	std::vector<u8> base = start;
	std::vector<std::size_t> owner(start.size() / options.unit, 0); // completion place + 1
	const auto settle = [&](W& w) {
		w.durable = true;
		const u8* data = run.contents[w.e->data].data();
		for (u32 u = 0; u < w.e->units; u++) {
			if (owner[w.e->first + u] <= w.done) {
				owner[w.e->first + u] = w.done + 1;
				std::memcpy(base.data() + (w.e->first + u) * options.unit,
				            data + std::size_t{u} * options.unit, options.unit);
			}
		}
	};
	constexpr std::size_t kAllNamed = SIZE_MAX - 1;
#if defined(KAOS_BLOCKSIM_FLAW_PREFIX)
	const bool prefix_only = true; // the control: loose writes are there only in their order
#else
	const bool prefix_only = options.prefix_only;
#endif
	std::mt19937_64 rng(options.seed);
	std::set<u64> seen;
	std::unordered_map<u32, std::size_t> flush_at; // id: the place of its Flush
	std::vector<std::size_t> sent;                 // writes sent so far, by index
	u64 last_mark = 0, epoch = 0;
	bool stop = false;

	const auto emit = [&](std::size_t cut, const std::vector<std::size_t>& loose,
	                      const std::vector<bool>& there, std::size_t torn, unsigned tearing) {
		DiskState s;
		s.cut = cut;
		s.base_ = &base;
		s.unit_ = options.unit;
		s.last_mark = last_mark;
		u64 digest = (epoch + 1) * 0x9E3779B97F4A7C15;
		std::vector<u8> scratch;
		for (std::size_t i = 0; i < loose.size(); i++) {
			if (!there[i]) {
				continue;
			}
			const W& w = writes[loose[i]];
			const u8* data = run.contents[w.e->data].data();
			s.choice += (s.choice.empty() ? "" : ",") + std::to_string(w.e->first);
			for (u32 u = 0; u < w.e->units; u++) {
				bool unit_there = true;
				const bool tear = i == torn || (torn == kAllNamed && options.tear_too &&
				                                options.tear_too(*w.e) && w.e->units > 1);
				if (tear) {
					// Any subset of its units may be there: the first half, the second, a random
					// one.
					unit_there = tearing == 0   ? u < w.e->units / 2
					             : tearing == 1 ? u >= w.e->units / 2
					                            : (rng() & 1) != 0;
				}
				if (unit_there) {
					s.over_[w.e->first + u] = data + std::size_t{u} * options.unit;
					digest = (digest ^ (w.e->first + u + 1)) * 0x100000001B3;
					digest = (digest ^ (u64{w.e->data} << 20 | u)) * 0x9E3779B97F4A7C15;
					digest ^= digest >> 29;
				}
			}
			if (i == torn || (torn == kAllNamed && options.tear_too && options.tear_too(*w.e))) {
				s.choice += "~" + std::to_string(tearing);
			}
		}
		if (!seen.insert(digest).second) {
			return;
		}
		if (!visit(s)) {
			stop = true;
		}
	};

	for (std::size_t k = 0; k <= ev.size() && !stop; k++) {
		// The state before event k. It is new if the event before changed what is durable or loose.
		bool changed = k == 0;
		if (k > 0) {
			const Event& e = ev[k - 1];
			if (e.kind == Event::Write) {
				sent.push_back(by_id[e.id]);
				changed = true;
			} else if (e.kind == Event::WriteDone) {
				W& w = writes[by_id[e.id]];
				if (e.fua || !options.cache) {
					settle(w);
					epoch++;
					changed = true;
				}
			} else if (e.kind == Event::Flush) {
				flush_at[e.id] = k - 1;
			} else if (e.kind == Event::FlushDone) {
				const std::size_t from = flush_at[e.id];
				std::vector<W*> now;
				for (const std::size_t i : sent) {
					if (!writes[i].durable && writes[i].done < from) {
						now.push_back(&writes[i]);
					}
				}
				std::sort(now.begin(), now.end(),
				          [](const W* a, const W* b) { return a->done < b->done; });
				for (W* w : now) {
					settle(*w);
				}
				epoch++;
				changed = true;
			} else if (e.kind == Event::Mark) {
				last_mark = e.mark;
				changed = true; // the oracle's expectation changed, though the disk did not
				seen.clear();
			}
		}
		if (!changed) {
			continue;
		}
		std::vector<std::size_t> loose;
		for (const std::size_t i : sent) {
			if (!writes[i].durable) {
				loose.push_back(i);
			}
		}
		const std::size_t n = loose.size();
		std::vector<std::vector<bool>> choices;
		if (prefix_only) {
			for (std::size_t i = 0; i <= n; i++) {
				std::vector<bool> c(n, false);
				std::fill(c.begin(), c.begin() + std::ptrdiff_t(i), true);
				choices.push_back(c);
			}
		} else if (n <= options.all_subsets) {
			for (u64 bits = 0; bits < (u64{1} << n); bits++) {
				std::vector<bool> c(n);
				for (std::size_t i = 0; i < n; i++) {
					c[i] = ((bits >> i) & 1) != 0;
				}
				choices.push_back(c);
			}
		} else {
			choices.emplace_back(n, false);
			choices.emplace_back(n, true);
			for (std::size_t i = 0; i < n; i++) {
				std::vector<bool> one(n, false), but(n, true), first(n, false);
				one[i] = true;
				but[i] = false;
				std::fill(first.begin(), first.begin() + std::ptrdiff_t(i), true);
				choices.push_back(one);
				choices.push_back(but);
				choices.push_back(first);
			}
			for (unsigned i = 0; i < options.sampled; i++) {
				std::vector<bool> c(n);
				for (std::size_t j = 0; j < n; j++) {
					c[j] = (rng() & 1) != 0;
				}
				choices.push_back(c);
			}
		}
		for (const std::vector<bool>& c : choices) {
			if (stop) {
				break;
			}
			emit(k, loose, c, SIZE_MAX, 0);
			if (prefix_only) {
				continue;
			}
			// Torn: the last write of the choice, and those that the test named.
			std::size_t last = SIZE_MAX;
			for (std::size_t i = 0; i < n; i++) {
				if (c[i]) {
					last = i;
				}
			}
			// All that the test named at once: two slots of a superblock are written together.
			std::size_t named_there = 0;
			for (std::size_t i = 0; i < n; i++) {
				named_there +=
				    c[i] && options.tear_too && options.tear_too(*writes[loose[i]].e) ? 1 : 0;
			}
			for (unsigned t = 0; named_there > 1 && t < options.tearings && !stop; t++) {
				emit(k, loose, c, kAllNamed, t);
			}
			for (std::size_t i = 0; i < n && !stop; i++) {
				const bool named =
				    c[i] && options.tear_too && options.tear_too(*writes[loose[i]].e);
				if ((i == last || named) && writes[loose[i]].e->units > 1) {
					for (unsigned t = 0; t < options.tearings && !stop; t++) {
						emit(k, loose, c, i, t);
					}
				}
			}
		}
	}
}

bool StateDisk::submit(const BlockRequest& r)
{
	requests_++;
	const u32 unit = state_.unit();
	if (r.op == BlockRequest::Read) {
		read(r.first, r.units, r.data);
	} else if (r.op == BlockRequest::Write) {
		for (u32 u = 0; u < r.units; u++) {
			written_[r.first + u].assign(r.data + std::size_t{u} * unit,
			                             r.data + std::size_t{u + 1} * unit);
		}
	}
	done_.push_back(r.id);
	return true;
}

bool StateDisk::next(kfs::BlockCompletion& out)
{
	if (done_.empty()) {
		return false;
	}
	out = {.id = done_.front(), .ok = true, .medium = false};
	done_.pop_front();
	return true;
}

void StateDisk::read(u64 first, u32 units, u8* to) const
{
	const u32 unit = state_.unit();
	for (u32 u = 0; u < units; u++) {
		const auto it = written_.find(first + u);
		if (it != written_.end()) {
			std::memcpy(to + std::size_t{u} * unit, it->second.data(), unit);
		} else {
			state_.read(first + u, 1, to + std::size_t{u} * unit);
		}
	}
}

} // namespace kaos::test
