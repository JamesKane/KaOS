// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A volume of directories and nodes without contents (LLD-06.2 §4.10): the vfs's root, whose
// directories are covered by what is mounted, and `/dev`, whose nodes are devices. Only the vfs
// changes it. Clients read it through the server library like any volume.
#pragma once

#include <kaos/fsserver/volume.hpp>
#include <map>
#include <string>
#include <string_view>

namespace kaos::vfs {

class TreeVolume final : public fsserver::Volume
{
  public:
	explicit TreeVolume(const char* name = "", int64_t now = 0) : name_(name), now_(now)
	{
		nodes_[1] = {.mode = KAOS_MODE_DIR | 0555U,
		             .parent = 1,
		             .name = {},
		             .tag = 0,
		             .bytes = {},
		             .entries = {}};
	}

	// "a/b/c": directories on the way are made. 0: a part of the path is a node already, or the
	// name is there with another kind. `tag` is the caller's own word for it.
	fsserver::Ino add(std::string_view path, uint32_t mode, uint64_t tag = 0);
	// A file with these bytes, new or as it is there. 0: as add().
	fsserver::Ino text(std::string_view path, std::string bytes);
	// A node, or a directory with nothing in it.
	bool take_away(std::string_view path);
	fsserver::Ino find(std::string_view path) const;
	// False: there is no such node.
	bool tag(fsserver::Ino node, uint64_t& out) const;
	// Every device, with its path: for a new listing of them.
	template <class F> void each(F f) const
	{
		for (const auto& [ino, n] : nodes_) {
			if ((n.mode & KAOS_MODE_TYPE) == KAOS_MODE_DEVICE) {
				f(path_of(ino), n.tag);
			}
		}
	}
	std::string path_of(fsserver::Ino node) const;

	fsserver::Ino root() const override { return 1; }
	uint32_t capabilities() const override { return KAOS_FS_IS_READONLY; }
	fsserver::Step info(kaos_fs_info& out) override;
	fsserver::Step stat(fsserver::Ino node, kaos_node_info& out) override;
	fsserver::Step lookup(fsserver::Ino directory, std::string_view name,
	                      fsserver::Ino& out) override;
	fsserver::Step parent(fsserver::Ino directory, fsserver::Ino& out) override;
	fsserver::Step name_of(fsserver::Ino node, fsserver::Ino& directory,
	                       std::string& name) override;
	fsserver::Step read_dir(fsserver::Ino directory, uint64_t cookie,
	                        fsserver::DirEntry& out) override;
	fsserver::Step read(fsserver::Ino node, uint64_t offset, std::span<uint8_t> to,
	                    uint32_t& count) override;

  private:
	struct Node {
		uint32_t mode = 0;
		fsserver::Ino parent = 0;
		std::string name;
		uint64_t tag = 0;
		std::string bytes; // a file's
		uint64_t version = 1;
		std::map<std::string, fsserver::Ino, std::less<>> entries;
	};
	const Node* node(fsserver::Ino ino) const
	{
		const auto it = nodes_.find(ino);
		return it == nodes_.end() ? nullptr : &it->second;
	}
	const Node* directory(fsserver::Ino ino) const
	{
		const Node* n = node(ino);
		return n != nullptr && (n->mode & KAOS_MODE_TYPE) == KAOS_MODE_DIR ? n : nullptr;
	}

	const char* name_;
	int64_t now_;
	fsserver::Ino next_ = 2; // a number is never used again
	std::map<fsserver::Ino, Node> nodes_;
};

} // namespace kaos::vfs
