// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// rld.scope, rld.tls and rld.dtv (LLD-10.5 §8): runtime_loader's linker over the images of
// images.c, which the pinned Clang and LLD made for RV64. The test reads what the linker wrote.
#include "fake.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <kaos/ktest/ktest.hpp>
#include <memory>
#include <thread>

using namespace kaos::rld;
using rldtest::Fake;
using rldtest::Thread;

namespace {

struct Team : Fake {
	Message why;
	std::unique_ptr<Thread> main;

	explicit Team(const std::string& v = "libv.so")
	{
		const std::string dir = KAOS_RLD_IMAGES "/";
		for (const char* n : {"liba.so", "libb.so", "libc.so", "libaddon.so", "libhelper.so",
		                      "libfixed.so", "liblarge.so", "libbroken.so", "liborphan.so"}) {
			add(std::string("/system/lib/") + n, dir + n);
		}
		add("/system/lib/libv.so", dir + v);
		add("prog", dir + "prog");
		add("rld", dir + "runtime_loader");
		g_linker.add_directory("/program/lib");
		g_linker.add_directory("/system/lib");
	}
	// An image that the linker does not map itself: the program, and the loader.
	static char* map(const char* name, kaos::loader::Image& image, uint64_t& pages)
	{
		if (sys::find_image(name, image) != 0) {
			return nullptr;
		}
		const kaos_image_segment& last = image.segments[image.segment_count - 1];
		pages = (last.vaddr + last.memsz + 4095) / 4096;
		return sys::map_image(image, pages);
	}
	bool start()
	{
		kaos::loader::Image own, image;
		uint64_t pages = 0;
		char* const self = map("rld", own, pages);
		if (self == nullptr || g_linker.add_self(self, "rld", why) == nullptr) {
			return false;
		}
		char* const base = map("prog", image, pages);
		if (base == nullptr || !g_linker.start(base, pages, image.id, "prog", why)) {
			return false;
		}
		main = std::make_unique<Thread>();
		return g_linker.finish_start(why);
	}
	bool must_start()
	{
		const bool ok = start();
		if (!ok) {
			std::fprintf(stderr, "%s\n", why.text());
		}
		return ok;
	}
	Module* open(const char* name, int mode = RTLD_NOW) { return g_linker.open(name, mode, why); }
	// The same where it should work: a failure says why.
	Module* must_open(const char* name)
	{
		Module* const m = open(name);
		if (m == nullptr) {
			std::fprintf(stderr, "%s\n", why.text());
		}
		return m;
	}
};

Module* module(const char* soname)
{
	for (Module* m = g_linker.first(); m != nullptr; m = m->next) {
		if (kaos::elf::same_name(m->soname(), soname)) {
			return m;
		}
	}
	return nullptr;
}

const kaos::elf::Sym* symbol(const Module* m, const char* name)
{
	return kaos::elf::lookup(m->view(), m->tables, name, kaos::elf::gnu_hash(name), nullptr);
}

uint64_t address(const Module* m, const char* name)
{
	return m->address + symbol(m, name)->value;
}

// The word at a symbol.
uint64_t word(const Module* m, const char* name)
{
	return *reinterpret_cast<const uint64_t*>(address(m, name));
}

// Where a thread-local variable of the running thread is, by the slow half of __tls_get_addr.
char* tls(const Module* m, const char* name)
{
	return static_cast<char*>(g_linker.tls_address(
	    {.module = m->tls_id, .offset = symbol(m, name)->value - KAOS_TLS_DTV_OFFSET}));
}

// lui a0 / addi a0, or their short form with tp: the number they make.
// The immediate of an I-type instruction.
int64_t immediate(uint32_t instruction)
{
	const int64_t v = instruction >> 20;
	return v < 2048 ? v : v - 4096;
}

int64_t decode_offset(uint64_t at)
{
	uint32_t i[2];
	std::memcpy(i, reinterpret_cast<const void*>(at), sizeof i);
	if ((i[0] & 0x7f) == 0x37) {
		return int64_t{int32_t(i[0] & 0xfffff000)} + immediate(i[1]);
	}
	return immediate(i[0]);
}

} // namespace

