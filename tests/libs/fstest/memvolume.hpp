// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A file system in memory, for the tests of the server library (LLD-06.2 §8). It can be told to
// miss: the first question about a node that it has not "read" yet answers Miss, as a volume on a
// disk does, so that a call which changed something before its last step is found.
#pragma once

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <kaos/fsserver/volume.hpp>
#include <map>
#include <set>
#include <vector>

// Records are filled by name here, the rest by their defaults.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wmissing-designated-field-initializers"

namespace kaos::test {

using fsserver::Ino;
using fsserver::Step;

class MemVolume : public fsserver::Volume
{
  public:
	struct Node {
		uint32_t mode = 0, links = 0, held = 0;
		Ino parent = 0; // of a directory
		std::map<std::string, Ino, std::less<>> entries;
		std::string data; // a file's bytes, a link's text
		std::map<std::string, std::pair<uint32_t, std::string>, std::less<>> attrs;
		uint64_t version = 1;
		int64_t created = 0, modified = 0;
	};

	MemVolume() { nodes_[1] = {.mode = KAOS_MODE_DIR | 0755, .links = 1, .parent = 1}; }

	static constexpr uint64_t kAttrMax = 1 << 20;
	bool read_only = false;
	bool missing = false; // each node misses once after forget()
	uint64_t capacity = ~uint64_t{0};
	bool maps = false; // MAP is answered, with no memory
	uint64_t txn = 1, durable = 0;
	uint32_t misses = 0, changes = 0;
	void forget() { loaded_.clear(); }
	// The server has died: nothing is held any more, and what had no name is gone, as after a
	// mount.
	void restart()
	{
		std::erase_if(nodes_, [](const auto& n) { return n.second.links == 0; });
		for (auto& [ino, n] : nodes_) {
			n.held = 0;
		}
	}
	const std::map<Ino, Node>& nodes() const { return nodes_; }
	const Node* node(Ino ino) const
	{
		const auto it = nodes_.find(ino);
		return it == nodes_.end() ? nullptr : &it->second;
	}

	// For a test's own setup, without the library: "a/b/c", directories made on the way.
	Ino make(std::string_view path, uint32_t mode, std::string_view data = {})
	{
		Ino at = 1;
		while (!path.empty()) {
			const size_t stop = std::min(path.find('/'), path.size());
			const std::string_view name = path.substr(0, stop);
			path.remove_prefix(std::min(stop + 1, path.size()));
			const bool last = path.empty();
			const auto it = nodes_[at].entries.find(name);
			if (it != nodes_[at].entries.end()) {
				at = it->second;
				continue;
			}
			Ino made = 0;
			add(at, name, last ? mode : KAOS_MODE_DIR | 0755, last ? data : std::string_view{},
			    made);
			at = made;
		}
		return at;
	}
	Ino find(std::string_view path) const
	{
		Ino at = 1;
		while (!path.empty()) {
			const size_t stop = std::min(path.find('/'), path.size());
			const Node& n = nodes_.at(at);
			const auto it = n.entries.find(path.substr(0, stop));
			if (it == n.entries.end()) {
				return 0;
			}
			at = it->second;
			path.remove_prefix(std::min(stop + 1, path.size()));
		}
		return at;
	}

