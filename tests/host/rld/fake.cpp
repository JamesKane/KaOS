// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "fake.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <kaos/abi/calls.h>
#include <kaos/abi/version.h>
#include <mutex>
#include <new>
#include <set>

namespace rldtest {

Fake* g_fake = nullptr;

namespace {

thread_local void* t_pointer = nullptr;
// NOLINTNEXTLINE(bugprone-throwing-static-initialization): its constructor cannot fail here
std::recursive_mutex g_locks[2];
std::map<uint64_t, std::vector<char>> g_contents; // by image id
std::map<std::string, uint64_t> g_ids;
std::mutex g_runs_lock;
std::set<void*> g_runs; // the team's pages: they go with it

std::vector<char> read_file(const std::string& path)
{
	std::ifstream f(path, std::ios::binary);
	return {std::istreambuf_iterator<char>(f), {}};
}

} // namespace

Fake::Fake()
{
	new (&kaos::rld::g_linker) kaos::rld::Linker;
	g_fake = this;
	g_contents.clear();
	g_ids.clear();
	t_pointer = nullptr;
}

Fake::~Fake()
{
	g_fake = nullptr;
	for (void* const at : g_runs) {
		std::free(at);
	}
	g_runs.clear();
}

Thread::Thread()
{
	const std::lock_guard l(g_locks[1]);
	if (!kaos::rld::g_linker.create_area(area)) {
		std::abort();
	}
	t_pointer = area.tp;
}

Thread::~Thread()
{
	const std::lock_guard l(g_locks[1]);
	kaos::rld::g_linker.destroy_area(area);
	t_pointer = nullptr;
}

} // namespace rldtest

using namespace rldtest;

namespace kaos::rld::sys {

void* map_pages(uint64_t pages)
{
	void* const at = std::aligned_alloc(kPage, pages * kPage);
	std::memset(at, 0, pages * kPage);
	const std::lock_guard l(g_runs_lock);
	g_runs.insert(at);
	return at;
}

void unmap_pages(void* at, uint64_t)
{
	const std::lock_guard l(g_runs_lock);
	g_runs.erase(at);
	std::free(at);
}

uint32_t find_image(const char* path, loader::Image& out)
{
	const auto it = g_fake->files.find(path);
	if (it == g_fake->files.end()) {
		return KAOS_LOADER_NO_FILE;
	}
	uint64_t& id = g_ids[it->second];
	if (id == 0) {
		id = g_ids.size();
		g_contents[id] = read_file(it->second);
	}
	const std::vector<char>& file = g_contents[id];
	elf::Headers h;
	const elf::Error e = elf::read_headers(std::as_bytes(std::span(file)), file.size(),
	                                       {.abi_version = KAOS_ABI_VERSION, .isa_have = 7}, h);
	if (e != elf::Error::Ok) {
		std::fprintf(stderr, "%s: %s\n", it->second.c_str(), elf::error_name(e));
		return KAOS_LOADER_NOT_AN_IMAGE;
	}
	out = {};
	out.id = id;
	out.entry = h.entry;
	out.segment_count = static_cast<uint8_t>(h.count);
	for (uint32_t i = 0; i < h.count; i++) {
		const elf::Segment& s = h.segments[i];
		out.segments[i] = {.vaddr = s.vaddr,
		                   .filesz = static_cast<uint32_t>(s.filesz),
		                   .memsz = static_cast<uint32_t>(s.memsz),
		                   .page = static_cast<uint32_t>(s.offset / kPage),
		                   .prot = 0,
		                   .memory = 0,
		                   .reserved = 0};
	}
	return 0;
}

char* map_image(loader::Image& image, uint64_t pages)
{
	auto* const base = static_cast<char*>(map_pages(pages));
	const std::vector<char>& file = g_contents[image.id];
	for (uint32_t i = 0; i < image.segment_count; i++) {
		const kaos_image_segment& s = image.segments[i];
		std::memcpy(base + s.vaddr, file.data() + uint64_t{s.page} * kPage + s.vaddr % kPage,
		            s.filesz);
	}
	g_fake->mapped++;
	return base;
}

void unmap_image(char* base, uint64_t pages)
{
	unmap_pages(base, pages);
	g_fake->mapped--;
}

void drop_image(loader::Image&)
{
}

void release_image(uint64_t)
{
	g_fake->released++;
}

bool make_read_only(char* at, uint64_t pages)
{
	g_fake->read_only[reinterpret_cast<uint64_t>(at)] = pages;
	return true;
}

uint64_t resolve(uint64_t resolver)
{
	g_fake->called.push_back(resolver);
	return g_fake->resolver_answer;
}

void call(uint64_t function)
{
	g_fake->called.push_back(function);
}

void* thread_pointer()
{
	return t_pointer;
}

void set_thread_pointer(void* tp)
{
	t_pointer = tp;
}

const void* debugger_list()
{
	return nullptr;
}

uint64_t stack_guard()
{
	return 0xabcdef00;
}

const kaos_support_page* support()
{
	static const kaos_support_page page = [] {
		kaos_support_page p{};
		p.isa_common = 7;
		return p;
	}();
	return &page;
}

void lock(Lock l)
{
	g_locks[static_cast<int>(l)].lock();
}

void unlock(Lock l)
{
	g_locks[static_cast<int>(l)].unlock();
}

void debug_break()
{
	g_fake->breaks++;
}

} // namespace kaos::rld::sys