// ---- Lookup -------------------------------------------------------------------------------------

KTEST_CASE(rld_scope, order)
{
	Team t;
	REQUIRE(t.must_start());
	const Module *prog = g_linker.program(), *a = module("liba.so"), *b = module("libb.so"),
	             *c = module("libc.so");
	REQUIRE(a != nullptr && b != nullptr && c != nullptr);
	// The program needs a, then b; a needs c. So b, one step away, comes before c by way of a.
	CHECK_MSG(word(prog, "p_who") == address(b, "who"), "the program sees c's symbol, not b's");
	CHECK(word(a, "a_who") == address(b, "who"));
	CHECK(word(prog, "p_only_c") == address(c, "only_c"));
	CHECK(word(a, "a_prog") == address(prog, "in_prog"));
	CHECK(word(c, "c_a") == address(a, "only_a")); // the circle
	CHECK(word(prog, "p_nowhere") == 0);           // weak, and nowhere
}

KTEST_CASE(rld_scope, versions)
{
	{
		Team t;
		REQUIRE(t.must_start());
		const Module* const v = module("libv.so");
		// libv has v_two as `versioned`'s default and v_one as its old one.
		const uint64_t at = word(g_linker.program(), "p_versioned");
		REQUIRE(at != 0);
		CHECK(*reinterpret_cast<const int*>(at) == 2);
		CHECK(v->contains(at));
	}
	Team old("libv1.so");
	CHECK(!old.start());
	CHECK(std::string(old.why.text()) == "libv.so: no version TWO, needed by prog");
	CHECK(old.why.code() == kMissingSymbol);
}

// LLD-11.1 §3.1: the same library, from where the system is and from elsewhere.
KTEST_CASE(rld_scope, private_version)
{
	Team t;
	const std::string user = KAOS_RLD_IMAGES "/libuser.so";
	t.add("/system/lib/libkit.so", KAOS_RLD_IMAGES "/libkit.so");
	t.add("/system/add-ons/libuser.so", user);
	t.add("/home/libuser.so", user);
	t.add("/system/../home/libuser.so", user);
	t.add("/systems/libuser.so", user);
	REQUIRE(t.must_start());
	for (const char* p :
	     {"/home/libuser.so", "/system/../home/libuser.so", "/systems/libuser.so"}) {
		CHECK_MSG(t.open(p) == nullptr, "the program outside /system was loaded");
		CHECK(t.why.code() == kMissingSymbol);
		CHECK(std::string(t.why.text()) ==
		      std::string("libkit.so: KAOS_PRIVATE is for the system's own programs, needed by ") +
		          p);
	}
	CHECK(module("libkit.so") == nullptr);
	CHECK(t.must_open("/system/add-ons/libuser.so") != nullptr);
}

KTEST_CASE(rld_scope, own_directory_first)
{
	Team t;
	t.add("/program/lib/libb.so", KAOS_RLD_IMAGES "/libb.so");
	t.add("/system/lib/libb.so", KAOS_RLD_IMAGES "/libhelper.so");
	REQUIRE(t.must_start());
	CHECK(std::string(module("libb.so")->name) == "/program/lib/libb.so");
}

KTEST_CASE(rld_scope, missing)
{
	Team t;
	REQUIRE(t.must_start());
	const int before = t.mapped;
	CHECK(t.open("libbroken.so") == nullptr);
	CHECK(std::string(t.why.text()) ==
	      "missing_symbol: no such symbol, needed by /system/lib/libbroken.so");
	CHECK(t.open("liborphan.so") == nullptr);
	CHECK(std::string(t.why.text()) ==
	      "libghost.so: no such file, needed by /system/lib/liborphan.so");
	CHECK(t.why.code() == kMissingLibrary);
	CHECK(t.open("libnone.so") == nullptr);
	CHECK(std::string(t.why.text()) == "libnone.so: no such file");
	CHECK(t.mapped == before); // nothing of them is left
	CHECK(module("libbroken.so") == nullptr);
	t.files.erase("/system/lib/libc.so");
	CHECK(t.open("libc.so") != nullptr); // it is here already
}

