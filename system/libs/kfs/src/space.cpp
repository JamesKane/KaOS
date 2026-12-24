// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.4 §4.5, §4.7, §4.8: free space. `tree_free_` is what the next Space tree will say;
// `usable_` is the part that may be written now. What a transaction frees waits in `grace_`
// until the transaction after it is durable.
#include "internal.hpp"

#include <algorithm>

namespace kaos::kfs {

void RunSet::add(Run r)
{
	if (r.blocks == 0) {
		return;
	}
	blocks_ += r.blocks;
	auto next = runs_.lower_bound(r.at);
	if (next != runs_.begin()) {
		auto before = std::prev(next);
		if (before->first + before->second == r.at) {
			r.at = before->first;
			r.blocks += before->second;
			runs_.erase(before);
		}
	}
	if (next != runs_.end() && r.at + r.blocks == next->first) {
		r.blocks += next->second;
		runs_.erase(next);
	}
	runs_[r.at] = r.blocks;
}

bool RunSet::contains(Run r) const
{
	auto it = runs_.upper_bound(r.at);
	if (it == runs_.begin()) {
		return false;
	}
	--it;
	return r.at + r.blocks <= it->first + it->second;
}

bool RunSet::remove(Run r)
{
	if (r.blocks == 0) {
		return true;
	}
	auto it = runs_.upper_bound(r.at);
	if (it == runs_.begin()) {
		return false;
	}
	--it;
	const u64 at = it->first, end = it->first + it->second;
	if (r.at + r.blocks > end) {
		return false;
	}
	runs_.erase(it);
	if (at < r.at) {
		runs_[at] = r.at - at;
	}
	if (r.at + r.blocks < end) {
		runs_[r.at + r.blocks] = end - (r.at + r.blocks);
	}
	blocks_ -= r.blocks;
	return true;
}

bool RunSet::pick(u64 goal, u64 want, Run& out) const
{
	if (runs_.empty()) {
		return false;
	}
	// The run that the goal is in, from the goal on.
	auto it = runs_.upper_bound(goal);
	if (it != runs_.begin()) {
		const auto before = std::prev(it);
		if (goal < before->first + before->second) {
			const u64 there = before->first + before->second - goal;
			if (there >= want || there >= 256) {
				out = {.at = goal, .blocks = std::min(there, want)};
				return true;
			}
		}
	}
	// Else the first that is long enough, going round from the goal; else the longest seen.
	Run best{};
	std::size_t looked = 0;
	for (std::size_t i = 0; i < runs_.size() && looked < 4096; i++, looked++) {
		if (it == runs_.end()) {
			it = runs_.begin();
		}
		if (it->second >= want) {
			out = {.at = it->first, .blocks = want};
			return true;
		}
		if (it->second > best.blocks) {
			best = {.at = it->first, .blocks = it->second};
		}
		++it;
	}
	out = best;
	return best.blocks != 0;
}

void Engine::touch(Run r)
{
	if (r.blocks == 0) {
		return;
	}
	const unsigned shift = vol_.sb.group_shift;
	for (u64 g = r.at >> shift; g <= (r.at + r.blocks - 1) >> shift; g++) {
		touched_.insert(u32(g));
	}
}

bool Engine::allocate(u64 goal, u64 want, Run& out)
{
	if (!usable_.pick(goal % vol_.sb.blocks, want, out)) {
		return false;
	}
	usable_.remove(out);
	tree_free_.remove(out);
	touch(out);
	return true;
}

void Engine::release_run(Run r)
{
	tree_free_.add(r);
	freed_->push_back(r);
	touch(r);
#if defined(KAOS_KFS_FLAW_FREE_EARLY)
	// The control: used again at once, before anybody knows that the old tree is gone.
	usable_.add(r);
	hint_.clear();
	hint_[0] = r.at;
#endif
}

void Engine::resolve_dead()
{
	std::vector<Ref> dead;
	dead.swap(*dead_);
	const u64 nb = vol_.sb.node_blocks();
	for (const Ref& n : dead) {
#if defined(KAOS_KFS_FLAW_LEAK)
		if (n->level == 0) {
			continue; // the control: the places of old leaves are never free again
		}
#endif
		if (n->disk.null()) {
			continue; // it never had a place
		}
		release_run({.at = n->disk.at[0], .blocks = nb});
		if (vol_.sb.copies == 2) {
			release_run({.at = n->disk.at[1], .blocks = nb});
		}
	}
}

u64 Engine::reserve_blocks() const
{
	return std::clamp<u64>(vol_.sb.blocks / 32, (16 * kMiB) / kBlock, (4096 * kMiB) / kBlock);
}

bool Engine::room(std::size_t puts, u64 data, bool freeing)
{
	if (formatting_) {
		return true;
	}
	const u64 count = dirty_nodes_ + puts * (height(nodes()) + 2);
	const u64 need =
	    count * vol_.sb.node_blocks() * vol_.sb.copies + unplaced_ + mapped_blocks_ + data;
#if defined(KAOS_KFS_FLAW_NO_RESERVE)
	(void)freeing;
	return need <= usable_.blocks();
#else
	return need + (freeing ? reserve_blocks() / 4 : reserve_blocks()) <= usable_.blocks();
#endif
}

// A dirty node and those below it get their places and go to the disk, the children first, so
// that the parent's pointer has their checksums. `from`: the places kept for Space and Root.
bool Engine::write_node(const Ref& n, RunSet* from)
{
	if (!n->disk.null()) {
		return true;
	}
	for (Node::Entry& e : n->e) {
		if (e.child) {
			if (!write_node(e.child, from)) {
				return false;
			}
			e.ptr = e.child->disk;
		}
	}
	const u64 nb = vol_.sb.node_blocks();
	Pointer p{};
	p.level = n->level;
	p.txn = owner_;
	for (unsigned c = 0; c < vol_.sb.copies; c++) {
		Run r{};
		RunSet& set = from != nullptr ? from[c] : usable_;
		// The second copy half a volume away.
		const u64 goal = (hint_[0] + c * (vol_.sb.blocks / 2)) % vol_.sb.blocks;
		if (from != nullptr || !set.pick(goal, nb, r) || r.blocks < nb) {
			r = {};
			for (const auto& [at, blocks] : set.runs()) {
				if (blocks >= nb) {
					r = {.at = at, .blocks = nb};
					break;
				}
			}
			if (r.blocks == 0) {
				return false;
			}
		}
		set.remove(r);
		if (from == nullptr) {
			tree_free_.remove(r);
			touch(r);
			if (c == 0) {
				hint_[0] = r.at + nb;
			}
		}
		p.at[c] = r.at;
	}
	std::vector<u8> bytes(vol_.sb.node_size());
	serialize(*n, bytes);
	NodeEditor(bytes).seal(owner_, p.at[0], vol_.sb.uuid);
	sum_of(vol_.sb.checksum, bytes, p.sum);
	n->disk = p;
	for (unsigned c = 0; c < vol_.sb.copies; c++) {
		Io io{.kind = Io::Write,
		      .buffer = bytes,
		      .ptr = {},
		      .tree = 0,
		      .at = p.at[c],
		      .low = {},
		      .high = {},
		      .copy = c};
		send(BlockRequest::Write, p.at[c], nb, std::move(io));
		writes_open_++;
	}
	return true;
}

bool Engine::write_tree(Tree& t, RunSet* from, u64* /*next*/)
{
	if (!t.root) {
		return true;
	}
	if (!write_node(t.root, from)) {
		return false;
	}
	t.ptr = t.root->disk;
	return true;
}

// The free runs of one group as the Space tree has them, made equal to tree_free_, each run cut
// at the group's ends; and the group's summary.
bool Engine::space_group(u32 group)
{
	const unsigned shift = vol_.sb.group_shift;
	const u64 start = u64{group} << shift,
	          end = std::min(start + (u64{1} << shift), vol_.sb.blocks);
	std::vector<Run> want, have;
	auto it = tree_free_.runs().upper_bound(start);
	if (it != tree_free_.runs().begin()) {
		--it;
	}
	u64 free = 0, longest = 0;
	for (; it != tree_free_.runs().end() && it->first < end; ++it) {
		const u64 a = std::max(it->first, start), b = std::min(it->first + it->second, end);
		if (a < b) {
			want.push_back({.at = a, .blocks = b - a});
			free += b - a;
			longest = std::max(longest, b - a);
		}
	}
	std::string key, value;
	KeyBuf from = free_key(start);
	for (bool inclusive = true; next(space_tree_, from, inclusive, key, value); inclusive = false) {
		if (key.size() != 9 || key[0] != 1 || be64_at(K(key), 1) >= end) {
			break;
		}
		have.push_back({.at = be64_at(K(key), 1), .blocks = as<u64>(value)});
		from = free_key(have.back().at);
	}
	std::size_t w = 0;
	for (const Run& h : have) {
		while (w < want.size() && want[w].at < h.at) {
			put(space_tree_, free_key(want[w].at), K(raw(want[w].blocks)));
			w++;
		}
		if (w < want.size() && want[w].at == h.at) {
			if (want[w].blocks != h.blocks) {
				put(space_tree_, free_key(h.at), K(raw(want[w].blocks)));
			}
			w++;
		} else {
			erase(space_tree_, free_key(h.at));
		}
	}
	for (; w < want.size(); w++) {
		put(space_tree_, free_key(want[w].at), K(raw(want[w].blocks)));
	}
	const GroupSummary summary{.free = free, .longest = longest};
	const std::string* old = get(space_tree_, group_key(group));
	if (old == nullptr || *old != raw(summary)) {
		put(space_tree_, group_key(group), K(raw(summary)));
	}
	return true;
}

// LLD-06.4 §4.5: the Space tree stores its own nodes' places. Places for the new nodes of Space
// and Root are taken first, then everything is entered, and that is repeated until taking them
// changes nothing more. So nothing is left over, and `spare` stays empty.
bool Engine::space_commit()
{
	const u64 nb = vol_.sb.node_blocks();
	RunSet* keep = keep_;
	keep[0].clear();
	keep[1].clear();
	// The scrub found a bad copy on the way to these keys: the way is written again.
	for (const std::string& key : space_heal_) {
		if (const std::string* value = get(space_tree_, K(key)); value != nullptr) {
			const std::string same = *value;
			put(space_tree_, K(key), K(same));
		}
	}
	space_heal_.clear();
	for (unsigned round = 0;; round++) {
		while (!dead_->empty() || !touched_.empty()) {
			resolve_dead();
			std::set<u32> groups;
			groups.swap(touched_);
			for (const u32 g : groups) {
				space_group(g);
			}
		}
		const u64 need = (dirty_count(space_tree_.root) + dirty_count(root_tree_.root)) * nb;
		bool same = true;
		for (unsigned c = 0; c < vol_.sb.copies; c++) {
			const u64 goal = c == 0 ? hint_[0] : hint_[0] + vol_.sb.blocks / 2;
			while (keep[c].blocks() < need) {
				Run r{};
				if (!allocate(goal, need - keep[c].blocks(), r) || r.blocks < nb) {
					if (r.blocks != 0) {
						usable_.add(r);
						tree_free_.add(r);
					}
					return false;
				}
				const u64 whole = r.blocks / nb * nb; // only whole nodes
				if (whole < r.blocks) {
					usable_.add({.at = r.at + whole, .blocks = r.blocks - whole});
					tree_free_.add({.at = r.at + whole, .blocks = r.blocks - whole});
				}
				keep[c].add({.at = r.at, .blocks = whole});
				same = false;
			}
			while (keep[c].blocks() > need) {
				const auto last = std::prev(keep[c].runs().end());
				const Run r{.at = last->first + last->second - nb, .blocks = nb};
				keep[c].remove(r);
				usable_.add(r);
				tree_free_.add(r);
				touch(r);
				same = false;
			}
		}
		if (same) {
			break;
		}
		if (round == 64) {
			return false;
		}
	}
	return write_tree(space_tree_, keep, nullptr);
}

} // namespace kaos::kfs
