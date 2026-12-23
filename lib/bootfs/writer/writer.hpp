// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Makes boot images (LLD-01.7 §4.7), for mkimage and the tests. Functions that can fail return an
// empty string, or what is wrong.
#pragma once

#include <kaos/bootfs/bootfs.hpp>
#include <kaos/bootfs/elf.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace kaos::bootfs {

struct AttrSpec {
	std::string name;
	u32 type;
	std::vector<u8> value;
};

struct FileSpec {
	std::string path;
	u16 flags;
	std::vector<u8> data;
	std::vector<AttrSpec> attrs;
};

class Writer
{
  public:
	std::string add_file(std::string_view path, std::vector<u8> data, u16 flags);
	// To a file added before.
	std::string add_attr(std::string_view path, std::string_view name, u32 type,
	                     std::vector<u8> value);
	// The image. `canonical` is what the build id covers besides the files' digests.
	std::string write(std::string_view canonical, std::vector<u8>& image) const;

  private:
	std::vector<FileSpec> files_; // in data order
};

// A manifest (§4.7), read and built.
struct Built {
	std::vector<u8> image;
	std::vector<std::string> sources; // for the dependency file
	std::string canonical;
};
// `user`: where its init may be loaded.
std::string build(std::string_view manifest, const std::string& root, Built& out,
                  UserRange user = {});

// Reads the image as the kernel and init do, then checks what only the builder promises: every
// digest, and zeros in every gap.
std::string verify(Bytes image, UserRange user = {});

std::string read_file(const std::string& path, std::vector<u8>& out);

} // namespace kaos::bootfs
