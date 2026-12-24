// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// runtime_loader on KaOS: its start (LLD-10.5 §4.6), and system.hpp with the kernel's calls.
#include "linker.hpp"

#include <kaos/abi/calls.h>
#include <kaos/abi/status.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/syscall.h>
#include <kaos/fs/namespace.hpp>
#include <kaos/startup/chacha20.hpp>
#include <new>

namespace kaos::rld {

namespace {

constexpr uint64_t kHoleMax = uint64_t{1} << 27; // pages
constexpr uint32_t kReadWrite = uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE;
constexpr uint32_t kMapTries = 8;

constinit Startup g_startup;
constinit const kaos_support_page* g_support = nullptr;
constinit kaos_handle_t g_domain = 0, g_loader = 0;
constinit kaos_handle_t g_hole = 0; // pages that fault: they keep an image's range together
constinit ChaCha20 g_addresses;
constinit uint64_t g_stack_guard = 0;
constinit uint32_t g_stage = 1;
// The mounts of the block. Used at the start and under the lock Table.
alignas(fs::Namespace) constinit char g_namespace_room[sizeof(fs::Namespace)]{};
constinit fs::Namespace* g_namespace = nullptr; // made at the start, and never destroyed

kaos_sysret kcall(uint64_t number, uint64_t a0 = 0, uint64_t a1 = 0, uint64_t a2 = 0,
                  uint64_t a3 = 0, uint64_t a4 = 0, uint64_t a5 = 0)
{
	return kaos_syscall(number, a0, a1, a2, a3, a4, a5);
}

uint64_t address_hint()
{
	const uint64_t half = g_support->user_va_end / 2, most = uint64_t{64} << 30;
	const uint64_t end = half < most ? half : most;
	return g_support->user_va_min +
	       g_addresses.word() % ((end - g_support->user_va_min) / sys::kPage) * sys::kPage;
}

uint64_t map(kaos_handle_t memory, uint64_t first, uint64_t pages, uint32_t prot, uint64_t at = 0)
{
	const uint64_t hint = at != 0 ? at : address_hint();
	return kcall(KAOS_SYS_VM_MAP, g_domain, memory, first, pages, hint,
	             prot | (at != 0 ? uint64_t{KAOS_MAP_FIXED} : 0))
	    .r1; // 0 on any error
}

void unmap(uint64_t at, uint64_t pages)
{
	(void)kcall(KAOS_SYS_VM_UNMAP, g_domain, at, pages);
}

void close(kaos_handle_t& h)
{
	if (h != 0) {
		(void)kcall(KAOS_SYS_CAP_CLOSE, h);
		h = 0;
	}
}

uint64_t fresh(uint64_t pages, uint64_t at)
{
	kaos_handle_t memory = kcall(KAOS_SYS_MEM_CREATE, pages).r1;
	const uint64_t va = memory != 0 ? map(memory, 0, pages, kReadWrite, at) : 0;
	close(memory); // the mapping keeps it
	return va;
}

[[noreturn]] void end_team(uint64_t code)
{
	(void)kcall(KAOS_SYS_DOMAIN_KILL, g_domain, code);
	(void)kcall(KAOS_SYS_THREAD_EXIT, code);
	__builtin_trap();
}

// Before the program runs, a failure goes to the launcher's page and the log (LLD-03.1 §4.3).
[[noreturn]] void fail(const Message& why)
{
	if (const uint64_t at = g_startup.header().status_page; at != 0) {
		auto* const page = reinterpret_cast<kaos_status_page*>(at);
		page->error = static_cast<uint32_t>(why.code());
		page->stage = g_stage;
		page->text_size = why.size();
		__builtin_memcpy(page->text, why.text(), why.size());
		__atomic_store_n(&page->state, uint32_t{KAOS_STATE_FAILED}, __ATOMIC_RELEASE);
	}
	Message line;
	line << "runtime_loader: " << why.text() << "\n";
	(void)kcall(KAOS_SYS_LOG_WRITE, reinterpret_cast<uint64_t>(line.text()), line.size());
	end_team(KAOS_EXIT_NOT_STARTED);
}

// The thread's page for messages: the first one's before it has a control block.
loader::Caller me()
{
	auto* const tp = static_cast<char*>(sys::thread_pointer());
	void* words = reinterpret_cast<void*>(g_startup.header().msg_page);
	if (tp != nullptr) {
		words = reinterpret_cast<const kaos_tcb*>(tp - KAOS_TCB_SIZE)->msg_page;
	}
	return {.words = static_cast<uint64_t*>(words), .support = g_support};
}

bool map_segment(uint64_t base, const loader::Image& image, const kaos_image_segment& s,
                 const char* contents)
{
	const uint64_t in_page = s.vaddr % sys::kPage, at = base + s.vaddr - in_page;
	const uint64_t pages = (in_page + s.memsz + sys::kPage - 1) / sys::kPage;
	unmap(at, pages); // the hole
	if ((s.prot & KAOS_PROT_WRITE) == 0) {
		return map(s.memory == 0 ? image.text : image.image, s.page, pages, s.prot, at) != 0;
	}
	if (fresh(pages, at) == 0) {
		return false;
	}
	__builtin_memcpy(reinterpret_cast<char*>(at + in_page),
	                 contents + uint64_t{s.page} * sys::kPage + in_page, s.filesz);
	return true;
}

// Pages of `image` that hold the contents of the writable segments.
uint64_t image_pages(const loader::Image& image)
{
	uint64_t end = 0;
	for (uint32_t i = 0; i < image.segment_count; i++) {
		const kaos_image_segment& s = image.segments[i];
		const uint64_t to =
		    s.page + (s.vaddr % sys::kPage + s.filesz + sys::kPage - 1) / sys::kPage;
		end = s.memory != 0 && to > end ? to : end;
	}
	return end;
}

struct Lock {
	uint32_t word = 0; // 0 free, 1 taken, 2 taken and waited for
	uint32_t depth = 0;
	void* owner = nullptr;
};
constinit Lock g_locks[2];

// <link.h>'s, version 1.
struct RDebug {
	int version = 1;
	Module* map = nullptr;
	void (*brk)() = sys::debug_break;
	int state = 0;
	uint64_t base = 0;
};
constinit RDebug g_debug;

void add_directories()
{
	const uint32_t flags = g_startup.header().flags;
	if ((flags & KAOS_STARTUP_TRUSTED_TOOL) != 0) {
		// Names between colons. The block is sealed, so each gets a copy.
		for (const char* p = g_startup.environment("KAOS_LIBRARY_PATH"); p != nullptr && *p != 0;) {
			uint64_t n = 0;
			while (p[n] != 0 && p[n] != ':') {
				n++;
			}
			if (auto* const d = g_linker.heap().make<char>(n + 1); d != nullptr && n != 0) {
				__builtin_memcpy(d, p, n);
				g_linker.add_directory(d);
			}
			p += p[n] == ':' ? n + 1 : n;
		}
	}
	const char* const exe = g_startup.exe_path();
	uint64_t slash = 0;
	for (uint64_t i = 0; exe != nullptr && exe[i] != 0; i++) {
		slash = exe[i] == '/' ? i + 1 : slash;
	}
	if (auto* const own = g_linker.heap().make<char>(slash + 4); own != nullptr) {
		__builtin_memcpy(own, exe, slash);
		__builtin_memcpy(own + slash, "lib", 4);
		g_linker.add_directory(own);
	}
	g_linker.add_directory("/home/config/lib");
	g_linker.add_directory("/system/lib");
}

// The exports stay in their slots, for the program's own namespace.
void add_mounts()
{
	const kaos_startup_header& h = g_startup.header();
	g_namespace = new (g_namespace_room)
	    fs::Namespace(g_startup.slot(KAOS_SLOT_VFS), fs::Numbers::RuntimeLoader);
	for (uint32_t i = 0; i < h.mount_count; i++) {
		const kaos_startup_mount& m = g_startup.mounts()[i];
		const char* const path = g_startup.string(m.path);
		if (path != nullptr) {
			(void)g_namespace->add_mount(path, static_cast<uint32_t>(m.volume),
			                             g_startup.slot(m.slot));
		}
	}
}

// A file of the team's namespace, as an export for the loader. A KAOS_LOADER_* error.
uint32_t export_file(const char* path, uint32_t& volume, kaos_handle_t& file)
{
	constexpr uint32_t kRights = uint32_t{KAOS_FS_READ} | KAOS_FS_EXECUTE;
	constexpr fs::status_t kDenied = INT32_MIN + 2, kNotAllowed = INT32_MIN + 15,
	                       kNoEntry = INT32_MIN + 0x6003, kNoDirectory = INT32_MIN + 0x6005;
	const Caller caller = me();
	fs::Fid f;
	fs::status_t s = g_namespace->open(caller, path, 0, kRights | KAOS_FS_EXPORT, 0, f);
	if (s == 0) {
		volume = f.volume;
		s = g_namespace->session(caller, f.volume)->export_node(caller, f.number, kRights, file);
		(void)g_namespace->close(caller, f);
	}
	switch (s) {
	case 0:
		return 0;
	case kNoEntry:
	case kNoDirectory:
		return KAOS_LOADER_NO_FILE;
	case kDenied:
	case kNotAllowed:
		return KAOS_LOADER_NO_RIGHTS;
	case INT32_MIN:
		return KAOS_LOADER_NO_MEMORY;
	default:
		return KAOS_LOADER_IO;
	}
}

uint64_t start(const void* block, char* own_base)
{
	Message why;
	const auto must = [&](bool ok) {
		if (!ok) {
			fail(why);
		}
	};
	const kaos_startup_header& h = g_startup.header();
	g_hole = kcall(KAOS_SYS_MEM_CREATE, 1, KAOS_MEM_RESIZABLE, kHoleMax).r1;
	why.begin(kNoMemory);
	why << "not enough memory";
	must(g_hole != 0);
	add_directories();
	add_mounts();
	must(g_linker.add_self(own_base, "/system/lib/runtime_loader.so.1", why) != nullptr);

	g_stage = 2;
	loader::Image image;
	image.id = h.exe_image;
	image.text = g_startup.slot(KAOS_SLOT_EXE_TEXT);
	image.image = g_startup.slot(KAOS_SLOT_EXE_IMAGE);
	image.segment_count = static_cast<uint8_t>(h.segment_count);
	why.begin(kNotAnExecutable);
	why << "the program has no segments";
	must(h.segment_count != 0);
	__builtin_memcpy(image.segments, g_startup.segments(),
	                 h.segment_count * sizeof(kaos_image_segment));
	const kaos_image_segment& last = image.segments[h.segment_count - 1];
	const uint64_t pages = (last.vaddr + last.memsz + sys::kPage - 1) / sys::kPage;
	char* const base = sys::map_image(image, pages);
	why.begin(kNoMemory);
	why << "not enough memory for the program";
	must(base != nullptr);

	g_stage = 3;
	must(g_linker.start(base, pages, h.exe_image, g_startup.exe_path(), why));

	g_stage = 4;
	KaosTlsArea area{};
	why.begin(kNoMemory);
	why << "not enough memory for the first thread";
	must(g_linker.create_area(area));
	auto* const tcb = reinterpret_cast<kaos_tcb*>(static_cast<char*>(area.tp) - KAOS_TCB_SIZE);
	tcb->thread = g_startup.slot(KAOS_SLOT_THREAD);
	tcb->msg_page = reinterpret_cast<void*>(h.msg_page);
	kaos_cap_info info{};
	(void)kcall(KAOS_SYS_CAP_INFO, tcb->thread, reinterpret_cast<uint64_t>(&info));
	tcb->koid = info.koid;
	sys::set_thread_pointer(area.tp);

	g_stage = 5;
	const Module& program = *g_linker.program();
	g_debug.map = g_linker.first();
	g_debug.base = reinterpret_cast<uint64_t>(own_base);
	for (uint32_t i = 0; i < program.tables.table_count; i++) {
		if (program.dynamic[i].tag == elf::kDtDebug) {
			const_cast<elf::Dyn&>(program.dynamic[i]).value = reinterpret_cast<uint64_t>(&g_debug);
		}
	}
	must(g_linker.finish_start(why));
	g_stage = 7;
	sys::debug_break();

	g_stage = 8;
	why.begin(kNotAnExecutable);
	why << program.name << ": it is a library, not a program";
	must(program.headers.entry != 0);
	if (h.status_page != 0) {
		auto* const page = reinterpret_cast<kaos_status_page*>(h.status_page);
		__atomic_store_n(&page->state, uint32_t{KAOS_STATE_ENTERED}, __ATOMIC_RELEASE);
		unmap(h.status_page, 1);
	}
	(void)block;
	return program.address + program.headers.entry;
}

} // namespace

// ---- system.hpp ---------------------------------------------------------------------------------

void* sys::map_pages(uint64_t pages)
{
	return reinterpret_cast<void*>(fresh(pages, 0));
}

void sys::unmap_pages(void* at, uint64_t pages)
{
	unmap(reinterpret_cast<uint64_t>(at), pages);
}

uint32_t sys::find_image(const char* path, loader::Image& out)
{
	loader::ErrorDetail detail;
	if ((g_startup.header().flags & KAOS_STARTUP_BOOT) != 0) {
		// The names of the boot image are the paths without their first slash.
		return loader::load_boot(g_loader, me(), path + (*path == '/' ? 1 : 0), 0, out, detail);
	}
	// Where the program is now (chdir) only libroot knows: it gives whole paths.
	if (*path != '/') {
		return KAOS_LOADER_NO_FILE;
	}
	uint32_t volume = 0;
	kaos_handle_t file = 0;
	uint32_t error = export_file(path, volume, file);
	if (error == 0) {
		error = loader::load(g_loader, me(), volume, file, 0, out, detail);
		close(file);
	}
	return error;
}

char* sys::map_image(loader::Image& image, uint64_t pages)
{
	const uint64_t contents = image_pages(image);
	uint64_t file = contents != 0 ? map(image.image, 0, contents, KAOS_PROT_READ) : 0;
	uint64_t base = 0;
	// Between the hole's going and a segment's coming the range is free, and another thread's map
	// may take it: then once more, somewhere else.
	for (uint32_t t = 0; t < kMapTries && base == 0 && file != 0; t++) {
		base = map(g_hole, 1, pages, KAOS_PROT_READ);
		for (uint32_t i = 0; i < image.segment_count && base != 0; i++) {
			if (!map_segment(base, image, image.segments[i], reinterpret_cast<const char*>(file))) {
				unmap(base, pages);
				base = 0;
			}
		}
	}
	if (file != 0) {
		unmap(file, contents);
	}
	drop_image(image);
	return reinterpret_cast<char*>(base);
}

void sys::unmap_image(char* base, uint64_t pages)
{
	unmap(reinterpret_cast<uint64_t>(base), pages);
}

void sys::drop_image(loader::Image& image)
{
	close(image.text);
	close(image.image);
	close(image.rsrc);
}

void sys::release_image(uint64_t id)
{
	if (id != 0) {
		(void)loader::release(g_loader, me(), id);
	}
}

bool sys::make_read_only(char* at, uint64_t pages)
{
	return kcall(KAOS_SYS_VM_PROTECT, g_domain, reinterpret_cast<uint64_t>(at), pages,
	             KAOS_PROT_READ)
	           .status == KAOS_OK;
}

uint64_t sys::resolve(uint64_t resolver)
{
	return reinterpret_cast<uint64_t (*)(uint64_t, const kaos_support_page*)>(resolver)(
	    g_support->isa_common, g_support);
}

void sys::call(uint64_t function)
{
	reinterpret_cast<void (*)()>(function)();
}

void* sys::thread_pointer()
{
	return reinterpret_cast<void*>(kaos_thread_pointer());
}

void sys::set_thread_pointer(void* tp)
{
	__asm__ volatile("mv tp, %0" : : "r"(tp));
}

uint64_t sys::stack_guard()
{
	return g_stack_guard;
}

const void* sys::debugger_list()
{
	return &g_debug;
}

const kaos_support_page* sys::support()
{
	return g_support;
}

void sys::lock(Lock l)
{
	rld::Lock& k = g_locks[static_cast<uint32_t>(l)];
	void* const me = thread_pointer();
	if (__atomic_load_n(&k.owner, __ATOMIC_RELAXED) == me && me != nullptr) {
		k.depth++;
		return;
	}
	uint32_t was = 0;
	if (!__atomic_compare_exchange_n(&k.word, &was, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
		while (__atomic_exchange_n(&k.word, 2, __ATOMIC_ACQUIRE) != 0) {
			(void)kcall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<uint64_t>(&k.word), 2);
		}
	}
	__atomic_store_n(&k.owner, me, __ATOMIC_RELAXED);
	k.depth = 1;
}

void sys::unlock(Lock l)
{
	rld::Lock& k = g_locks[static_cast<uint32_t>(l)];
	if (--k.depth != 0) {
		return;
	}
	__atomic_store_n(&k.owner, static_cast<void*>(nullptr), __ATOMIC_RELAXED);
	if (__atomic_exchange_n(&k.word, 0, __ATOMIC_RELEASE) == 2) {
		(void)kcall(KAOS_SYS_ADDR_WAKE, reinterpret_cast<uint64_t>(&k.word), 1);
	}
}

[[gnu::noinline]] void sys::debug_break()
{
	__asm__ volatile("");
}

} // namespace kaos::rld

// The one thing that system/libs/fs wants of a service: its rings are mapped there.
kaos_handle_t kaos::service::own_domain()
{
	return kaos::rld::g_domain;
}

using namespace kaos::rld;

extern "C" uint64_t rld_main(const void* block, const kaos_support_page* support, char* own_base)
{
	g_support = support;
	// Without a block there is nobody to tell, and no domain handle to end the team with.
	if (kaos::startup_open(block, g_startup) != kaos::StartupError::Ok) {
		(void)kaos_syscall(KAOS_SYS_THREAD_EXIT, KAOS_EXIT_NOT_STARTED, 0, 0, 0, 0, 0);
		__builtin_trap();
	}
	g_domain = g_startup.slot(KAOS_SLOT_DOMAIN);
	g_loader = g_startup.slot(KAOS_SLOT_LOADER);
	uint8_t key[32];
	kaos::startup_key(g_startup.header().random, kaos::RandomUse::Addresses, key);
	g_addresses.seed(key);
	kaos::startup_key(g_startup.header().random, kaos::RandomUse::StackGuard, key);
	kaos::ChaCha20 guard;
	guard.seed(key);
	g_stack_guard = guard.word() & ~uint64_t{0xff}; // its first byte ends a string
	return start(block, own_base);
}
