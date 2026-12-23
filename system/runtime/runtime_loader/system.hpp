// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the linker asks of the machine and the loader service. kaos.cpp answers on KaOS; the host
// tests answer with a table of files (tests/host/rld). Nothing above this file makes a system call.
#pragma once

#include <kaos/loader/client.hpp>
#include <kaos/rld.h>

namespace kaos::rld::sys {

inline constexpr uint64_t kPage = 4096;

// Zeroed pages of the loader's own; null: no memory.
void* map_pages(uint64_t pages);
void unmap_pages(void* at, uint64_t pages);

// The image at a path of the team's namespace, or in the boot image. A KAOS_LOADER_* error or 0.
uint32_t find_image(const char* path, loader::Image& out);
// Every segment in its place, in a range of `pages` that nothing else is in: a writable one is a
// copy. Closes the image's handles whatever happens. Null: no memory.
char* map_image(loader::Image& image, uint64_t pages);
void unmap_image(char* base, uint64_t pages);
void drop_image(loader::Image& image); // the handles only
void release_image(uint64_t id);
bool make_read_only(char* at, uint64_t pages);

// An IFUNC resolver's answer; an initialiser.
uint64_t resolve(uint64_t resolver);
void call(uint64_t function);

void* thread_pointer();
void set_thread_pointer(void* tp);
uint64_t stack_guard();
const void* debugger_list(); // struct r_debug, or null
const kaos_support_page* support();

// Both may be taken again by the thread that has them. Init before Table.
enum class Lock : uint8_t { Init, Table };
void lock(Lock l);
void unlock(Lock l);

// The debugger's stop: called before and after the list of images changes.
void debug_break();

} // namespace kaos::rld::sys
