// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.4 §3: the trees as values. A node that an older transaction has is copied before it is
// changed, and so are its parents; the older transaction keeps its own roots. Reading a node
// that is not in memory starts the read and notes a miss: the operation is run again later.
#include "internal.hpp"

#include <algorithm>
#include <cstdlib>

namespace kaos::kfs {

// The entry whose subtree has `key`: the last one that is not greater.
std::size_t child_index(const Node& n, Key key)
{
	std::size_t lo = 0, hi = n.e.size();
	while (lo < hi) {
		const std::size_t mid = (lo + hi) / 2;
		if (compare(K(n.e[mid].key), key) <= 0) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	return lo == 0 ? 0 : lo - 1;
}

namespace {

// The first entry that is not less than `key`.
std::size_t lower(const Node& n, Key key)
{
	std::size_t lo = 0, hi = n.e.size();
	while (lo < hi) {
		const std::size_t mid = (lo + hi) / 2;
		if (compare(K(n.e[mid].key), key) < 0) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	return lo;
}

void count_bytes(Node& n)
{
	n.bytes = 0;
	for (const Node::Entry& e : n.e) {
		n.bytes += cost(n, e);
	}
}

} // namespace

Ref Engine::make_node(u64 tree, unsigned level)
{
	live_nodes_++;
	Ref n(new Node, [this](Node* gone) {
		live_nodes_--;
		delete gone;
	});
	n->tree = tree;
	n->level = u8(level);
	n->txn = owner_;
	if (owner_ == open_) {
		dirty_nodes_++;
	}
	return n;
}

Ref Engine::parse(Bytes bytes, const Pointer& p)
{
	const NodeView v(bytes);
	live_nodes_++;
	Ref n(new Node, [this](Node* gone) {
		live_nodes_--;
		delete gone;
	});
	n->tree = v.header().tree;
	n->level = u8(v.level());
	n->txn = p.txn;
	n->disk = p;
	n->e.resize(v.count());
	for (unsigned i = 0; i < v.count(); i++) {
		n->e[i].key = S(v.key(i));
		if (n->level != 0) {
			n->e[i].ptr = v.child(i);
		} else {
			n->e[i].value = S(v.value(i));
		}
	}
	count_bytes(*n);
	return n;
}

void Engine::serialize(const Node& n, std::span<u8> out) const
{
	NodeEditor::format(out, n.level, n.tree);
	NodeEditor ed(out);
	for (std::size_t i = 0; i < n.e.size(); i++) {
		const Node::Entry& e = n.e[i];
		bool ok = false;
		if (n.level != 0) {
			const Pointer p = e.child ? e.child->disk : e.ptr;
			ok = ed.insert(unsigned(i), K(e.key), {reinterpret_cast<const u8*>(&p), sizeof p});
		} else {
			ok = ed.insert(unsigned(i), K(e.key), K(e.value));
		}
		if (!ok) {
			std::abort(); // the count of bytes was wrong: never write such a node
		}
	}
}

Ref Engine::load(const Pointer& p, u64 tree, Key low, Key high)
{
	if (const auto it = arrived_.find(p.at[0]); it != arrived_.end()) {
		Ref n = it->second;
		arrived_.erase(it);
		if (std::memcmp(n->disk.sum, p.sum, kSumSize) == 0) {
			return n;
		} // else it is of the node that was at this place before
	}
	if (bad_.contains(p.at[0])) {
		failed_ = true;
		return nullptr;
	}
	if (reading_.insert(p.at[0]).second) {
		Io io{.kind = Io::NodeRead,
		      .buffer = std::vector<u8>(vol_.sb.node_size()),
		      .ptr = p,
		      .tree = tree,
		      .at = p.at[0],
		      .low = S(low),
		      .high = S(high),
		      .copy = 0};
		send(BlockRequest::Read, p.at[0], vol_.sb.node_blocks(), std::move(io));
	}
	miss_ = true;
	return nullptr;
}

// The node is the owner's to change: a copy, if it was an older transaction's. The older one's
// place is free once the owner is written.
void Engine::own(Ref& slot)
{
	if (slot->txn == owner_ && slot->disk.null()) {
		return;
	}
	live_nodes_++;
	Ref copy(new Node(*slot), [this](Node* gone) {
		live_nodes_--;
		delete gone;
	});
	copy->txn = owner_;
	copy->disk = Pointer{};
	dead_->push_back(slot);
	slot = copy;
	if (owner_ == open_) {
		dirty_nodes_++;
	}
}

Node* Engine::root_of(Tree& t, bool change)
{
	if (!t.root) {
		if (t.ptr.null()) {
			return nullptr;
		}
		Ref n = load(t.ptr, t.id, {}, {});
		if (!n) {
			return nullptr;
		}
		t.root = n;
	}
	if (change && !dry_) {
		own(t.root);
	}
	return t.root.get();
}

Node* Engine::child_of(Tree& t, Node& n, std::size_t i, bool change)
{
	Node::Entry& e = n.e[i];
	if (!e.child) {
		const Key high = i + 1 < n.e.size() ? K(n.e[i + 1].key) : Key{};
		Ref c = load(e.ptr, t.id, K(e.key), high);
		if (!c) {
			return nullptr;
		}
		e.child = c;
	}
	if (change && !dry_) {
		own(e.child);
		e.ptr = Pointer{};
	}
	return e.child.get();
}

unsigned Engine::height(const Tree& t) const
{
	return t.root ? t.root->level + 1u : t.ptr.null() ? 0u : t.ptr.level + 1u;
}

const std::string* Engine::get(Tree& t, Key key)
{
	Node* n = root_of(t, false);
	while (n != nullptr && n->level != 0) {
		n = child_of(t, *n, child_index(*n, key), false);
	}
	if (n == nullptr) {
		return nullptr;
	}
	const std::size_t at = lower(*n, key);
	return at < n->e.size() && compare(K(n->e[at].key), key) == 0 ? &n->e[at].value : nullptr;
}

// The place of the first item from `from` on.
bool Engine::seek(Tree& t, Key from, bool inclusive, Node*& leaf, std::size_t& at)
{
	std::vector<std::pair<Node*, std::size_t>> path;
	Node* n = root_of(t, false);
	while (n != nullptr && n->level != 0) {
		const std::size_t i = child_index(*n, from);
		path.emplace_back(n, i);
		n = child_of(t, *n, i, false);
	}
	if (n == nullptr) {
		return false;
	}
	at = lower(*n, from);
	if (!inclusive && at < n->e.size() && compare(K(n->e[at].key), from) == 0) {
		at++;
	}
	while (at >= n->e.size()) {
		// The first item of the next subtree to the right.
		while (!path.empty() && path.back().second + 1 >= path.back().first->e.size()) {
			path.pop_back();
		}
		if (path.empty()) {
			return false;
		}
		path.back().second++;
		n = child_of(t, *path.back().first, path.back().second, false);
		while (n != nullptr && n->level != 0) {
			path.emplace_back(n, 0);
			n = child_of(t, *n, 0, false);
		}
		if (n == nullptr) {
			return false;
		}
		at = 0;
	}
	leaf = n;
	return true;
}

bool Engine::next(Tree& t, Key from, bool inclusive, std::string& key, std::string& value)
{
	Node* n = nullptr;
	std::size_t at = 0;
	if (!seek(t, from, inclusive, n, at)) {
		return false;
	}
	key = n->e[at].key;
	value = n->e[at].value;
	return true;
}

bool Engine::prev(Tree& t, Key from, bool inclusive, std::string& key, std::string& value)
{
	std::vector<std::pair<Node*, std::size_t>> path;
	Node* n = root_of(t, false);
	while (n != nullptr && n->level != 0) {
		const std::size_t i = child_index(*n, from);
		path.emplace_back(n, i);
		n = child_of(t, *n, i, false);
	}
	if (n == nullptr) {
		return false;
	}
	// One behind the item wanted.
	std::size_t at = lower(*n, from);
	if (inclusive && at < n->e.size() && compare(K(n->e[at].key), from) == 0) {
		at++;
	}
	while (at == 0) {
		while (!path.empty() && path.back().second == 0) {
			path.pop_back();
		}
		if (path.empty()) {
			return false;
		}
		path.back().second--;
		n = child_of(t, *path.back().first, path.back().second, false);
		while (n != nullptr && n->level != 0) {
			path.emplace_back(n, n->e.size() - 1);
			n = child_of(t, *n, n->e.size() - 1, false);
		}
		if (n == nullptr) {
			return false;
		}
		at = n->e.size();
	}
	key = n->e[at - 1].key;
	value = n->e[at - 1].value;
	return true;
}

void Engine::split(Tree& t, std::vector<std::pair<Node*, std::size_t>>& path, Node* n)
{
	for (;;) {
		std::size_t at = 0, sum = 0;
		for (; at < n->e.size(); at++) {
			sum += cost(*n, n->e[at]);
			if (sum > n->bytes / 2) {
				break;
			}
		}
		at = std::clamp<std::size_t>(at, 1, n->e.size() - 1);
		Ref right = make_node(t.id, n->level);
		right->e.assign(std::make_move_iterator(n->e.begin() + std::ptrdiff_t(at)),
		                std::make_move_iterator(n->e.end()));
		n->e.resize(at);
		count_bytes(*n);
		count_bytes(*right);
		Node::Entry up{.key = right->e[0].key, .value = {}, .child = right, .ptr = {}};
		if (path.empty()) {
			Ref root = make_node(t.id, n->level + 1u);
			root->e.push_back({.key = {}, .value = {}, .child = t.root, .ptr = {}});
			root->e.push_back(std::move(up));
			count_bytes(*root);
			t.root = root;
			return;
		}
		Node* parent = path.back().first;
		const std::size_t i = path.back().second;
		path.pop_back();
		parent->e.insert(parent->e.begin() + std::ptrdiff_t(i + 1), std::move(up));
		parent->bytes += cost(*parent, parent->e[i + 1]);
		if (parent->bytes <= capacity()) {
			return;
		}
		n = parent;
	}
}

void Engine::put(Tree& t, Key key, Bytes value)
{
	if (item_size(key.size(), value.size()) + sizeof(Slot) > item_max(vol_.sb.node_size())) {
		std::abort(); // the operations keep items small enough
	}
	if (t.empty()) {
		if (dry_) {
			return;
		}
		t.root = make_node(t.id, 0);
	}
	Node* n = root_of(t, true);
	std::vector<std::pair<Node*, std::size_t>> path;
	while (n != nullptr && n->level != 0) {
		const std::size_t i = child_index(*n, key);
		path.emplace_back(n, i);
		n = child_of(t, *n, i, true);
	}
	if (n == nullptr || dry_) {
		return;
	}
	const std::size_t at = lower(*n, key);
	if (at < n->e.size() && compare(K(n->e[at].key), key) == 0) {
		n->bytes -= cost(*n, n->e[at]);
		n->e[at].value = S(value);
	} else {
		n->e.insert(n->e.begin() + std::ptrdiff_t(at),
		            Node::Entry{.key = S(key), .value = S(value), .child = {}, .ptr = {}});
		t.items++;
	}
	n->bytes += cost(*n, n->e[at]);
	changed_any_ = true;
	if (n->bytes > capacity()) {
		split(t, path, n);
	}
}

void Engine::erase(Tree& t, Key key)
{
	Node* n = root_of(t, true);
	std::vector<std::pair<Node*, std::size_t>> path;
	while (n != nullptr && n->level != 0) {
		const std::size_t i = child_index(*n, key);
		path.emplace_back(n, i);
		n = child_of(t, *n, i, true);
	}
	if (n == nullptr || dry_) {
		return;
	}
	const std::size_t at = lower(*n, key);
	if (at >= n->e.size() || compare(K(n->e[at].key), key) != 0) {
		return;
	}
	n->bytes -= cost(*n, n->e[at]);
	n->e.erase(n->e.begin() + std::ptrdiff_t(at));
	t.items--;
	changed_any_ = true;
	// A small leaf takes its right neighbour's items, if that one is in memory.
	if (!n->e.empty() && !path.empty() && n->bytes < capacity() / 4) {
		Node* parent = path.back().first;
		const std::size_t i = path.back().second;
		if (i + 1 < parent->e.size() && parent->e[i + 1].child &&
		    parent->e[i + 1].child->bytes + n->bytes <= capacity() / 2) {
			const Ref right = parent->e[i + 1].child;
			n->e.insert(n->e.end(), right->e.begin(), right->e.end());
			n->bytes += right->bytes;
			if (right->txn != owner_ || !right->disk.null()) {
				dead_->push_back(right);
			}
			parent->bytes -= cost(*parent, parent->e[i + 1]);
			parent->e.erase(parent->e.begin() + std::ptrdiff_t(i + 1));
		}
	}
	// An empty node goes, and so does its parent if that was all it had.
	while (n->e.empty()) {
		if (path.empty()) {
			t.root.reset();
			t.ptr = Pointer{};
			return;
		}
		Node* parent = path.back().first;
		const std::size_t i = path.back().second;
		path.pop_back();
		if (i == 0 && parent->e.size() > 1) {
			// The next one takes the lower bound over, so that smaller keys still fit below it.
			parent->bytes -= cost(*parent, parent->e[1]);
			parent->e[1].key = parent->e[0].key;
			parent->bytes += cost(*parent, parent->e[1]);
		}
		parent->bytes -= cost(*parent, parent->e[i]);
		parent->e.erase(parent->e.begin() + std::ptrdiff_t(i));
		n = parent;
	}
	// A root with one child: the child is the root.
	while (t.root->level != 0 && t.root->e.size() == 1 && t.root->e[0].child) {
		const Ref child = t.root->e[0].child;
		t.root = child;
	}
}

std::size_t Engine::dirty_count(const Ref& n) const
{
	if (!n || !n->disk.null()) {
		return 0;
	}
	std::size_t count = 1;
	for (const Node::Entry& e : n->e) {
		count += dirty_count(e.child);
	}
	return count;
}

// Every node of the tree into memory. False: a miss, or a node that cannot be read.
bool Engine::walk_all(Tree& t, std::vector<Ref>* nodes)
{
	if (t.empty()) {
		return true;
	}
	if (root_of(t, false) == nullptr) {
		return false;
	}
	bool all = true;
	std::vector<Ref> stack{t.root};
	while (!stack.empty()) {
		const Ref n = stack.back();
		stack.pop_back();
		if (nodes != nullptr) {
			nodes->push_back(n);
		}
		for (std::size_t i = 0; n->level != 0 && i < n->e.size(); i++) {
			if (child_of(t, *n, i, false) == nullptr) {
				all = false;
			} else {
				stack.push_back(n->e[i].child);
			}
		}
	}
	return all;
}

void Engine::trim(std::size_t keep)
{
	if (live_nodes_ <= keep) {
		return;
	}
	// One that is written and not durable yet may have to be written again (§4.9).
	const auto settled = [this](const Node& n) { return !n.disk.null() && n.disk.txn <= durable_; };
	const auto drop = [&settled](auto&& self, Node& n) -> void {
		for (Node::Entry& e : n.e) {
			if (!e.child) {
				continue;
			}
			if (settled(*e.child) && e.child.use_count() == 1) {
				e.ptr = e.child->disk;
				e.child.reset();
			} else {
				self(self, *e.child);
			}
		}
	};
	for (auto& [id, t] : trees_) {
		if (!t.root) {
			continue;
		}
		if (settled(*t.root) && t.root.use_count() == 1) {
			t.ptr = t.root->disk;
			t.root.reset();
		} else {
			drop(drop, *t.root);
		}
	}
	arrived_.clear();
}

} // namespace kaos::kfs
