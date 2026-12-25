// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.4 §4.11: the scrub. It walks the trees and not the disk, so it knows whose a bad block
// is. Leaf after leaf: the nodes on the way to it that the leaf before did not have are read
// from the disk, each copy, and compared with the checksum in their pointer; in the Nodes tree
// the leaf's extents are read too, 64 blocks in a step. A node with a bad copy is made the open
// transaction's own, with the way to it, so that the next commit writes both copies anew. Bad
// data cannot be made good: it is logged and listed.
#include "op.hpp"

namespace kaos::kfs {

namespace {

constexpr u64 kSecond = 1'000'000'000;
constexpr u64 kSaveAfter = 4096; // reads after which a commit is to have the place

bool is_extent(const std::string& key, const std::string& value)
{
	return ((key.size() == 17 && u8(key[8]) == kExtent) ||
	        (key.size() == 26 && u8(key[8]) == kAttrExtent)) &&
	       value.size() >= sizeof(Extent);
}

} // namespace

Tree* Engine::scrub_tree(u64 id)
{
	if (id == kTreeRoot) {
		return &root_tree_;
	}
	if (id == kTreeSpace) {
		return &space_tree_;
	}
	const auto it = trees_.find(id);
	return it != trees_.end() ? &it->second : nullptr;
}

// The Nodes tree first, for it is nearly all of the volume and its place is kept (format.hpp);
// then Root and Space, then the others as they are numbered.
void Engine::scrub_next_tree()
{
	Scrubbing& s = scrub_;
	std::vector<u64> order{kTreeNodes, kTreeRoot, kTreeSpace};
	for (const auto& [id, t] : trees_) {
		if (id != kTreeNodes) {
			order.push_back(id);
		}
	}
	s.key.clear();
	s.extent.clear();
	s.block = 0;
	s.asked = s.answered = false;
	s.done.clear();
	// The next in the order that is greater in it: an index that went meanwhile is passed.
	std::size_t at = 0;
	while (at < order.size() && order[at] != s.tree) {
		at++;
	}
	if (at + 1 < order.size()) {
		s.tree = order[at + 1];
		nodes().scrub = kScrubOthers;
		return;
	}
	s.active = false;
	s.tree = kTreeNodes;
	nodes().scrub = u64(std::max<i64>(clock_.now(), 0)) / kSecond & ~kScrubWhat;
	changed_any_ = changed_any_ || !read_only_; // so that the place is written
	const std::string text =
	    "kfs: scrub: " + std::to_string(s.stat.nodes) + " nodes, " + std::to_string(s.stat.healed) +
	    " written again, " + std::to_string(s.stat.lost) + " lost; " +
	    std::to_string(s.stat.blocks) + " blocks of data, " + std::to_string(s.stat.bad) + " bad";
	if (s.stat.healed + s.stat.lost + s.stat.bad != 0) {
		events_.log(text);
	} else {
		events_.note(text);
	}
}

void Engine::scrub_start()
{
	if (!mounted_ || scrub_.active) {
		return;
	}
	const u64 last = nodes().scrub;
	scrub_ = Scrubbing{};
	scrub_.active = true;
	scrub_.last = last;
	scrub_bad_.clear();
	nodes().scrub = kScrubNodes | kRootIno;
}

void Engine::scrub_stop()
{
	if (!mounted_ || !scrub_.active) {
		return;
	}
	const ScrubStat stat = scrub_.stat;
	const u64 last = scrub_.last;
	scrub_ = Scrubbing{};
	scrub_.stat = stat;
	nodes().scrub = last;
	changed_any_ = changed_any_ || !read_only_;
}

i64 Engine::scrub_last()
{
	const u64 now = u64(std::max<i64>(clock_.now(), 0)) / kSecond;
	u64& at = nodes().scrub;
	if (!scrub_.active && (at == 0 || at > now)) {
		at = now; // on the disk with the next commit that there is
	}
	return i64((scrub_.active ? scrub_.last : at) * kSecond);
}

Engine::ScrubStat Engine::scrub_stat() const
{
	ScrubStat stat = scrub_.stat;
	stat.running = scrub_.active;
	return stat;
}

// A read of the scrub has come back.
void Engine::scrub_answer(const Io& io, bool ok)
{
	Scrubbing& s = scrub_;
	if (io.tree != 0) { // a copy of a node
		const auto it = s.nodes.find(io.at);
		if (it == s.nodes.end() || it->second.open == 0) {
			return; // of a pass that is over
		}
		bool good = ok;
		if (good) {
			u8 sum[kSumSize];
			sum_of(vol_.sb.checksum, io.buffer, sum);
			good = std::memcmp(sum, io.ptr.sum, kSumSize) == 0;
		}
		if (!good) {
			it->second.bad = u8(it->second.bad | (1U << io.copy));
		}
		it->second.open--;
		return;
	}
	if (!s.asked || s.answered || io.at != s.asked_at) {
		return;
	}
	const std::size_t size = vol_.sb.sum_size();
	s.bad_blocks.clear();
	for (std::size_t b = 0; b < io.buffer.size() / kBlock; b++) {
		bool good = ok;
		if (good) {
			u8 sum[kSumSize];
			sum_of(vol_.sb.checksum, Bytes(io.buffer.data() + b * kBlock, kBlock), sum);
			good = std::memcmp(sum, io.low.data() + b * size, size) == 0;
		}
		s.bad_blocks.push_back(!good);
	}
	s.answered = true;
}

Step Engine::scrub_step(bool& more)
{
	const Later quiet(*this);
	more = false;
	Scrubbing& s = scrub_;
	if (!mounted_ || !s.active) {
		return {};
	}
	const Step again{Step::Miss, Error::None};
	Tree* const t = scrub_tree(s.tree);
	if (t == nullptr || t->empty()) {
		scrub_next_tree();
		more = s.active;
		return {};
	}
	// The way to the leaf.
	miss_ = failed_ = false;
	std::vector<std::pair<Node*, std::size_t>> path;
	Node* n = root_of(*t, false);
	while (n != nullptr && n->level != 0) {
		const std::size_t i = child_index(*n, K(s.key));
		path.emplace_back(n, i);
		n = child_of(*t, *n, i, false);
	}
	// The leaf after this one begins at the next key of the lowest node that has one.
	const auto onward = [&] {
		while (!path.empty() && path.back().second + 1 >= path.back().first->e.size()) {
			path.pop_back();
		}
		s.extent.clear();
		s.block = 0;
		s.asked = s.answered = false;
		if (s.since >= kSaveAfter && !read_only_) {
			s.since = 0;
			changed_any_ = true; // so that a restart does not begin again
		}
		if (path.empty()) {
			scrub_next_tree();
		} else {
			s.key = path.back().first->e[path.back().second + 1].key;
			if (s.tree == kTreeNodes && s.key.size() >= 8) {
				nodes().scrub = kScrubNodes | (be64_at(K(s.key), 0) & ~kScrubWhat);
			}
		}
		more = s.active;
	};
	if (n == nullptr) {
		if (!failed_) {
			more = true;
			return again; // it is on its way
		}
		// No copy of a node can be read: what is beneath it is passed.
		failed_ = false;
		s.stat.lost++;
		events_.log("kfs: scrub: a node of tree " + std::to_string(s.tree) +
		            " is lost with what is beneath it");
		onward();
		return {};
	}

	// Each node on the way that the last leaf did not have: both copies, from the disk.
	std::vector<Node*> chain;
	chain.reserve(path.size() + 1);
	for (const auto& [node, index] : path) {
		chain.push_back(node);
	}
	chain.push_back(n);
#if defined(KAOS_KFS_FLAW_SCRUB_ONE_COPY)
	const unsigned copies = 1; // the control: the second copy is never read
#else
	const unsigned copies = vol_.sb.copies;
#endif
	bool waiting = false;
	for (const Node* c : chain) {
		if (c->disk.null() || s.done.contains(c->disk.at[0])) {
			continue; // new in this transaction: it is written anyway
		}
		const u64 at = c->disk.at[0];
		auto it = s.nodes.find(at);
		if (it != s.nodes.end() && it->second.open == 0 &&
		    std::memcmp(it->second.sum, c->disk.sum, kSumSize) != 0) {
			s.nodes.erase(it); // of a node that was here before
			it = s.nodes.end();
		}
		if (it == s.nodes.end()) {
			Scrubbing::Verdict v;
			std::memcpy(v.sum, c->disk.sum, kSumSize);
			v.open = copies;
			s.nodes[at] = v;
			for (unsigned copy = 0; copy < copies; copy++) {
				Io io{.kind = Io::Scrub,
				      .buffer = std::vector<u8>(vol_.sb.node_size()),
				      .ptr = c->disk,
				      .tree = s.tree,
				      .at = at,
				      .low = {},
				      .high = {},
				      .copy = copy};
				send(BlockRequest::Read, c->disk.at[copy], vol_.sb.node_blocks(), std::move(io));
			}
			waiting = true;
		} else if (it->second.open != 0 ||
		           std::memcmp(it->second.sum, c->disk.sum, kSumSize) != 0) {
			waiting = true;
		}
	}
	if (waiting) {
		more = true;
		return again;
	}
	bool heal = false;
	for (const Node* c : chain) {
		const auto it = c->disk.null() ? s.nodes.end() : s.nodes.find(c->disk.at[0]);
		heal = heal || (it != s.nodes.end() && it->second.bad != 0);
	}
	if (heal && !read_only_ && !room(1, 0, true)) {
		s.nodes.clear(); // all of it again, when a commit has made room
		s.done.clear();
		return Step::fail(Error::Full);
	}
	std::set<u64> now;
	for (const Node* c : chain) {
		if (c->disk.null()) {
			continue;
		}
		const u64 at = c->disk.at[0];
		now.insert(at);
		const auto it = s.nodes.find(at);
		if (it == s.nodes.end()) {
			continue; // of the last path
		}
		s.stat.nodes++;
		s.since++;
		for (unsigned copy = 0; copy < copies; copy++) {
			if ((it->second.bad & (1U << copy)) != 0) {
				events_.log("kfs: scrub: copy " + std::to_string(copy) + " of the node at block " +
				            std::to_string(at) + " of tree " + std::to_string(s.tree) +
				            (read_only_ ? " is bad" : " is bad: it is written again"));
			}
		}
		s.stat.healed += it->second.bad != 0 && !read_only_ ? 1 : 0;
	}
	s.nodes.clear();
	s.done = std::move(now);
	if (heal && !read_only_) {
		const std::string first = n->e.empty() ? s.key : n->e[0].key;
		if (t == &root_tree_) {
			changed_any_ = true; // a commit writes all of Root anew
		} else if (t == &space_tree_) {
			space_heal_.push_back(first);
			changed_any_ = true;
		} else {
			const Step healed = run(
			    [&] {
				    Node* c = root_of(*t, true);
				    while (c != nullptr && c->level != 0) {
					    c = child_of(*t, *c, child_index(*c, K(first)), true);
				    }
				    return Error::None;
			    },
			    false);
			if (!healed.done()) {
				return healed;
			}
		}
		more = true;
		return {}; // the nodes are others now: the next step goes on from here
	}

	// The leaf's data.
	if (s.tree == kTreeNodes) {
		const std::size_t size = vol_.sb.sum_size();
		for (const Node::Entry& e : n->e) {
			if (!is_extent(e.key, e.value) || (!s.extent.empty() && e.key < s.extent)) {
				continue;
			}
			const Extent x = as<Extent>(e.value);
			const u64 from = e.key == s.extent ? s.block : 0;
			if ((x.flags & kExtentUnwritten) != 0 || from >= x.blocks ||
			    e.value.size() < sizeof(Extent) + x.blocks * size) {
				continue;
			}
			const u64 count = std::min<u64>(x.blocks - from, kScrubBatch);
			if (s.asked &&
			    (s.extent != e.key || s.asked_value != e.value || s.asked_from != from)) {
				if (!s.answered) {
					more = true;
					return again; // an answer for what is no more: it is waited for, and dropped
				}
				s.asked = false;
			}
			if (!s.asked) {
				s.extent = e.key;
				s.block = from;
				s.asked = true;
				s.answered = false;
				s.asked_value = e.value;
				s.asked_from = from;
				s.asked_at = x.at + from;
				Io io{.kind = Io::Scrub,
				      .buffer = std::vector<u8>(count * kBlock),
				      .ptr = {},
				      .tree = 0,
				      .at = s.asked_at,
				      .low = e.value.substr(sizeof(Extent) + from * size, count * size),
				      .high = {},
				      .copy = 0};
				send(BlockRequest::Read, s.asked_at, count, std::move(io));
			}
			if (!s.answered) {
				more = true;
				return again;
			}
			s.asked = false;
			const u64 ino = be64_at(K(e.key), 0), first = be64_at(K(e.key), e.key.size() - 8);
			const bool of_file = u8(e.key[8]) == kExtent;
			for (std::size_t b = 0; b < s.bad_blocks.size(); b++) {
				if (s.bad_blocks[b]) {
					s.stat.bad++;
					if (of_file) { // the list says where in a file
						scrub_bad_.push_back({.ino = ino, .offset = (first + from + b) * kBlock});
					}
					events_.log("kfs: scrub: node " + std::to_string(ino) +
					            (of_file ? ", block " : ", an attribute's block ") +
					            std::to_string(first + from + b) + ": the checksum is wrong");
				}
			}
			s.stat.blocks += count;
			s.since += count;
			s.block = from + count;
			more = true;
			return {};
		}
	}
	onward();
	return {};
}

} // namespace kaos::kfs
