// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// An image out of a file of a volume (LLD-03.3 §4.4): read into two memories, and checked there,
// where nobody else can write. The server of the volume is not trusted: it may answer each read
// with something else.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <kaos/elf/elf.hpp>
#include <kaos/loader/client.hpp>
#include <span>

namespace kaos::loader {

inline constexpr uint64_t kFileMax = uint64_t{2} << 30, kTextMax = uint64_t{512} << 20;
inline constexpr size_t kReadChunk = size_t{256} * 1024;
inline constexpr uint32_t kRetries = 3;
inline constexpr uint64_t kResourcesMax = uint64_t{64} << 20;
inline constexpr const char* kResources = ".kaos.rsrc";

using Hash = std::array<uint8_t, 32>;

// The file. Each answers 0 or the server's status.
class Source
{
  public:
	virtual ~Source() = default;
	virtual int32_t read(uint64_t offset, std::span<std::byte> to) = 0; // all of it, or an error
	virtual int32_t version(uint64_t& data_version, uint64_t& size) = 0;
};

// Where the memories come from. Theirs is no more than one mapping each, for writing.
struct Room {
	kaos_handle_t memory = 0;
	std::byte* at = nullptr;
	uint64_t pages = 0;
};
class Rooms
{
  public:
	virtual ~Rooms() = default;
	virtual bool make(bool code, uint64_t pages, Room& out) = 0; // zero
	virtual void drop(Room& room) = 0;
};

struct FileImage {
	Image image;     // without handles
	Room text, data; // still mapped here
	Room rsrc;       // the resources, if they were asked for and there are any
	uint64_t rsrc_size = 0;
	Hash content{}; // of the headers and all that the segments have
	Hash digest{};  // of the whole file, if it was asked for
	uint64_t version = 0;
};

// `flags`: KAOS_LOAD_*. A KAOS_LOADER_* error, with nothing left; or 0, and the rooms are the
// caller's.
uint32_t read_image(Source& file, Rooms& rooms, const elf::Limits& limits, uint32_t flags,
                    FileImage& out, ErrorDetail& detail);

} // namespace kaos::loader
