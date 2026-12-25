// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-12.5 §4.4: a file system in std::maps, and the comparison of a volume with it. The test
// runs the same operations on both. After a power cut the volume must equal the model as it was
// after some number of operations: a state that existed, whole.
#pragma once

#include "harness.hpp"

#include <kaos/kfs/check.hpp>
#include <optional>

namespace kaos::test {

using kfs::Error;

struct ModelNode {
	u32 mode = 0;
	u32 links = 0;
	std::string data;                   // of a file; the text of a link
	std::map<std::string, u64> entries; // of a directory
	std::map<std::string, std::pair<u32, std::string>> attrs;
	kfs::i64 modified = 0, created = 0;
	bool dir() const { return (mode & kfs::kModeType) == kfs::kModeDir; }
};

struct Model {
	std::map<u64, ModelNode> nodes;
	u64 next = 2;
	std::set<u64> open;                 // held: these stay without a name
	std::map<std::string, u32> indexes; // that a program made; their types

	explicit Model(kfs::i64 time)
	{
		ModelNode& root = nodes[1];
		root.mode = kfs::kModeDir | 0755;
		root.links = 1;
		root.modified = root.created = time;
	}
	ModelNode* dir(u64 ino, Error& e)
	{
		const auto it = nodes.find(ino);
		if (it == nodes.end() || it->second.links == 0) {
			e = Error::NoEntry;
			return nullptr;
		}
		if (!it->second.dir()) {
			e = Error::NotDir;
			return nullptr;
		}
		return &it->second;
	}
	void unlink(u64 ino)
	{
		ModelNode& n = nodes[ino];
		if (--n.links == 0 && !open.contains(ino)) {
			nodes.erase(ino);
		}
	}
	Error create(u64 in, const std::string& name, u32 mode, const std::string& text, kfs::i64 now,
	             u64& ino)
	{
		Error e = Error::None;
		ModelNode* d = dir(in, e);
		if (d == nullptr) {
			return e;
		}
		if (d->entries.contains(name)) {
			return Error::Exists;
		}
		ino = next++;
		d->entries[name] = ino;
		d->modified = now;
		ModelNode& n = nodes[ino];
		n.mode = mode;
		n.links = 1;
		n.data = text;
		n.modified = n.created = now;
		return Error::None;
	}
	Error link(u64 in, const std::string& name, u64 ino, kfs::i64 now)
	{
		Error e = Error::None;
		ModelNode* d = dir(in, e);
		if (d == nullptr) {
			return e;
		}
		const auto it = nodes.find(ino);
		if (it == nodes.end() || it->second.links == 0) {
			return Error::NoEntry;
		}
		if (it->second.dir()) {
			return Error::IsDir;
		}
		if (d->entries.contains(name)) {
			return Error::Exists;
		}
		d->entries[name] = ino;
		d->modified = now;
		it->second.links++;
		return Error::None;
	}
	Error remove(u64 in, const std::string& name, kfs::i64 now)
	{
		Error e = Error::None;
		ModelNode* d = dir(in, e);
		if (d == nullptr) {
			return e;
		}
		const auto it = d->entries.find(name);
		if (it == d->entries.end()) {
			return Error::NoEntry;
		}
		const u64 ino = it->second;
		if (nodes[ino].dir() && !nodes[ino].entries.empty()) {
			return Error::NotEmpty;
		}
		d->entries.erase(it);
		d->modified = now;
		unlink(ino);
		return Error::None;
	}
	bool below(u64 ino, u64 ancestor) const
	{
		if (ino == ancestor) {
			return true;
		}
		for (const auto& [name, child] : nodes.at(ancestor).entries) {
			if (nodes.at(child).dir() && below(ino, child)) {
				return true;
			}
		}
		return false;
	}
	Error rename(u64 from, const std::string& name, u64 to, const std::string& new_name,
	             kfs::i64 now)
	{
		Error e = Error::None;
		ModelNode* d1 = dir(from, e);
		if (d1 == nullptr) {
			return e;
		}
		ModelNode* d2 = dir(to, e);
		if (d2 == nullptr) {
			return e;
		}
		const auto old = d1->entries.find(name);
		if (old == d1->entries.end()) {
			return Error::NoEntry;
		}
		const u64 ino = old->second;
		const auto at = d2->entries.find(new_name);
		if (at != d2->entries.end() && at->second == ino) {
			return Error::None;
		}
		const bool is_dir = nodes[ino].dir();
		if (is_dir && below(to, ino)) {
			return Error::BadValue;
		}
		if (at != d2->entries.end()) {
			const ModelNode& victim = nodes[at->second];
			if (victim.dir()) {
				if (!is_dir) {
					return Error::IsDir;
				}
				if (!victim.entries.empty()) {
					return Error::NotEmpty;
				}
			} else if (is_dir) {
				return Error::NotDir;
			}
			const u64 gone = at->second;
			d2->entries.erase(at);
			unlink(gone);
		}
		d1->entries.erase(name);
		d2->entries[new_name] = ino;
		d1->modified = d2->modified = now;
		return Error::None;
	}
	Error write(u64 ino, u64 offset, const std::string& data, kfs::i64 now)
	{
		const auto it = nodes.find(ino);
		if (it == nodes.end()) {
			return Error::NoEntry;
		}
		ModelNode& n = it->second;
		if ((n.mode & kfs::kModeType) != kfs::kModeFile) {
			return n.dir() ? Error::IsDir : Error::BadValue;
		}
		if (data.empty()) {
			return Error::None;
		}
		if (n.data.size() < offset + data.size()) {
			n.data.resize(offset + data.size(), '\0');
		}
		n.data.replace(offset, data.size(), data);
		n.modified = now;
		return Error::None;
	}
	Error set_size(u64 ino, u64 size, kfs::i64 now)
	{
		const auto it = nodes.find(ino);
		if (it == nodes.end()) {
			return Error::NoEntry;
		}
		ModelNode& n = it->second;
		if ((n.mode & kfs::kModeType) != kfs::kModeFile) {
			return n.dir() ? Error::IsDir : Error::BadValue;
		}
		n.data.resize(size, '\0');
		n.modified = now;
		return Error::None;
	}
	Error set_attr(u64 ino, const std::string& name, u32 type, const std::string& value)
	{
		const auto it = nodes.find(ino);
		if (it == nodes.end()) {
			return Error::NoEntry;
		}
		it->second.attrs[name] = {type, value};
		return Error::None;
	}
	Error write_attr(u64 ino, const std::string& name, u32 type, u64 offset,
	                 const std::string& data)
	{
		const auto it = nodes.find(ino);
		if (it == nodes.end()) {
			return Error::NoEntry;
		}
		std::string& value = it->second.attrs[name].second;
		it->second.attrs[name].first = type;
		value.resize(std::max<std::size_t>(value.size(), offset + data.size()), '\0');
		value.replace(offset, data.size(), data);
		return Error::None;
	}
	Error reserve(u64 ino, u64 offset, u64 length, kfs::i64 now)
	{
		const auto it = nodes.find(ino);
		if (it == nodes.end()) {
			return Error::NoEntry;
		}
		ModelNode& n = it->second;
		if ((n.mode & kfs::kModeType) != kfs::kModeFile) {
			return n.dir() ? Error::IsDir : Error::BadValue;
		}
		if (n.data.size() < offset + length) {
			n.data.resize(offset + length, '\0');
			n.modified = now;
		}
		return Error::None;
	}
	Error remove_attr(u64 ino, const std::string& name)
	{
		const auto it = nodes.find(ino);
		if (it == nodes.end()) {
			return Error::NoEntry;
		}
		return it->second.attrs.erase(name) != 0 ? Error::None : Error::NoEntry;
	}
	void hold(u64 ino) { open.insert(ino); }
	void release(u64 ino)
	{
		open.erase(ino);
		const auto it = nodes.find(ino);
		if (it != nodes.end() && it->second.links == 0) {
			nodes.erase(it);
		}
	}
};

// The first difference between the volume and the model, or nothing. Nodes without a name are
// not compared: after a mount nobody has them open, and they are buried.
inline std::optional<std::string> differ(Fs& fs, const Model& model, bool unreadable_ok = false)
{
	std::vector<std::pair<u64, std::string>> todo{{1, "/"}};
	std::size_t seen = 0;
	while (!todo.empty()) {
		const auto [ino, path] = todo.back();
		todo.pop_back();
		seen++;
		const auto it = model.nodes.find(ino);
		if (it == model.nodes.end()) {
			return path + ": the model has no such node";
		}
		const ModelNode& want = it->second;
		kfs::Inode n{};
		if (!fs.run([&] { return fs.engine.stat(ino, n); }).done()) {
			return path + ": no node " + std::to_string(ino);
		}
		if (n.mode != want.mode || n.links != want.links) {
			return path + ": mode or links";
		}
		if (n.modified != want.modified || n.created != want.created) {
			return path + ": times";
		}
		std::vector<kfs::AttrInfo> attrs;
		if (!fs.run([&] { return fs.engine.list_attrs(ino, attrs); }).done() ||
		    attrs.size() != want.attrs.size()) {
			return path + ": the attributes";
		}
		for (const kfs::AttrInfo& a : attrs) {
			u32 type = 0;
			std::string value;
			const auto w = want.attrs.find(a.name);
			if (w == want.attrs.end() ||
			    !fs.run([&] { return fs.engine.get_attr(ino, a.name, type, value); }).done() ||
			    type != w->second.first || value != w->second.second) {
				return path + ": the attribute " + a.name;
			}
		}
		if (want.dir()) {
			if (n.size != want.entries.size()) {
				return path + ": " + std::to_string(n.size) + " entries, not " +
				       std::to_string(want.entries.size());
			}
			kfs::DirEntry e;
			bool end = false;
			std::size_t count = 0;
			for (u64 after = 0;; after = e.sequence) {
				if (!fs.run([&] { return fs.engine.read_dir(ino, after, e, end); }).done()) {
					return path + ": cannot be listed";
				}
				if (end) {
					break;
				}
				const auto w = want.entries.find(e.name);
				if (w == want.entries.end() || w->second != e.ino) {
					return path + e.name + ": not in the model";
				}
				kfs::DirEntry found;
				if (!fs.run([&] { return fs.engine.lookup(ino, e.name, found); }).done() ||
				    found.ino != e.ino) {
					return path + e.name + ": listed and not found";
				}
				count++;
				todo.emplace_back(e.ino, path + e.name + (e.type == kfs::kDtDir ? "/" : ""));
			}
			if (count != want.entries.size()) {
				return path + ": entries are missing";
			}
		} else {
			std::string data;
			if (!fs.read_all(ino, data).done()) {
				if (unreadable_ok) {
					continue; // a disk that lied: an error, and never other bytes
				}
				return path + ": cannot be read";
			}
			if (data != want.data) {
				std::size_t at = 0;
				while (at < data.size() && at < want.data.size() && data[at] == want.data[at]) {
					at++;
				}
				return path + ": contents differ at " + std::to_string(at) + " (sizes " +
				       std::to_string(data.size()) + ", " + std::to_string(want.data.size()) + ")";
			}
		}
	}
	(void)seen;
	return std::nullopt;
}

// kfs_check over whatever the device has now.
template <class ReadUnits>
kfs::CheckReport check_disk(ReadUnits&& read_units, u64 bytes, bool data = true)
{
	return kfs::check_volume(
	    [&](u64 offset, std::span<u8> to) {
		    read_units(offset / 512, u32(to.size() / 512), to.data());
		    return true;
	    },
	    bytes, {.data = data});
}

} // namespace kaos::test