	Ino root() const override { return 1; }
	uint32_t capabilities() const override
	{
		return KAOS_FS_HAS_ATTR | (read_only ? KAOS_FS_IS_READONLY : 0);
	}
	Step info(kaos_fs_info& out) override
	{
		out = {};
		out.root = 1;
		out.block_size = 4096;
		out.nodes = nodes_.size();
		std::snprintf(out.fs_name, sizeof out.fs_name, "mem");
		std::snprintf(out.volume_name, sizeof out.volume_name, "Memory");
		return {};
	}
	Step stat(Ino ino, kaos_node_info& out) override
	{
		Node* n = nullptr;
		if (const Step s = get(ino, n); !s.done()) {
			return s;
		}
		out = {};
		out.ino = ino;
		out.size = n->data.size();
		out.allocated = (n->data.size() + 4095) & ~uint64_t{4095};
		out.data_version = n->version;
		out.created = n->created;
		out.modified = n->modified;
		out.mode = n->mode;
		out.links = n->links;
		out.flags = n->attrs.empty() ? 0 : KAOS_NODE_HAS_ATTRIBUTES;
		out.io_size = 4096;
		return {};
	}
	Step lookup(Ino dir, std::string_view name, Ino& out) override
	{
		Node* d = nullptr;
		if (const Step s = directory(dir, d); !s.done()) {
			return s;
		}
		const auto it = d->entries.find(name);
		if (it == d->entries.end()) {
			return Step::fail(fsserver::kEntryNotFound);
		}
		out = it->second;
		return {};
	}
	Step parent(Ino dir, Ino& out) override
	{
		Node* d = nullptr;
		if (const Step s = directory(dir, d); !s.done()) {
			return s;
		}
		out = d->parent;
		return {};
	}
	Step name_of(Ino ino, Ino& dir, std::string& name) override
	{
		for (const auto& [at, n] : nodes_) {
			for (const auto& [text, child] : n.entries) {
				if (child == ino) {
					dir = at;
					name = text;
					return {};
				}
			}
		}
		return Step::fail(fsserver::kEntryNotFound);
	}
	Step read_dir(Ino dir, uint64_t cookie, fsserver::DirEntry& out) override
	{
		Node* d = nullptr;
		if (const Step s = directory(dir, d); !s.done()) {
			return s;
		}
		// The cookie is how many entries came before: names are kept in order.
		auto it = d->entries.begin();
		for (uint64_t i = 0; i < cookie && it != d->entries.end(); i++) {
			++it;
		}
		out = {};
		if (it != d->entries.end()) {
			const uint32_t type = nodes_[it->second].mode & KAOS_MODE_TYPE;
			out.ino = it->second;
			out.type = uint8_t(type >> 12);
			out.name = it->first;
			out.next = cookie + 1;
		}
		return {};
	}
	Step read_link(Ino ino, std::string& text) override
	{
		Node* n = nullptr;
		if (const Step s = get(ino, n); !s.done()) {
			return s;
		}
		if ((n->mode & KAOS_MODE_TYPE) != KAOS_MODE_LINK) {
			return Step::fail(fsserver::kBadValue);
		}
		text = n->data;
		return {};
	}
	Step read(Ino ino, uint64_t offset, std::span<uint8_t> to, uint32_t& count) override
	{
		Node* n = nullptr;
		if (const Step s = get(ino, n); !s.done()) {
			return s;
		}
		if ((n->mode & KAOS_MODE_TYPE) == KAOS_MODE_DIR) {
			return Step::fail(fsserver::kIsADirectory);
		}
		count = offset >= n->data.size()
		            ? 0
		            : uint32_t(std::min<uint64_t>(to.size(), n->data.size() - offset));
		std::memcpy(to.data(), n->data.data() + offset, count);
		return {};
	}

