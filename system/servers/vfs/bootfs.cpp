// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "bootfs.hpp"

#include <algorithm>
#include <cstring>

namespace kaos::vfs {

using fsserver::Ino;
using fsserver::Step;

bool BootVolume::open(bootfs::Bytes image, int64_t now)
{
	if (bootfs::Bootfs::open(image, image_) != bootfs::BootfsError::Ok) {
		return false;
	}
	bytes_ = image.size();
	now_ = now;
	dirs_.clear();
	by_path_.clear();
	dirs_.push_back({.path = {}, .first = 0, .last = image_.count() - 1, .parent = 0});
	// The names are in order, so a directory's entries are one run of them.
	for (uint32_t i = 0; i < image_.count(); i++) {
		const std::string_view name = view(image_.name(i));
		uint32_t parent = 0;
		for (size_t at = name.find('/'); at != std::string_view::npos;
		     at = name.find('/', at + 1)) {
			const std::string_view path = name.substr(0, at);
			auto [it, is_new] = by_path_.try_emplace(path, uint32_t(dirs_.size()));
			if (is_new) {
				dirs_.push_back({.path = path, .first = i, .last = i, .parent = parent});
			}
			dirs_[it->second].last = i;
			parent = it->second;
		}
	}
	return true;
}

const BootVolume::Dir* BootVolume::dir(Ino node) const
{
	if (node == kRoot) {
		return dirs_.empty() ? nullptr : dirs_.data();
	}
	return node > kDirectory && node - kDirectory < dirs_.size() ? &dirs_[node - kDirectory]
	                                                             : nullptr;
}
bool BootVolume::file(Ino node, uint32_t& index) const
{
	if (node == 0 || node > image_.count()) {
		return false;
	}
	index = uint32_t(node - 1);
	return true;
}

Step BootVolume::info(kaos_fs_info& out)
{
	out = {};
	out.flags = capabilities();
	out.root = kRoot;
	out.block_size = bootfs::kPage;
	out.blocks = bytes_ / bootfs::kPage;
	out.nodes = image_.count() + dirs_.size();
	std::memcpy(out.fs_name, "bootfs", 7);
	std::memcpy(out.volume_name, "bootfs", 7);
	return {};
}

Step BootVolume::stat(Ino node, kaos_node_info& out)
{
	out = {};
	out.ino = node;
	out.data_version = 1; // for ever
	out.created = out.modified = out.changed = out.accessed = now_;
	out.links = 1;
	out.io_size = bootfs::kPage;
	uint32_t index = 0;
	if (dir(node) != nullptr) {
		out.mode = KAOS_MODE_DIR | 0555U;
		return {};
	}
	if (!file(node, index)) {
		return Step::fail(fsserver::kEntryNotFound);
	}
	const bootfs::Entry e = image_.entry(index);
	out.mode = KAOS_MODE_FILE | ((e.flags & KAOS_BOOTFS_EXEC) != 0 ? 0555U : 0444U);
	out.size = e.size;
	out.allocated = bootfs::round_up_page(e.size);
	out.flags = e.attr_count != 0 ? uint32_t{KAOS_NODE_HAS_ATTRIBUTES} : 0U;
	return {};
}

Step BootVolume::lookup(Ino directory, std::string_view name, Ino& out)
{
	const Dir* d = dir(directory);
	if (d == nullptr) {
		return Step::fail(fsserver::kNotADirectory);
	}
	if (name.empty() || name.size() + d->path.size() + 1 > KAOS_BOOTFS_MAX_PATH) {
		return Step::fail(fsserver::kEntryNotFound);
	}
	char path[KAOS_BOOTFS_MAX_PATH + 1];
	size_t n = 0;
	if (!d->path.empty()) {
		std::memcpy(path, d->path.data(), d->path.size());
		n = d->path.size();
		path[n++] = '/';
	}
	std::memcpy(path + n, name.data(), name.size());
	n += name.size();
	if (const auto found = image_.find(kstd::StrView(path, n)); found) {
		out = Ino{*found} + 1;
		return {};
	}
	if (const auto it = by_path_.find(std::string_view(path, n)); it != by_path_.end()) {
		out = ino_of(it->second);
		return {};
	}
	return Step::fail(fsserver::kEntryNotFound);
}

Step BootVolume::parent(Ino directory, Ino& out)
{
	const Dir* d = dir(directory);
	if (d == nullptr) {
		return Step::fail(fsserver::kNotADirectory);
	}
	out = ino_of(d->parent);
	return {};
}

Step BootVolume::name_of(Ino node, Ino& directory, std::string& name)
{
	std::string_view path;
	uint32_t index = 0;
	if (const Dir* d = dir(node); d != nullptr) {
		if (node == kRoot) {
			return Step::fail(fsserver::kEntryNotFound);
		}
		path = d->path;
	} else if (file(node, index)) {
		path = view(image_.name(index));
	} else {
		return Step::fail(fsserver::kEntryNotFound);
	}
	const size_t slash = path.rfind('/');
	if (slash == std::string_view::npos) {
		directory = kRoot;
		name = path;
	} else {
		directory = ino_of(by_path_.at(path.substr(0, slash)));
		name = path.substr(slash + 1);
	}
	return {};
}

// The cookie is an entry's index + 1. A subdirectory is told at its first entry, and the entry
// after its last is where it goes on.
Step BootVolume::read_dir(Ino directory, uint64_t cookie, fsserver::DirEntry& out)
{
	out = {};
	const Dir* d = dir(directory);
	if (d == nullptr) {
		return Step::fail(fsserver::kNotADirectory);
	}
	const uint64_t at = cookie == 0 ? d->first : cookie - 1;
	if (image_.count() == 0 || at < d->first || at > d->last) {
		return {}; // the end
	}
	const auto index = uint32_t(at);
	std::string_view rest = view(image_.name(index));
	rest.remove_prefix(d->path.empty() ? 0 : d->path.size() + 1);
	const size_t slash = rest.find('/');
	if (slash == std::string_view::npos) {
		out.ino = Ino{index} + 1;
		out.type = uint8_t(KAOS_MODE_FILE >> 12);
		out.name = rest;
		out.next = at + 2;
		return {};
	}
	const std::string_view whole = view(image_.name(index));
	const uint32_t child = by_path_.at(whole.substr(0, whole.size() - rest.size() + slash));
	out.ino = ino_of(child);
	out.type = uint8_t(KAOS_MODE_DIR >> 12);
	out.name = rest.substr(0, slash);
#if defined(KAOS_BOOTFS_FLAW_DIR_TWICE)
	out.next = at + 2;
#else
	out.next = uint64_t{dirs_[child].last} + 2;
#endif
	return {};
}

Step BootVolume::read(Ino node, uint64_t offset, std::span<uint8_t> to, uint32_t& count)
{
	uint32_t index = 0;
	if (dir(node) != nullptr) {
		return Step::fail(fsserver::kIsADirectory);
	}
	if (!file(node, index)) {
		return Step::fail(fsserver::kEntryNotFound);
	}
	const bootfs::Bytes data = image_.data(index);
	const size_t n = offset < data.size() ? std::min<size_t>(to.size(), data.size() - offset) : 0;
	if (n != 0) {
		std::memcpy(to.data(), data.data() + offset, n);
	}
	count = uint32_t(n);
	return {};
}

Step BootVolume::attr_info(Ino node, std::string_view name, uint32_t& type, uint64_t& size)
{
	uint32_t index = 0;
	if (!file(node, index)) {
		return Step::fail(fsserver::kEntryNotFound);
	}
	const auto a = image_.attr(index, kstd::StrView(name.data(), name.size()));
	if (!a) {
		return Step::fail(fsserver::kEntryNotFound);
	}
	type = a->type;
	size = a->value.size();
	return {};
}

Step BootVolume::attr_read(Ino node, std::string_view name, uint64_t offset, std::span<uint8_t> to,
                           uint32_t& type, uint64_t& size, uint32_t& count)
{
	uint32_t index = 0;
	if (!file(node, index)) {
		return Step::fail(fsserver::kEntryNotFound);
	}
	const auto a = image_.attr(index, kstd::StrView(name.data(), name.size()));
	if (!a) {
		return Step::fail(fsserver::kEntryNotFound);
	}
	type = a->type;
	size = a->value.size();
	const size_t n =
	    offset < a->value.size() ? std::min<size_t>(to.size(), a->value.size() - offset) : 0;
	if (n != 0) {
		std::memcpy(to.data(), a->value.data() + offset, n);
	}
	count = uint32_t(n);
	return {};
}

Step BootVolume::attr_list(Ino node, uint64_t cookie, fsserver::AttrEntry& out)
{
	out = {};
	uint32_t index = 0;
	if (!file(node, index) || cookie >= image_.attr_count(index)) {
		return {}; // a directory has none
	}
	const bootfs::AttrView a = image_.attr_at(index, uint32_t(cookie));
	out.name = view(a.name);
	out.type = a.type;
	out.size = a.value.size();
	out.next = cookie + 1;
	return {};
}

Step BootVolume::map(Ino node, uint64_t /*offset*/, bool write, uint64_t& first, uint64_t& bytes,
                     uint64_t& memory)
{
	uint32_t index = 0;
	if (!file(node, index)) {
		return Step::fail(dir(node) != nullptr ? fsserver::kIsADirectory
		                                       : fsserver::kEntryNotFound);
	}
	if (write) {
		return Step::fail(fsserver::kReadOnlyDevice);
	}
	const bootfs::Bytes data = image_.data(index);
	// A program may map what is behind the end, too: it learns here where that is.
	if (data.size() == 0 || !slice) {
		return Step::fail(slice ? fsserver::kBadValue : fsserver::kNotSupported);
	}
	first = 0;
	bytes = bootfs::round_up_page(data.size());
	memory = slice(image_.entry(index).data_offset / bootfs::kPage, bytes / bootfs::kPage);
	return memory != 0 ? Step{} : Step::fail(fsserver::kNoMemory);
}

} // namespace kaos::vfs
