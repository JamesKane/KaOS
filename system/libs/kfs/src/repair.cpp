// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.4 §4.9: what the engine does by itself when the disk has a bad place.
#include "op.hpp"

namespace kaos::kfs {

// LLD-06.4 §4.9: the medium did not take some of the closed transaction. It is not written at
// all: what it has is part of the open one, whose nodes get other places. The number after that
// is passed over, so that the superblock goes to the pair that has not the durable one.
void Engine::fold()
{
	for (const Io& io : lost_) {
		for (u64 b = 0; b < io.buffer.size() / kBlock; b++) {
			bad_places_.insert(io.at + b);
		}
		if (io.stream.empty() && io.copy == 0) {
			hint_[0] = io.at + kWornStep;
		}
		events_.log("kfs: " + std::to_string(io.buffer.size() / kBlock) + " blocks from " +
		            std::to_string(io.at) + " on cannot be written: they go somewhere else");
	}
	// The nodes that no durable transaction names have no place again.
	const auto forget = [this](auto&& self, const Ref& n) -> void {
		if (!n->disk.null()) {
			if (n->disk.txn <= durable_) {
				return;
			}
			for (unsigned c = 0; c < vol_.sb.copies; c++) {
				give_back({{.at = n->disk.at[c], .blocks = vol_.sb.node_blocks()}});
			}
			n->disk = Pointer{};
			dirty_nodes_++;
		}
		for (const Node::Entry& e : n->e) {
			if (e.child) {
				self(self, e.child);
			}
		}
	};
	for (Tree* t : {&root_tree_, &space_tree_}) {
		if (t->root) {
			forget(forget, t->root);
		}
	}
	for (auto& [id, t] : trees_) {
		if (t.root) {
			forget(forget, t.root);
		}
	}
	open_dead_.insert(open_dead_.end(), closing_.dead.begin(), closing_.dead.end());
	open_freed_.insert(open_freed_.end(), closing_.freed.begin(), closing_.freed.end());
	changed_.insert(closing_.changed.begin(), closing_.changed.end());
	closing_ = Closing{};
#if !defined(KAOS_KFS_FLAW_FOLD_PAIR) // the control: the superblock goes over the only good one
	do {
		open_++;
	} while (pair_of(open_) == pair_of(durable_));
#endif
	owner_ = open_;
	changed_any_ = true;
}

// The contents that were lost go somewhere else, those that their file or attribute still has.
Step Engine::move_lost()
{
	while (!lost_.empty()) {
		const Io& io = lost_.back();
		const u64 blocks = io.stream.empty() ? 0 : io.buffer.size() / kBlock; // nodes: fold() did
		const KeyBuf stream = KeyBuf().bytes(K(io.stream));
		for (u64 b = 0; b < blocks;) {
			miss_ = failed_ = false;
			u64 first = 0;
			Extent x{};
			std::string sums;
			const bool there = cover(stream, io.first + b, first, x, sums);
			if (miss_ || failed_) {
				return failed_ ? Step::fail(Error::Io) : Step{Step::Miss, Error::None};
			}
			const u64 inside = io.first + b - first;
			if (!there || (x.flags & kExtentUnwritten) != 0 || x.at + inside != io.at + b) {
				b++; // written again since, or gone
				continue;
			}
			Run r{};
			if (!allocate(io.at + blocks + kWornStep, std::min(blocks - b, x.blocks - inside), r)) {
				return Step::fail(Error::Full);
			}
			const u8* const sum = K(sums).data() + inside * vol_.sb.sum_size();
			const Step s = run(
			    [&] {
				    if (u8(io.stream[8]) == kExtent) {
					    return enter_extent(be64_at(stream.key(), 0), io.first + b, r.blocks, r.at,
						                    sum);
				    }
				    enter(stream, io.first + b,
					      {.at = r.at, .txn = owner_, .blocks = u32(r.blocks), .flags = 0}, sum);
				    return Error::None;
			    },
			    false);
			if (!s.done()) {
				give_back({r});
				return s;
			}
			const auto from = io.buffer.begin() + std::ptrdiff_t(b * kBlock);
			send_data(r.at, std::vector<u8>(from, from + std::ptrdiff_t(r.blocks * kBlock)), stream,
			          io.first + b);
			b += r.blocks;
		}
		lost_.pop_back();
	}
	return {};
}

// §4.9: a node whose first copy was bad when it was read is written again with the next commit.
Step Engine::heal_step()
{
	const Heal h = heal_.back();
	Tree* const t = scrub_tree(h.tree);
	if (t == nullptr || t == &root_tree_) { // a commit writes all of Root anew
		changed_any_ = changed_any_ || t != nullptr;
		heal_.pop_back();
		return {};
	}
	if (t == &space_tree_) { // only the commit changes it
		miss_ = failed_ = false;
		std::string key, value;
		const bool found = next(space_tree_, K(h.key), true, key, value);
		if (miss_ && !failed_) {
			return {Step::Miss, Error::None};
		}
		if (found) {
			space_heal_.push_back(key);
			changed_any_ = true;
		}
		heal_.pop_back();
		return {};
	}
	const Step s = run(
	    [&] {
		    Node* c = root_of(*t, true);
		    while (c != nullptr && c->level > h.level) {
			    c = child_of(*t, *c, child_index(*c, K(h.key)), true);
		    }
		    return Error::None;
	    },
	    false);
	if (!s.miss()) {
		heal_.pop_back();
	}
	return s;
}

} // namespace kaos::kfs