	Step create(Ino dir, std::string_view name, uint32_t mode, std::string_view text,
	            Ino& out) override
	{
		Node* d = nullptr;
		if (const Step s = change(dir, d, true); !s.done()) {
			return s;
		}
		if (d->entries.contains(name)) {
			return Step::fail(fsserver::kFileExists);
		}
		add(dir, name, mode, text, out);
		return {};
	}
	Step link(Ino dir, std::string_view name, Ino ino) override
	{
		Node *d = nullptr, *n = nullptr;
		if (const Step s = get(ino, n); !s.done()) {
			return s;
		}
		if (const Step s = change(dir, d, true); !s.done()) {
			return s;
		}
		if (d->entries.contains(name)) {
			return Step::fail(fsserver::kFileExists);
		}
		d->entries.emplace(name, ino);
		n->links++;
		return {};
	}
	Step remove(Ino dir, std::string_view name) override
	{
		Node* d = nullptr;
		if (const Step s = change(dir, d, true); !s.done()) {
			return s;
		}
		const auto it = d->entries.find(name);
		if (it == d->entries.end()) {
			return Step::fail(fsserver::kEntryNotFound);
		}
		if (!nodes_[it->second].entries.empty()) {
			return Step::fail(fsserver::kDirectoryNotEmpty);
		}
		const Ino ino = it->second;
		d->entries.erase(it);
		unlink(ino);
		return {};
	}
	Step rename(Ino from, std::string_view old_name, Ino to, std::string_view new_name) override
	{
		Node *a = nullptr, *b = nullptr;
		if (const Step s = directory(to, b); !s.done()) {
			return s;
		}
		if (const Step s = change(from, a, true); !s.done()) {
			return s;
		}
		const auto it = a->entries.find(old_name);
		if (it == a->entries.end()) {
			return Step::fail(fsserver::kEntryNotFound);
		}
		const Ino ino = it->second;
		const bool dir = (nodes_[ino].mode & KAOS_MODE_TYPE) == KAOS_MODE_DIR;
		if (const auto there = b->entries.find(new_name); there != b->entries.end()) {
			const Node& old = nodes_[there->second];
			const bool old_dir = (old.mode & KAOS_MODE_TYPE) == KAOS_MODE_DIR;
			if (old_dir != dir) {
				return Step::fail(dir ? fsserver::kNotADirectory : fsserver::kIsADirectory);
			}
			if (!old.entries.empty()) {
				return Step::fail(fsserver::kDirectoryNotEmpty);
			}
			const Ino gone = there->second;
			b->entries.erase(there);
			unlink(gone);
		}
		a->entries.erase(a->entries.find(old_name));
		b->entries.emplace(new_name, ino);
		if (dir) {
			nodes_[ino].parent = to;
		}
		return {};
	}
	Step write(Ino ino, uint64_t offset, std::span<const uint8_t> from, uint32_t& count) override
	{
		Node* n = nullptr;
		if (const Step s = change(ino, n, false); !s.done()) {
			return s;
		}
		const uint64_t room = capacity > used() ? capacity - used() : 0;
		const uint64_t grow =
		    offset + from.size() > n->data.size() ? offset + from.size() - n->data.size() : 0;
		count = uint32_t(grow <= room ? from.size()
		                              : from.size() - std::min<uint64_t>(from.size(), grow - room));
		if (count != 0) {
			if (offset + count > n->data.size()) {
				n->data.resize(offset + count);
			}
			std::memcpy(n->data.data() + offset, from.data(), count);
			n->version++;
		}
		return {};
	}
	Step preallocate(Ino ino, uint64_t offset, uint64_t length) override
	{
		Node* n = nullptr;
		if (const Step s = change(ino, n, false); !s.done()) {
			return s;
		}
		const uint64_t end = offset + length, have = n->data.size();
		if (end > have && end - have > capacity - std::min(capacity, used())) {
			return Step::fail(fsserver::kDeviceFull);
		}
		n->data.resize(std::max(end, have));
		n->version++;
		return {};
	}
	Step set_stat(Ino ino, const fsserver::Change& c) override
	{
		Node* n = nullptr;
		if (const Step s = change(ino, n, false); !s.done()) {
			return s;
		}
		if ((c.mask & KAOS_FS_SET_MODE) != 0) {
			n->mode = (n->mode & KAOS_MODE_TYPE) | (c.mode & 07777);
		}
		if ((c.mask & KAOS_FS_SET_SIZE) != 0) {
			if (c.size > n->data.size() &&
			    c.size - n->data.size() > capacity - std::min(capacity, used())) {
				return Step::fail(fsserver::kDeviceFull);
			}
			n->data.resize(c.size);
			n->version++;
		}
		if ((c.mask & KAOS_FS_SET_MODIFIED) != 0) {
			n->modified = c.modified;
		}
		if ((c.mask & KAOS_FS_SET_CREATED) != 0) {
			n->created = c.created;
		}
		return {};
	}
	Step map(Ino, uint64_t, bool, uint64_t& first, uint64_t& bytes, uint64_t& memory) override
	{
		first = bytes = memory = 0;
		return maps ? Step{} : Step::fail(fsserver::kNotSupported);
	}
	Step sync(Ino, bool) override
	{
		durable = txn++;
		return {};
	}

