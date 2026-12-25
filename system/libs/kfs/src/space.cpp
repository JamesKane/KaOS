// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.4 §4.5, §4.7, §4.8: free space. `tree_free_` is what the next Space tree will say;
// `usable_` is the part that may be written now. What a transaction frees waits in `grace_`
// until the transaction after it is durable.
#include "internal.hpp"

#include <algorithm>

namespace kaos::kfs {

void RunSet::insert(u64 at, u64 blocks)
{
	runs_[at] = blocks;
	if (!groups_.empty()) {
		Group& g = groups_[at >> shift_];
		g.by_length.insert({blocks, at});
		g.free += blocks;
	}
}

void RunSet::erase(std::map<u64, u64>::iterator it)
{
	if (!groups_.empty()) {
		Group& g = groups_[it->first >> shift_];
		g.by_length.erase({it->second, it->first});
		g.free -= it->second;
	}
	runs_.erase(it);
}

void RunSet::by_groups(unsigned shift, u64 blocks)
{
	clear();
	shift_ = shift;
	groups_.resize(((blocks - 1) >> shift) + 1);
}

void RunSet::add_piece(Run r)
{
	blocks_ += r.blocks;
	auto next = runs_.lower_bound(r.at);
	if (next != runs_.begin()) {
		auto before = std::prev(next);
		if (before->first + before->second == r.at && before->first >> shift_ == r.at >> shift_) {
			r.at = before->first;
			r.blocks += before->second;
			erase(before);
		}
	}
	if (next != runs_.end() && r.at + r.blocks == next->first &&
	    next->first >> shift_ == r.at >> shift_) {
		r.blocks += next->second;
		erase(next);
	}
	insert(r.at, r.blocks);
}

void RunSet::add(Run r)
{
	while (r.blocks != 0) {
		const u64 n = std::min(r.blocks, (((r.at >> shift_) + 1) << shift_) - r.at);
		add_piece({.at = r.at, .blocks = n});
		r = {.at = r.at + n, .blocks = r.blocks - n};
	}
}

bool RunSet::contains(Run r) const
{
	while (r.blocks != 0) {
		auto it = runs_.upper_bound(r.at);
		if (it == runs_.begin()) {
			return false;
		}
		--it;
		const u64 end = it->first + it->second;
		if (r.at >= end) {
			return false;
		}
		const u64 n = std::min(r.blocks, end - r.at);
		r = {.at = r.at + n, .blocks = r.blocks - n};
	}
	return true;
}

bool RunSet::remove_piece(Run r)
{
	const auto it = std::prev(runs_.upper_bound(r.at));
	const u64 at = it->first, end = it->first + it->second;
	erase(it);
	if (at < r.at) {
		insert(at, r.at - at);
	}
	if (r.at + r.blocks < end) {
		insert(r.at + r.blocks, end - (r.at + r.blocks));
	}
	blocks_ -= r.blocks;
	return true;
}

bool RunSet::remove(Run r)
{
	if (!contains(r)) {
		return false;
	}
	while (r.blocks != 0) {
		const u64 n = std::min(r.blocks, (((r.at >> shift_) + 1) << shift_) - r.at);
		remove_piece({.at = r.at, .blocks = n});
		r = {.at = r.at + n, .blocks = r.blocks - n};
	}
	return true;
}

u32 RunSet::emptiest(u32 near) const
{
	const std::size_t n = groups_.size();
	u32 best = u32(near % n);
	for (u32 i = 1; i < 8 && i < n; i++) {
		const u32 g = u32((near + i) % n);
		if (groups_[g].free > groups_[best].free) {
			best = g;
		}
	}
	return best;
}

bool RunSet::pick(u64 goal, u64 want, u64 hope, Run& out) const
{
	constexpr u64 kEnough = kMiB / kBlock, kFair = kMiB / 4 / kBlock,
	              kStep = u64{64} * 1024 / kBlock;
	if (runs_.empty() || groups_.empty()) {
		return false;
	}
	// The run that the goal is in, from the goal on.
	if (const auto it = runs_.upper_bound(goal); it != runs_.begin()) {
		const auto before = std::prev(it);
		if (goal < before->first + before->second) {
			const u64 there = before->first + before->second - goal;
			if (there >= want || there >= kEnough) {
				out = {.at = goal, .blocks = std::min(there, want)};
				return true;
			}
		}
	}
	const std::size_t n = groups_.size(), home = std::size_t(goal >> shift_) % n;
	hope = std::min(hope, u64{1} << (shift_ - 1)); // a larger file begins where there is much room
	// The shortest run of the group that is long enough; from a multiple of 64 KiB on, if
	// that much is wanted and the run allows it.
	const auto from = [&](std::size_t g, u64 blocks) {
		const auto it = groups_[g].by_length.lower_bound({blocks, 0});
		if (it == groups_[g].by_length.end()) {
			return false;
		}
		u64 at = it->second;
		if (const u64 even = (at + kStep - 1) / kStep * kStep;
		    want >= kStep && even - at + blocks <= it->first) {
			at = even;
		}
		out = {.at = at, .blocks = want};
		return true;
	};
	const auto longest = [&](std::size_t g) {
		return groups_[g].by_length.empty() ? 0 : groups_[g].by_length.rbegin()->first;
	};
	for (std::size_t i = 0; hope > want && i < n; i++) {
		if (from((home + i) % n, hope)) {
			return true;
		}
	}
	if (from(home, want)) {
		return true;
	}
	std::size_t best = home;
	if (longest(home) < kFair) {
		for (std::size_t i = 1; i < n; i++) {
			const std::size_t g = (home + i) % n;
			if (from(g, want)) {
				return true;
			}
			best = longest(g) > longest(best) ? g : best;
		}
	}
	const auto& run = *groups_[best].by_length.rbegin();
	out = {.at = run.second, .blocks = run.first};
	return true;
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

bool Engine::allocate(u64 goal, u64 want, Run& out, u64 hope)
{
	if (!usable_.pick(goal % vol_.sb.blocks, want, hope, out)) {
		return false;
	}
	usable_.remove(out);
	tree_free_.remove(out);
	touch(out);
	// What was read there, or could not be, is of somebody else.
	std::erase_if(data_, [&](const auto& d) { return d.first - out.at < out.blocks; });
	bad_.erase(bad_.lower_bound(out.at), bad_.lower_bound(out.at + out.blocks));
	for (auto it = reading_.lower_bound(out.at); it != reading_.end() && *it < out.at + out.blocks;
	     ++it) {
		passed_.insert(*it); // it is on its way still
	}
	return true;
}

bool Engine::take(u64 goal, u64 blocks, u64 most, std::size_t count, std::vector<Run>& out)
{
	while (blocks != 0 && out.size() < count) {
		Run r{};
		if (!allocate(goal, std::min(blocks, most), r, blocks)) {
			return false;
		}
		out.push_back(r);
		goal = r.at + r.blocks;
		blocks -= r.blocks;
	}
	return true;
}

// Free, and nobody can still want what is there. A place that the medium did not take stays out.
void Engine::make_usable(Run r)
{
#if !defined(KAOS_KFS_FLAW_BAD_AGAIN)
	for (auto it = bad_places_.lower_bound(r.at); it != bad_places_.end() && *it < r.at + r.blocks;
	     ++it) {
		usable_.add({.at = r.at, .blocks = *it - r.at});
		r = {.at = *it + 1, .blocks = r.at + r.blocks - (*it + 1)};
	}
#endif
	usable_.add(r);
}

// Taken and never written: nobody has to wait for them.
void Engine::give_back(const std::vector<Run>& runs)
{
	for (const Run& r : runs) {
		make_usable(r);
		tree_free_.add(r);
		touch(r);
	}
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

// Is what the last operation had no room for on its way: freed already and waiting for two commits,
// or a deleted node's that nobody has open?
bool Engine::room_coming()
{
	if (short_ == 0 || !mounted_ || read_only_) {
		return false;
	}
	// Pages that were thrown away with their file still count as pages that need a place, until
	// a commit has placed the others: count again.
	std::vector<u64> inos;
	pages_.dirty_nodes(inos);
	u64 dirty = 0;
	for (const u64 ino : inos) {
		std::vector<PageRun> runs;
		pages_.dirty_runs(ino, runs);
		for (const PageRun& run : runs) {
			dirty += run.blocks;
		}
	}
	if (dirty < unplaced_) {
		const u64 less = unplaced_ - dirty;
		unplaced_ = dirty;
		if (less >= short_) {
			return true; // it is there already
		}
		short_ -= less;
	}
	for (const u64 ino : orphans_) {
		if (!held_.contains(ino)) {
			return true;
		}
	}
	u64 coming =
	    (open_dead_.size() + closing_.dead.size()) * vol_.sb.node_blocks() * vol_.sb.copies;
	const auto add = [&](const std::vector<Run>& runs) {
		for (const Run& r : runs) {
			coming += r.blocks;
		}
	};
	add(open_freed_);
	add(closing_.freed);
	for (const auto& [txn, runs] : grace_) {
		add(runs);
	}
	return coming >= short_;
}

bool Engine::room(std::size_t puts, u64 data, bool freeing)
{
	if (formatting_) {
		return true;
	}
	const u64 count = dirty_nodes_ + puts * (height(nodes()) + 2);
	const u64 need =
	    count * vol_.sb.node_blocks() * vol_.sb.copies + unplaced_ + pages_.exposed() + data;
#if defined(KAOS_KFS_FLAW_NO_RESERVE)
	(void)freeing;
	return need <= usable_.blocks();
#else
	const u64 all = need + (freeing ? reserve_blocks() / 4 : reserve_blocks());
	short_ = all > usable_.blocks() ? all - usable_.blocks() : 0;
	return short_ == 0;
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
		if (from != nullptr || !set.pick(goal, nb, 0, r) || r.blocks < nb) {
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