KTEST_CASE(rld_scope, relocations)
{
	Team t;
	REQUIRE(t.must_start());
	const Module* const m = t.must_open("libaddon.so");
	REQUIRE(m != nullptr);
	const Module* const h = module("libhelper.so");
	CHECK(word(m, "add_prog") == address(g_linker.program(), "in_prog"));
	CHECK(word(m, "add_helper") == address(h, "in_helper"));
	CHECK(word(m, "add_chosen") == t.resolver_answer);
	CHECK(m->contains(word(m, "add_hidden")));
	// Resolvers run once every image is right, and constants are read-only after that.
	const std::vector<uint64_t> want{address(m, "chosen"), word(h, "helper_init_at"),
	                                 word(m, "addon_init_at")};
	CHECK(t.called == want);
	CHECK(t.read_only.contains(m->address + (m->headers.relro.vaddr & ~uint64_t{4095})));
	// Same file, other name: the same image.
	t.add("/elsewhere/addon", KAOS_RLD_IMAGES "/libaddon.so");
	CHECK(t.open("/elsewhere/addon") == m);
}

KTEST_CASE(rld_scope, dlsym)
{
	Team t;
	REQUIRE(t.must_start());
	Module* const m = t.must_open("libaddon.so");
	REQUIRE(m != nullptr);
	const auto find = [&](void* handle, const char* name, const Module* from) {
		return reinterpret_cast<uint64_t>(
		    g_linker.symbol(handle, name, from->address + 4096, t.why));
	};
	const Module *prog = g_linker.program(), *b = module("libb.so"), *c = module("libc.so"),
	             *h = module("libhelper.so");
	CHECK(find(m, "in_helper", prog) == address(h, "in_helper"));
	CHECK(find(m, "in_prog", prog) == 0);
	CHECK(find(RTLD_DEFAULT, "in_helper", prog) == 0); // a local add-on
	CHECK(find(RTLD_DEFAULT, "in_helper", m) == address(h, "in_helper"));
	CHECK(find(RTLD_DEFAULT, "who", prog) == address(b, "who"));
	CHECK(find(RTLD_NEXT, "who", b) == address(c, "who"));
	CHECK(find(RTLD_SELF, "who", b) == address(b, "who"));
	CHECK(find(m, "chosen", prog) == t.resolver_answer);
	CHECK(find(m, "t_addon", prog) == reinterpret_cast<uint64_t>(tls(m, "t_addon")));
	CHECK(find(m, "nothing", prog) == 0);
	CHECK(std::string(t.why.text()) == "nothing: no such symbol");
	CHECK(t.open("libaddon.so", RTLD_NOW | RTLD_GLOBAL) == m);
	CHECK(find(RTLD_DEFAULT, "in_helper", prog) == address(h, "in_helper"));
	const char* name = nullptr;
	uint64_t value = 0;
	CHECK(g_linker.containing(address(h, "in_helper") + 1) == h);
	REQUIRE(g_linker.nearest(address(h, "in_helper") + 1, name, value));
	CHECK(std::string(name) == "in_helper" && value == address(h, "in_helper"));
}

// ---- Initialisers, dlopen and dlclose -----------------------------------------------------------

KTEST_CASE(rld_life, init_order)
{
	Team t;
	REQUIRE(t.must_start());
	CHECK(t.called.empty());
	g_linker.run_program_init();
	const auto at = [](const char* lib, const char* name) {
		return word(lib == nullptr ? g_linker.program() : module(lib), name);
	};
	// What is needed comes first; the circle of a and c is cut where the program entered it.
	const std::vector<uint64_t> want{at("libc.so", "c_init_at"), at("liba.so", "a_init_at"),
	                                 at("libb.so", "b_init_at"), at(nullptr, "prog_init_at")};
	CHECK(t.called == want);
	t.called.clear();
	g_linker.run_all_fini();
	const std::vector<uint64_t> back{at(nullptr, "prog_fini_at"), at("libb.so", "b_fini_at"),
	                                 at("liba.so", "a_fini_at"), at("libc.so", "c_fini_at")};
	CHECK(t.called == back);
}

