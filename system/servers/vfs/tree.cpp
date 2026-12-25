// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "tree.hpp"

#include <algorithm>
#include <cstring>
#if defined(KAOS_VFS_TEST_ORDERS)
#include <kaos/service/service.hpp>
#endif

namespace kaos::vfs {

using fsserver::Ino;
using fsserver::Step;

Ino TreeVolume::add(std::string_view path, uint32_t mode, uint64_t tag)
{
	Ino at = 1;
	while (!path.empty()) {
		const size_t stop = path.find('/');
		const std::string_view name = path.substr(0, stop);
		path.remove_prefix(stop == std::string_view::npos ? path.size() : stop + 1);
		const bool last = path.empty();
		if (name.empty() || name.size() > KAOS_FS_NAME_MAX) {
			return 0;
		}
		Node& d = nodes_[at];
		if ((d.mode & KAOS_MODE_TYPE) != KAOS_MODE_DIR) {
			return 0;
		}
		const auto it = d.entries.find(name);
		if (it != d.entries.end()) {
			at = it->second;
			if (last && (nodes_[at].mode & KAOS_MODE_TYPE) != (mode & KAOS_MODE_TYPE)) {
				return 0;
			}
			if (last) {
				nodes_[at].tag = tag;
			}
			continue;
		}
		const Ino made = next_++;
		d.entries.emplace(std::string(name), made);
		nodes_[made] = {.mode = last ? mode : KAOS_MODE_DIR | 0555U,
		                .parent = at,
		                .name = std::string(name),
		                .tag = last ? tag : 0,
		                .bytes = {},
		                .entries = {}};
		at = made;
	}
	return at == 1 ? 0 : at;
}

Ino TreeVolume::find(std::string_view path) const
{
	Ino at = 1;
	while (!path.empty()) {
		const size_t stop = path.find('/');
		const std::string_view name = path.substr(0, stop);
		path.remove_prefix(stop == std::string_view::npos ? path.size() : stop + 1);
		const Node* d = directory(at);
		if (d == nullptr) {
			return 0;
		}
		const auto it = d->entries.find(name);
		if (it == d->entries.end()) {
			return 0;
		}
		at = it->second;
	}
	return at;
}

Ino TreeVolume::text(std::string_view path, std::string bytes)
{
	const Ino ino = add(path, KAOS_MODE_FILE | 0444U);
	if (ino != 0) {
		Node& n = nodes_[ino];
		n.version += n.bytes == bytes ? 0 : 1;
		n.bytes = std::move(bytes);
	}
	return ino;
}

bool TreeVolume::take_away(std::string_view path)
{
	const Ino ino = find(path);
	const Node* n = node(ino);
	if (ino <= 1 || n == nullptr || !n->entries.empty()) {
		return false;
	}
	nodes_[n->parent].entries.erase(n->name);
	nodes_.erase(ino);
	return true;
}

bool TreeVolume::tag(Ino ino, uint64_t& out) const
{
	const Node* n = node(ino);
	if (n == nullptr) {
		return false;
	}
	out = n->tag;
	return true;
}

std::string TreeVolume::path_of(Ino ino) const
{
	std::string path;
	for (const Node* n = node(ino); n != nullptr && ino != 1; ino = n->parent, n = node(ino)) {
		path.insert(0, path.empty() ? n->name : n->name + "/");
	}
	return path;
}

Step TreeVolume::info(kaos_fs_info& out)
{
	out = {};
	out.flags = capabilities();
	out.root = 1;
	out.block_size = 4096;
	out.nodes = nodes_.size();
	const size_t n = std::min(std::strlen(name_), sizeof out.volume_name - 1);
	std::memcpy(out.volume_name, name_, n);
	std::memcpy(out.fs_name, "vfs", 4);
	return {};
}

Step TreeVolume::stat(Ino ino, kaos_node_info& out)
{
	const Node* n = node(ino);
	if (n == nullptr) {
		return Step::fail(fsserver::kEntryNotFound);
	}
	out = {};
	out.ino = ino;
	out.data_version = n->version;
	out.size = n->bytes.size();
	out.created = out.modified = out.changed = out.accessed = now_;
	out.mode = n->mode;
	out.links = 1;
	out.io_size = 4096;
	return {};
}

Step TreeVolume::lookup(Ino dir, std::string_view name, Ino& out)
{
#if defined(KAOS_VFS_TEST_ORDERS)
	if (name == "die!") { // only in a test's build (tests/h3): the vfs itself faults
		*reinterpret_cast<volatile uint64_t*>(
		    const_cast<kaos_startup_header*>(&service::self().startup.header())) = 1; // read-only
	}
#endif
	const Node* d = directory(dir);
	if (d == nullptr) {
		return Step::fail(fsserver::kNotADirectory);
	}
	const auto it = d->entries.find(name);
	if (it == d->entries.end()) {
		return Step::fail(fsserver::kEntryNotFound);
	}
	out = it->second;
	return {};
}

Step TreeVolume::parent(Ino dir, Ino& out)
{
	const Node* d = directory(dir);
	if (d == nullptr) {
		return Step::fail(fsserver::kNotADirectory);
	}
	out = d->parent;
	return {};
}

Step TreeVolume::name_of(Ino ino, Ino& dir, std::string& name)
{
	const Node* n = node(ino);
	if (n == nullptr || ino == 1) {
		return Step::fail(fsserver::kEntryNotFound);
	}
	dir = n->parent;
	name = n->name;
	return {};
}

// The cookie is the number of the entry told last: numbers only grow, and names are few, so the
// next one is looked for among all. A listing goes on rightly while entries come and go.
Step TreeVolume::read_dir(Ino dir, uint64_t cookie, fsserver::DirEntry& out)
{
	out = {};
	const Node* d = directory(dir);
	if (d == nullptr) {
		return Step::fail(fsserver::kNotADirectory);
	}
	// The cookie is the number of the node that was told last, and numbers only grow: what comes
	// or goes between two pieces neither hides a name that stays nor tells it twice.
	const std::pair<const std::string, Ino>* best = nullptr;
#if defined(KAOS_VFS_FLAW_TREE_PLACE)
	uint64_t place = 0; // the flaw: a place in the order of the names, which shifts
	for (const auto& e : d->entries) {
		if (place++ == cookie) {
			best = &e;
		}
	}
#else
	for (const auto& e : d->entries) {
		if (e.second > cookie && (best == nullptr || e.second < best->second)) {
			best = &e;
		}
	}
#endif
	if (best != nullptr) {
		out.ino = best->second;
		out.type = uint8_t((nodes_.at(best->second).mode & KAOS_MODE_TYPE) >> 12);
		out.name = best->first;
		out.next = best->second;
#if defined(KAOS_VFS_FLAW_TREE_PLACE)
		out.next = cookie + 1;
#endif
	}
	return {};
}

Step TreeVolume::read(Ino ino, uint64_t offset, std::span<uint8_t> to, uint32_t& count)
{
	count = 0;
	const Node* n = node(ino);
	if (n == nullptr) {
		return Step::fail(fsserver::kEntryNotFound);
	}
	if ((n->mode & KAOS_MODE_TYPE) == KAOS_MODE_FILE) {
		const uint64_t from = std::min<uint64_t>(offset, n->bytes.size());
		count = uint32_t(std::min<uint64_t>(to.size(), n->bytes.size() - from));
		std::copy_n(n->bytes.begin() + ptrdiff_t(from), count, to.begin());
		return {};
	}
	// A device is read at its driver (DEVICE), not here.
	return Step::fail((n->mode & KAOS_MODE_TYPE) == KAOS_MODE_DIR ? fsserver::kIsADirectory
	                                                              : fsserver::kNotSupported);
}

} // namespace kaos::vfs
