// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Reading and building the startup block (LLD-03.1 §4.5). startup_open() checks everything once;
// after it, no accessor checks anything. No libroot and no heap: runtime_loader uses it before
// there is either, and libroot and the launchers use the same.
#pragma once

#include <kaos/startup.h>

namespace kaos {

enum class StartupError : uint8_t {
	Ok,
	BadMagic,
	BadVersion, // of the block, or the ABI's major
	BadSize,    // header_size or total_size
	BadTable,   // outside the block, unaligned, or too many entries
	BadString,  // the string area has no end, or an offset is outside it
	BadSlot,    // a mount or a descriptor names a slot that does not exist
};
const char* error_name(StartupError e);

class Startup
{
  public:
	const kaos_startup_header& header() const { return *header_; }
	kaos_handle_t slot(uint32_t n) const { return slots()[n].handle; }
	const kaos_startup_slot* slots() const { return table<kaos_startup_slot>(header_->slots_off); }
	const kaos_startup_mount* mounts() const
	{
		return table<kaos_startup_mount>(header_->mounts_off);
	}
	const kaos_startup_fd* fds() const { return table<kaos_startup_fd>(header_->fds_off); }
	const kaos_image_segment* segments() const
	{
		return table<kaos_image_segment>(header_->segments_off);
	}
	const char* argument(uint32_t n) const { return string(table<uint32_t>(header_->argv_off)[n]); }
	const char* variable(uint32_t n) const { return string(table<uint32_t>(header_->envv_off)[n]); }
	// Null for offset 0: absent.
	const char* string(uint32_t offset) const
	{
		return offset == 0 ? nullptr : reinterpret_cast<const char*>(header_) + offset;
	}
	const char* exe_path() const { return string(header_->exe_path); }
	// The first slot of that name, or null.
	const kaos_startup_slot* find(const char* name) const;
	// The value of an environment variable, or null.
	const char* environment(const char* name) const;

  private:
	friend StartupError startup_open(const void* block, Startup& out);
	template <class T> const T* table(uint32_t offset) const
	{
		return reinterpret_cast<const T*>(reinterpret_cast<const char*>(header_) + offset);
	}
	const kaos_startup_header* header_ = nullptr;
};

// `block` must be readable for as many bytes as its total_size says, and 256 at least.
StartupError startup_open(const void* block, Startup& out);

// §4.4: a key of its own for each use, so that one that leaks tells nothing of the others.
enum class RandomUse : uint8_t { StackGuard, Addresses, Entropy, Launches };
void startup_key(const uint8_t (&random)[32], RandomUse use, uint8_t (&key)[32]);

// Fills memory with a block. Call the parts in any order; `finish` says whether all of it fitted.
struct StartupContents {
	kaos_startup_header header{}; // its counts, offsets, strings and sizes are not read
	const char* exe_path = nullptr;
	const char* cwd_path = nullptr;
	const char* signature = nullptr;
	const char* const* argv = nullptr;
	const char* const* envp = nullptr;
	struct Slot {
		const char* name;
		kaos_handle_t handle;
		uint8_t kind, flags;
		uint64_t aux;
	};
	const Slot* slots = nullptr; // KAOS_STARTUP_SLOTS_FIXED at least
	struct Mount {
		const char* path;
		uint16_t slot, flags;
		uint32_t rights;
		uint64_t volume;
	};
	const Mount* mounts = nullptr;
	const kaos_startup_fd* fds = nullptr;
	const kaos_image_segment* segments = nullptr;
	uint32_t argc = 0, envc = 0;
	uint16_t slot_count = 0, mount_count = 0, fd_count = 0, segment_count = 0;
};
// The block's size, or 0 if it would be above KAOS_STARTUP_SIZE_MAX or has a count too high.
uint64_t startup_size(const StartupContents& c);
// `out` holds startup_size(c) bytes, all zero.
void startup_build(const StartupContents& c, void* out);

} // namespace kaos