KTEST_CASE(rld_life, open_close)
{
	Team t;
	REQUIRE(t.must_start());
	g_linker.run_program_init();
	const int mapped = t.mapped;
	const uint64_t used = g_linker.heap().in_use();
	for (int round = 0; round < 3; round++) {
		Module* const m = t.must_open("libaddon.so");
		REQUIRE(m != nullptr);
		CHECK(t.open("libaddon.so") == m);
		CHECK(t.mapped == mapped + 2);
		(void)tls(m, "t_addon");
		const uint64_t addon_fini = word(m, "addon_fini_at"),
		               helper_fini = word(module("libhelper.so"), "helper_fini_at");
		CHECK(g_linker.close(m, t.why));
		CHECK(module("libaddon.so") == m); // opened twice
		g_linker.hold(m->address + 100, 1);
		CHECK(g_linker.close(m, t.why));
		CHECK(module("libaddon.so") == m); // a destructor has yet to run
		CHECK(t.open("libaddon.so") == m);
		g_linker.hold(m->address + 100, -1);
		t.called.clear();
		CHECK(g_linker.close(m, t.why));
		CHECK(module("libaddon.so") == nullptr && module("libhelper.so") == nullptr);
		CHECK((t.called == std::vector<uint64_t>{addon_fini, helper_fini}));
		CHECK(t.mapped == mapped);
		CHECK(g_linker.heap().in_use() == used);
		CHECK(!g_linker.close(m, t.why));
	}
	Module* const kept = t.open("libaddon.so", RTLD_NOW | RTLD_NODELETE);
	CHECK(g_linker.close(kept, t.why));
	CHECK(module("libaddon.so") == kept);
	CHECK(t.open("libfixed.so", RTLD_NOW | RTLD_NOLOAD) == nullptr);
	CHECK(t.open(nullptr) == g_linker.program());
}

// ---- Thread-local storage -----------------------------------------------------------------------

KTEST_CASE(rld_tls, static_offsets)
{
	Team t;
	REQUIRE(t.must_start());
	Thread* const me = t.main.get();
	char* const tp = static_cast<char*>(me->area.tp);
	const Module* const prog = g_linker.program();
	CHECK(prog->headers.tls.vaddr % prog->headers.tls_align != 0); // or this case shows nothing
	CHECK_MSG(tls(prog, "t_prog") - tp == decode_offset(address(prog, "prog_tls")),
	          "the program's block is not where the linker assumed");
	uint64_t end = 0;
	uint32_t modules = 0;
	for (const Module* m = g_linker.first(); m != nullptr; m = m->next) {
		if (m->tls_id == 0) {
			continue;
		}
		modules++;
		CHECK(m->tls_static);
		CHECK(m->tls_offset >= end); // no two share a byte
		CHECK((reinterpret_cast<uint64_t>(tp) + m->tls_offset - m->headers.tls.vaddr) %
		          m->headers.tls_align ==
		      0);
		end = m->tls_offset + m->headers.tls_memsz;
		for (uint64_t i = 0; i < m->tables.rela_count; i++) {
			const kaos::elf::Rela& r = m->tables.rela[i];
			if (r.type() == kaos::elf::kRTlsTpRel64) {
				const char* const name = m->tables.strings + m->tables.symbols[r.symbol()].name;
				CHECK(tp + *reinterpret_cast<const int64_t*>(m->address + r.offset) ==
				      tls(module("liba.so"), name));
			}
		}
	}
	CHECK(modules == 5);
	CHECK(reinterpret_cast<uint64_t>(tls(module("liba.so"), "t_a")) % 256 == 0);
	CHECK(*reinterpret_cast<int*>(tls(module("liba.so"), "t_a")) == 0x0a);
	CHECK(std::strcmp(tls(module("libb.so"), "t_b"), "bbbb") == 0);
	CHECK(reinterpret_cast<int*>(tls(module("libc.so"), "t_c"))[2] == 3);
	CHECK(*reinterpret_cast<int*>(tls(prog, "t_prog")) == 0);
	const auto* const tcb = reinterpret_cast<const kaos_tcb*>(tp - KAOS_TCB_SIZE);
	CHECK(tcb->self == tp && tcb->stack_guard == 0xabcdef00 && tcb->support == sys::support());
}

