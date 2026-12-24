// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The images of one team (LLD-10.5 §4.6, §4.7): loading with what they need, looking symbols up,
// relocating, thread-local storage, initialisers, and dlopen's part of it.
#pragma once

#include "heap.hpp"
#include "message.hpp"

#include <kaos/elf/elf.hpp>
#include <kaos/startup.hpp>

namespace kaos::rld {

struct Module {
	// struct link_map (<link.h>): debuggers read these five.
	uint64_t address = 0; // the image's address 0
	const char* name = nullptr;
	const elf::Dyn* dynamic = nullptr;
	Module* next = nullptr;
	Module* previous = nullptr;

	uint64_t image_id = 0;
	uint64_t pages = 0;
	elf::Headers headers;
	elf::Dynamic tables;
	const elf::Version* versions = nullptr; // by index; name null: none of that index
	uint32_t version_count = 0;
	Module** needs = nullptr; // what DT_NEEDED names, in order
	uint32_t need_count = 0;

	uint32_t tls_id = 0; // 0: no TLS
	bool tls_static = false;
	uint64_t tls_offset = 0; // from tp, if static

	uint32_t opens = 0; // dlopen without dlclose
	int32_t holds = 0;  // thread_local destructors that have not run
	bool permanent = false;
	bool has_ifunc = false;
	bool initialized = false;
	bool visited = false;            // of the walk under way
	Module* finish_before = nullptr; // initialised just before this one
	Module* open_root = nullptr;     // the dlopen that brought it; null in the global scope

	elf::View view() const
	{
		return elf::View::of_memory(headers, reinterpret_cast<const std::byte*>(address));
	}
	const char* soname() const { return tables.soname != nullptr ? tables.soname : name; }
	bool contains(uint64_t a) const { return a >= address && a - address < pages * sys::kPage; }
};

// Below the thread's private record, at a fixed distance from tp.
struct Area {
	Area* next;
	Area* previous;
	char* memory;
	uint64_t size, align;
	char* error; // dlerror's text
	bool error_new;
};

struct List {
	Module** items = nullptr;
	uint32_t count = 0;
};

class Linker
{
  public:
#ifdef KAOS_RLD_FLAW_NO_SURPLUS
	static constexpr uint64_t kSurplus = 0;
#else
	static constexpr uint64_t kSurplus = 2048; // LLD-10.5 §4.7
#endif

	// Where names without a slash are looked for, in order; the strings stay.
	void add_directory(const char* path);

	// ---- At the start, on the only thread there is ----
	Module* add_self(char* base, const char* name, Message& why);
	// The program, already in its place; then everything it needs.
	bool start(char* base, uint64_t pages, uint64_t image_id, const char* path, Message& why);
	// The first thread's block; then relocation, which needs it.
	bool finish_start(Message& why);

	// ---- For any thread ----
	// dlopen and dlclose, with their locks.
	Module* open(const char* path, int mode, Message& why);
	bool close(Module* m, Message& why);
	// `caller` is an address in the image that asks, for RTLD_DEFAULT, _NEXT and _SELF.
	void* symbol(void* handle, const char* name, uint64_t caller, Message& why);
	Module* containing(uint64_t address);
	bool nearest(uint64_t address, const char*& name, uint64_t& value);
	void hold(uint64_t address, int change);

	bool create_area(KaosTlsArea& out);
	void destroy_area(KaosTlsArea& area);
	void* tls_address(const TlsIndex& index);
	static Area* area_of(void* tp);

	void run_program_init();
	void run_all_fini();

	Module* first() const { return head_; }
	Module* program() const { return program_; }
	const char* library_directory(uint32_t n) const { return n < dirs_ ? dir_[n] : nullptr; }
	uint64_t added() const { return adds_; }
	uint64_t removed() const { return subs_; }
	Heap& heap() { return heap_; }
	void* tls_block(const Module& m, void* tp) const; // null: not made yet

  private:
	struct Definition {
		const Module* module = nullptr;
		const elf::Sym* symbol = nullptr;
	};

	Module* load(const char* name, const Module* needed_by, Message& why);
	Module* adopt(char* base, uint64_t pages, uint64_t id, const char* name, Message& why);
	bool load_needs(Module* from, Message& why);
	Module* open_locked(const char* path, int mode, Message& why);
	bool add_tree(Module* root, Module* first_new, Message& why);
	bool make_global(Module* root, Message& why);
	bool check_versions(const Module& m, Message& why);
	static bool check_private(const Module& m, Message& why);
	bool read_versions(Module& m);
	void link(Module* m);
	void unlink(Module* m);
	void discard(Module* m);
	char* copy(const char* s);
	Module* loaded(const char* name);
	Module* loaded_in(const char* directory, const char* name);

	bool set_global(Message& why);
	bool breadth_first(Module* root, List& out);
	bool dependency_order(Module* const* roots, uint32_t count, List& out);
	void visit(Module* m, List& out);
	void clear_marks();
	void drop(List& l);

	Definition find(const char* name, uint32_t hash, const elf::Version* version,
	                const List& scope) const;
	bool define(const Module& m, uint32_t symbol, const List& scope, Definition& out, Message& why);
	bool relocate(Module& m, const List& scope, Message& why);
	bool relocate_table(Module& m, const elf::Rela* table, uint64_t count, const List& scope,
	                    bool ifuncs, Message& why);
	bool relocate_all(const List& order, const List& scope, Message& why);

	bool number_tls(Module& m, Message& why);
	bool make_tls_static(Module& m, Message& why);
	void refresh_tls(const Module& m);
	void drop_tls(Module& m);
	kaos_dtv* grow_dtv(kaos_tcb& tcb, uint64_t id);

	void initialize(const List& order);
	void finish(Module* m);
	void sweep();
	void mark_kept();

	Heap heap_;
	Module* head_ = nullptr;
	Module* tail_ = nullptr;
	Module* program_ = nullptr;
	Module* self_ = nullptr;
	Module* finished_last_ = nullptr; // the latest initialised
	List global_;
	uint64_t adds_ = 0, subs_ = 0;

	static constexpr uint32_t kDirectories = 16;
	const char* dir_[kDirectories]{};
	uint32_t dirs_ = 0;

	Module** tls_ = nullptr; // by id; [0] unused
	uint32_t tls_capacity_ = 0, tls_last_ = 0;
	uint64_t tls_end_ = 0;  // of the static blocks so far
	uint64_t tls_size_ = 0; // with the surplus: fixed at the start
	uint64_t tls_align_ = KAOS_TCB_ALIGN;
	Area* areas_ = nullptr;
	bool started_ = false;
};

extern Linker g_linker;

} // namespace kaos::rld
