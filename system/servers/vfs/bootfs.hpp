// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The boot image as a volume (LLD-06.7): the files that came with the kernel, read from the
// image where it is mapped. Nothing changes after the start, so there are no locks, and no call
// ever misses.
#pragma once

#include <functional>
#include <kaos/bootfs/bootfs.hpp>
#include <kaos/fsserver/volume.hpp>
#include <map>
#include <string_view>
#include <vector>

namespace kaos::vfs {

// A file's ino is its entry's index + 1: 0 is no node. A directory's is kDirectory + its place
// in the table of directories; the root's is kRoot.
inline constexpr fsserver::Ino kDirectory = uint64_t{1} << 32, kRoot = uint64_t{1} << 40;

class BootVolume final : public fsserver::Volume
{
  public:
	// False: it is no image. `now` is what every node's times say.
	bool open(bootfs::Bytes image, int64_t now);
	uint32_t entries() const { return image_.count(); }
	uint32_t directories() const { return uint32_t(dirs_.size()); }

	fsserver::Ino root() const override { return kRoot; }
	uint32_t capabilities() const override
	{
		return uint32_t{KAOS_FS_IS_READONLY} | KAOS_FS_IS_PERSISTENT | KAOS_FS_HAS_ATTR |
		       KAOS_FS_HAS_MIME;
	}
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
	fsserver::Step attr_info(fsserver::Ino node, std::string_view name, uint32_t& type,
	                         uint64_t& size) override;
	fsserver::Step attr_read(fsserver::Ino node, std::string_view name, uint64_t offset,
	                         std::span<uint8_t> to, uint32_t& type, uint64_t& size,
	                         uint32_t& count) override;
	fsserver::Step attr_list(fsserver::Ino node, uint64_t cookie,
	                         fsserver::AttrEntry& out) override;
	// A slice of the image, and nothing is copied: a file begins at a page, and the rest of its
	// last page is 0 by the format.
	fsserver::Step map(fsserver::Ino node, uint64_t offset, bool write, uint64_t& first,
	                   uint64_t& bytes, uint64_t& memory) override;
	// Makes a handle that goes to a client, of the image's pages. 0: it cannot.
	std::function<uint64_t(uint64_t first, uint64_t pages)> slice;

  private:
	struct Dir {
		std::string_view path;        // in the image's names; empty: the root
		uint32_t first = 0, last = 0; // its entries, and those of what is beneath it
		uint32_t parent = 0;          // a place in dirs_
	};
	static std::string_view view(kstd::StrView s) { return {s.data(), s.size()}; }
	const Dir* dir(fsserver::Ino node) const;
	bool file(fsserver::Ino node, uint32_t& index) const;
	fsserver::Ino ino_of(uint32_t directory) const
	{
		return directory == 0 ? kRoot : kDirectory + directory;
	}

	bootfs::Bootfs image_;
	uint64_t bytes_ = 0;
	int64_t now_ = 0;
	std::vector<Dir> dirs_; // 0 is the root
	std::map<std::string_view, uint32_t> by_path_;
};

} // namespace kaos::vfs