KTEST_CASE(rld_tls, surplus)
{
	Team t;
	REQUIRE(t.must_start());
	// This thread was made before the add-on; its block is there all the same.
	Module* const m = t.must_open("libfixed.so");
	REQUIRE(m != nullptr);
	CHECK(m->tls_static);
	char* const tp = static_cast<char*>(t.main->area.tp);
	CHECK(tls(m, "t_fixed") == tp + m->tls_offset);
	CHECK(*reinterpret_cast<int*>(tls(m, "t_fixed")) == 6);
	CHECK(t.open("liblarge.so") == nullptr); // 400 bytes of the 2048 are gone
	CHECK(t.why.code() == kNoMemory);
	CHECK(std::string(t.why.text()).find("no room for its thread-local variables") !=
	      std::string::npos);
	CHECK(g_linker.close(m, t.why));
	Module* const again = t.open("libfixed.so");
	CHECK(again != nullptr &&
	      again->tls_offset == static_cast<uint64_t>(tls(again, "t_fixed") - tp));
}

KTEST_CASE(rld_dtv, reused_number)
{
	Team t;
	REQUIRE(t.must_start());
	Module* const m = t.must_open("libaddon.so");
	REQUIRE(m != nullptr);
	const uint32_t id = m->tls_id;
	*reinterpret_cast<int*>(tls(m, "t_addon")) = 5;
	// The image of a block is taken after relocation.
	CHECK(*reinterpret_cast<uint64_t*>(tls(m, "t_pointer")) == address(m, "in_addon"));
	CHECK(g_linker.close(m, t.why));
	Module* const n = t.must_open("libaddon.so");
	REQUIRE(n != nullptr);
	CHECK(n->tls_id == id);
	CHECK_MSG(*reinterpret_cast<int*>(tls(n, "t_addon")) == 77,
	          "an image has the variables of the one that had its number before");
}

// dlopen and dlclose on one thread while others make their blocks and read them; for TSan too.
KTEST_CASE(rld_dtv, threads)
{
	Team t;
	REQUIRE(t.must_start());
	std::atomic<bool> stop = false;
	std::atomic<uint32_t> wrong = 0, ready = 0;
	Module* const kept = t.must_open("libhelper.so");
	REQUIRE(kept != nullptr);
	std::vector<std::thread> readers;
	readers.reserve(3);
	for (int i = 0; i < 3; i++) {
		readers.emplace_back([&] {
			while (!stop.load()) {
				const Thread me;
				ready++;
				for (int k = 0; k < 50; k++) {
					sys::lock(sys::Lock::Table);
					auto* const v = reinterpret_cast<int*>(tls(kept, "t_helper"));
					sys::unlock(sys::Lock::Table);
					wrong += *v != 9 + k;
					*v = 9 + k + 1;
				}
			}
		});
	}
	while (ready.load() < 3) {
		std::this_thread::yield();
	}
	for (int i = 0; i < 200; i++) {
		Module* const m = t.open(i % 2 == 0 ? "libaddon.so" : "libfixed.so");
		wrong += m == nullptr;
		if (m != nullptr) {
			g_linker.close(m, t.why);
		}
	}
	stop = true;
	for (std::thread& r : readers) {
		r.join();
	}
	CHECK(wrong.load() == 0);
}
