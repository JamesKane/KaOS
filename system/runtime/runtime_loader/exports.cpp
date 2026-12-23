// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What programs see of runtime_loader (LLD-10.5 §5.1).
#include "linker.hpp"

#include <dlfcn.h>
#include <kaos/abi/status.h>

using namespace kaos::rld;

#define KAOS_EXPORT extern "C" [[gnu::visibility("default")]]

// <link.h>'s, whose <elf.h> is not here yet when this is compiled.
struct dl_phdr_info {
	uint64_t dlpi_addr;
	const char* dlpi_name;
	const void* dlpi_phdr;
	uint16_t dlpi_phnum;
	unsigned long long dlpi_adds;
	unsigned long long dlpi_subs;
	size_t dlpi_tls_modid;
	void* dlpi_tls_data;
};
static_assert(sizeof(dl_phdr_info) == 64);

namespace {

class Locked
{
  public:
	Locked() { sys::lock(sys::Lock::Table); }
	~Locked() { sys::unlock(sys::Lock::Table); }
	Locked(const Locked&) = delete;
	Locked& operator=(const Locked&) = delete;
};

// Each thread has a text of its own.
void set_error(const Message& why)
{
	const Locked l;
	Area* const a = Linker::area_of(sys::thread_pointer());
	if (a->error == nullptr) {
		a->error = g_linker.heap().make<char>(Message::kMax);
	}
	if (a->error != nullptr) {
		__builtin_memcpy(a->error, why.text(), why.size() + 1);
	}
	a->error_new = true;
}

uint64_t caller(const void* return_address)
{
	return reinterpret_cast<uint64_t>(return_address);
}

} // namespace

KAOS_EXPORT void* dlopen(const char* path, int mode)
{
	Message why;
	Module* const m = g_linker.open(path, mode, why);
	if (m == nullptr) {
		set_error(why);
	}
	return m;
}

KAOS_EXPORT int dlclose(void* handle)
{
	Message why;
	if (!g_linker.close(static_cast<Module*>(handle), why)) {
		set_error(why);
		return -1;
	}
	return 0;
}

KAOS_EXPORT void* dlsym(void* handle, const char* name)
{
	Message why;
	void* at = nullptr;
	{
		const Locked l;
		at = g_linker.symbol(handle, name, caller(__builtin_return_address(0)), why);
	}
	if (at == nullptr && why.size() != 0) {
		set_error(why);
	}
	return at;
}

KAOS_EXPORT char* dlerror()
{
	static char no_memory[] = "not enough memory";
	Area* const a = Linker::area_of(sys::thread_pointer());
	if (!a->error_new) {
		return nullptr;
	}
	a->error_new = false;
	return a->error != nullptr ? a->error : no_memory;
}

KAOS_EXPORT int dladdr(const void* address, Dl_info* info)
{
	const Locked l;
	const Module* const m = g_linker.containing(caller(address));
	if (m == nullptr) {
		return 0;
	}
	const char* name = nullptr;
	uint64_t value = 0;
	(void)g_linker.nearest(caller(address), name, value);
	*info = {.dli_fname = m->name,
	         .dli_fbase = reinterpret_cast<void*>(m->address),
	         .dli_sname = name,
	         .dli_saddr = reinterpret_cast<void*>(value)};
	return 1;
}

KAOS_EXPORT int dl_iterate_phdr(int (*callback)(dl_phdr_info*, size_t, void*), void* argument)
{
	const Locked l;
	int r = 0;
	for (const Module* m = g_linker.first(); m != nullptr && r == 0; m = m->next) {
		dl_phdr_info info{
		    .dlpi_addr = m->address,
		    .dlpi_name = m->name,
		    .dlpi_phdr = reinterpret_cast<const void*>(m->address + m->headers.phdrs.vaddr),
		    .dlpi_phnum = static_cast<uint16_t>(m->headers.phdrs.size / sizeof(kaos::elf::Phdr)),
		    .dlpi_adds = g_linker.added(),
		    .dlpi_subs = g_linker.removed(),
		    .dlpi_tls_modid = m->tls_id,
		    .dlpi_tls_data = g_linker.tls_block(*m, sys::thread_pointer())};
		r = callback(&info, sizeof info, argument);
	}
	return r;
}

// The fast half takes no lock: a thread's vector is its own, and an entry of it changes under
// others' hands only when its image goes, which no thread may be using.
KAOS_EXPORT void* __tls_get_addr(TlsIndex* index)
{
	char* const tp = static_cast<char*>(sys::thread_pointer());
	const kaos_dtv* const v = __atomic_load_n(
	    &reinterpret_cast<const kaos_tcb*>(tp - KAOS_TCB_SIZE)->dtv, __ATOMIC_RELAXED);
	if (index->module <= v->count) {
		if (void* const block = __atomic_load_n(&v->block[index->module], __ATOMIC_RELAXED);
		    block != nullptr) {
			return reinterpret_cast<void*>(reinterpret_cast<uint64_t>(block) + index->offset);
		}
	}
	const Locked l;
	void* const at = g_linker.tls_address(*index);
	if (at == nullptr) {
		__builtin_trap(); // no memory for a variable that a program is about to read
	}
	return at;
}

KAOS_EXPORT int __kaos_rld_tls_create(KaosTlsArea* out)
{
	const Locked l;
	return g_linker.create_area(*out) ? int{KAOS_OK} : int{KAOS_NO_MEMORY};
}

KAOS_EXPORT void __kaos_rld_tls_destroy(KaosTlsArea* area)
{
	const Locked l;
	g_linker.destroy_area(*area);
}

KAOS_EXPORT void __kaos_rld_run_init()
{
	g_linker.run_program_init();
}

KAOS_EXPORT void __kaos_rld_run_fini()
{
	g_linker.run_all_fini();
}

KAOS_EXPORT void __kaos_rld_hold(const void* address, int change)
{
	const Locked l;
	g_linker.hold(caller(address), change);
}

KAOS_EXPORT int __kaos_rld_image_info(int64_t cookie, KaosImageInfo* out)
{
	const Locked l;
	const Module* m = g_linker.first();
	while (m != nullptr && cookie-- > 0) {
		m = m->next;
	}
	if (m == nullptr) {
		return 1;
	}
	*out = {};
	out->id = m->image_id;
	out->type = m == g_linker.program() ? 1 : m->open_root == nullptr ? 2 : 3;
	out->name = m->name;
	for (uint32_t i = 0; i < m->headers.count; i++) {
		const kaos::elf::Segment& s = m->headers.segments[i];
		void** const at = s.exec ? &out->text : s.write ? &out->data : nullptr;
		uint64_t* const size = s.exec ? &out->text_size : &out->data_size;
		if (at != nullptr) {
			if (*at == nullptr) {
				*at = reinterpret_cast<void*>(m->address + s.vaddr);
			}
			*size = m->address + s.vaddr + s.memsz - reinterpret_cast<uint64_t>(*at);
		}
	}
	return 0;
}
