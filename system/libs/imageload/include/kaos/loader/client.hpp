// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The loader service's client (LLD-03.3 §5), for runtime_loader and the launchers. No libroot: it
// makes system calls only.
#pragma once

#include <kaos/caller.hpp>
#include <kaos/loader/protocol.h>
#include <kaos/startup.h>

namespace kaos::loader {

struct Image {
	uint64_t id = 0, entry = 0;
	uint32_t abi_version = 0;
	uint16_t note_flags = 0;
	uint8_t kind = 0, segment_count = 0;
	kaos_image_segment segments[KAOS_STARTUP_SEGMENTS_MAX]{};
	uint8_t digest[32]{};
	kaos_handle_t text = 0, image = 0, rsrc = 0; // the caller's to close
	uint64_t rsrc_size = 0;
};

// runtime_loader has these before there is a control block to find them in.
using kaos::Caller;

struct ErrorDetail {
	uint64_t word[2]{};
};

// Each answers 0, or a KAOS_LOADER_* error.
uint32_t load(kaos_handle_t loader, const Caller& me, uint64_t volume, kaos_handle_t file,
              uint32_t flags, Image& out, ErrorDetail& detail);
uint32_t load_boot(kaos_handle_t loader, const Caller& me, const char* name, uint32_t flags,
                   Image& out, ErrorDetail& detail);
uint32_t release(kaos_handle_t loader, const Caller& me, uint64_t id);
// A session for the new team `team`, a user of its executable's image `exe` as well, which the
// caller must be using. `flags` are KAOS_LOAD_SESSION_*, no more than the caller's.
uint32_t open_session(kaos_handle_t loader, const Caller& me, uint32_t flags, kaos_koid_t team,
                      uint64_t exe, kaos_handle_t& badge);
const char* error_text(uint32_t error);

} // namespace kaos::loader