	Step attr_info(Ino ino, std::string_view name, uint32_t& type, uint64_t& size) override
	{
		Node* n = nullptr;
		if (const Step s = get(ino, n); !s.done()) {
			return s;
		}
		const auto it = n->attrs.find(name);
		if (it == n->attrs.end()) {
			return Step::fail(fsserver::kEntryNotFound);
		}
		type = it->second.first;
		size = it->second.second.size();
		return {};
	}
	Step attr_read(Ino ino, std::string_view name, uint64_t offset, std::span<uint8_t> to,
	               uint32_t& type, uint64_t& size, uint32_t& count) override
	{
		if (const Step s = attr_info(ino, name, type, size); !s.done()) {
			return s;
		}
		const std::string& value = nodes_[ino].attrs.find(name)->second.second;
		count = offset >= value.size()
		            ? 0
		            : uint32_t(std::min<uint64_t>(to.size(), value.size() - offset));
		std::memcpy(to.data(), value.data() + offset, count);
		return {};
	}
	Step attr_write(Ino ino, std::string_view name, uint32_t type, uint64_t offset,
	                std::span<const uint8_t> from, bool truncate, uint32_t& count) override
	{
		Node* n = nullptr;
		if (const Step s = change(ino, n, false); !s.done()) {
			return s;
		}
		if (offset > kAttrMax || from.size() > kAttrMax - offset) {
			return Step::fail(fsserver::kDeviceFull); // as a real volume's limit
		}
		auto& [old_type, value] = n->attrs[std::string(name)];
		old_type = type;
		if (truncate) {
			value.clear();
		}
		if (offset + from.size() > value.size()) {
			value.resize(offset + from.size());
		}
		std::memcpy(value.data() + offset, from.data(), from.size());
		count = uint32_t(from.size());
		return {};
	}
	Step attr_remove(Ino ino, std::string_view name) override
	{
		Node* n = nullptr;
		if (const Step s = change(ino, n, false); !s.done()) {
			return s;
		}
		const auto it = n->attrs.find(name);
		if (it == n->attrs.end()) {
			return Step::fail(fsserver::kEntryNotFound);
		}
		n->attrs.erase(it);
		return {};
	}
	Step attr_rename(Ino ino, std::string_view from, std::string_view to) override
	{
		Node* n = nullptr;
		if (const Step s = change(ino, n, false); !s.done()) {
			return s;
		}
		const auto it = n->attrs.find(from);
		if (it == n->attrs.end()) {
			return Step::fail(fsserver::kEntryNotFound);
		}
		auto value = it->second;
		n->attrs.erase(it);
		n->attrs[std::string(to)] = value;
		return {};
	}
	Step attr_list(Ino ino, uint64_t cookie, fsserver::AttrEntry& out) override
	{
		Node* n = nullptr;
		if (const Step s = get(ino, n); !s.done()) {
			return s;
		}
		auto it = n->attrs.begin();
		for (uint64_t i = 0; i < cookie && it != n->attrs.end(); i++) {
			++it;
		}
		out = {};
		if (it != n->attrs.end()) {
			out.name = it->first;
			out.type = it->second.first;
			out.size = it->second.second.size();
			out.next = cookie + 1;
		}
		return {};
	}

	void hold(Ino ino) override { nodes_[ino].held++; }
	void release(Ino ino) override
	{
		const auto it = nodes_.find(ino);
		if (it != nodes_.end() && --it->second.held == 0 && it->second.links == 0) {
			nodes_.erase(it);
		}
	}
	bool exists(Ino ino) override { return nodes_.contains(ino); }
	uint64_t open_txn() const override { return txn; }
	uint64_t durable_txn() const override { return durable; }

  private:
	Step get(Ino ino, Node*& out)
	{
		const auto it = nodes_.find(ino);
		if (it == nodes_.end()) {
			return Step::fail(fsserver::kEntryNotFound);
		}
		if (missing && loaded_.insert(ino).second) {
			misses++;
			return Step::missed();
		}
		out = &it->second;
		return {};
	}
	Step directory(Ino ino, Node*& out)
	{
		const Step s = get(ino, out);
		if (s.done() && (out->mode & KAOS_MODE_TYPE) != KAOS_MODE_DIR) {
			return Step::fail(fsserver::kNotADirectory);
		}
		return s;
	}
	Step change(Ino ino, Node*& out, bool dir)
	{
		if (read_only) {
			return Step::fail(fsserver::kReadOnlyDevice);
		}
		const Step s = dir ? directory(ino, out) : get(ino, out);
		changes += s.done() ? 1 : 0;
		return s;
	}
	void add(Ino dir, std::string_view name, uint32_t mode, std::string_view text, Ino& out)
	{
		out = next_++;
		Node n{.mode = mode, .links = 1, .data = std::string(text)};
		n.parent = (mode & KAOS_MODE_TYPE) == KAOS_MODE_DIR ? dir : 0;
		nodes_[out] = n;
		nodes_[dir].entries.emplace(name, out);
		loaded_.insert(out);
	}
	void unlink(Ino ino)
	{
		Node& n = nodes_[ino];
		if (--n.links == 0 && n.held == 0) {
			nodes_.erase(ino);
		}
	}
	uint64_t used() const
	{
		uint64_t bytes = 0;
		for (const auto& [ino, n] : nodes_) {
			bytes += n.data.size();
		}
		return bytes;
	}

	std::map<Ino, Node> nodes_;
	std::set<Ino> loaded_;
	Ino next_ = 2;
};

} // namespace kaos::test

#pragma clang diagnostic pop
