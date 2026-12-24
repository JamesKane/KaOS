// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "linker.hpp"

#include <dlfcn.h>
#include <kaos/abi/version.h>
#include <kaos/loader/protocol.h>
#include <new>

namespace kaos::rld {

constinit Linker g_linker;

namespace {

uint64_t length(const char* s)
{
	uint64_t n = 0;
	while (s[n] != 0) {
		n++;
	}
	return n;
}

bool has_slash(const char* s)
{
	while (*s != 0 && *s != '/') {
		s++;
	}
	return *s == '/';
}

uint64_t align_up(uint64_t x, uint64_t a)
{
	return (x + a - 1) & ~(a - 1);
}

} // namespace

// ---- The list of images ------------------------------------------------------------------------

void Linker::add_directory(const char* path)
{
	if (dirs_ < kDirectories) {
		dir_[dirs_++] = path;
	}
}

char* Linker::copy(const char* s)
{
	const uint64_t n = length(s) + 1;
	auto* const to = heap_.make<char>(n);
	if (to != nullptr) {
		__builtin_memcpy(to, s, n);
	}
	return to;
}

void Linker::link(Module* m)
{
	m->previous = tail_;
	(tail_ != nullptr ? tail_->next : head_) = m;
	tail_ = m;
	adds_++;
}

void Linker::unlink(Module* m)
{
	(m->previous != nullptr ? m->previous->next : head_) = m->next;
	(m->next != nullptr ? m->next->previous : tail_) = m->previous;
	subs_++;
}

// Everything of an image that is in the list no more, or never was.
void Linker::discard(Module* m)
{
	drop_tls(*m);
	sys::unmap_image(reinterpret_cast<char*>(m->address), m->pages);
	sys::release_image(m->image_id);
	heap_.free(const_cast<elf::Version*>(m->versions), m->version_count * sizeof(elf::Version),
	           alignof(elf::Version));
	heap_.free(m->needs, m->need_count * sizeof(Module*), alignof(Module*));
	heap_.free(const_cast<char*>(m->name), length(m->name) + 1, 1);
	heap_.free(m, sizeof(Module), alignof(Module));
}

Module* Linker::loaded(const char* name)
{
	for (Module* m = head_; m != nullptr; m = m->next) {
		if (elf::same_name(m->name, name) ||
		    (m->tables.soname != nullptr && elf::same_name(m->tables.soname, name))) {
			return m;
		}
	}
	return self_ != nullptr && elf::same_name(self_->soname(), name) ? self_ : nullptr;
}

Module* Linker::loaded_in(const char* directory, const char* name)
{
	const uint64_t n = length(directory);
	for (Module* m = head_; m != nullptr; m = m->next) {
		if (length(m->name) > n && __builtin_memcmp(m->name, directory, n) == 0 &&
		    m->name[n] == '/' && elf::same_name(m->name + n + 1, name)) {
			return m;
		}
	}
	return nullptr;
}

Module* Linker::containing(uint64_t address)
{
	for (Module* m = head_; m != nullptr; m = m->next) {
		if (m->contains(address)) {
			return m;
		}
	}
	return self_ != nullptr && self_->contains(address) ? self_ : nullptr;
}

// ---- Loading ------------------------------------------------------------------------------------

Module* Linker::adopt(char* base, uint64_t pages, uint64_t id, const char* name, Message& why)
{
	auto* const at = heap_.make<Module>();
	char* const own_name = copy(name);
	if (at == nullptr || own_name == nullptr) {
		why.begin(kNoMemory);
		why << name << ": not enough memory";
		heap_.free(at, sizeof(Module), alignof(Module));
		heap_.free(own_name, length(name) + 1, 1);
		return nullptr;
	}
	auto* const m = new (at) Module;
	m->address = reinterpret_cast<uint64_t>(base);
	m->pages = pages;
	m->image_id = id;
	m->name = own_name;
	const elf::Limits limits{.abi_version = KAOS_ABI_VERSION,
	                         .isa_have = sys::support()->isa_common};
	// The headers are in the image's first segment, which is a page at least.
	elf::Error e = elf::read_headers({reinterpret_cast<const std::byte*>(base), sys::kPage},
	                                 elf::kVaddrMax, limits, m->headers);
	if (e == elf::Error::Ok) {
		e = elf::read_dynamic(m->view(), m->tables);
	}
	if (e != elf::Error::Ok || !read_versions(*m)) {
		why.begin(e != elf::Error::Ok ? kNotAnExecutable : kNoMemory);
		why << name << ": not an image KaOS can load (" << elf::error_name(e) << ")";
		m->headers.has_tls = false;
		discard(m);
		return nullptr;
	}
	m->dynamic = m->tables.table;
	return m;
}

bool Linker::read_versions(Module& m)
{
	const elf::Dynamic& d = m.tables;
	if (d.versions == nullptr) {
		return true;
	}
	uint32_t count = 0;
	for (uint32_t i = 0; i < d.symbol_count; i++) {
		const uint32_t index = d.versions[i] & uint32_t{elf::kVerIndex};
		count = index >= count ? index + 1 : count;
	}
	auto* const table = heap_.make<elf::Version>(count);
	if (table == nullptr) {
		return false;
	}
	m.versions = table;
	m.version_count = count;
	for (uint32_t i = 2; i < count; i++) {
		if (const auto v = elf::version_of(m.view(), d, static_cast<uint16_t>(i)); v) {
			table[i] = *v;
		}
	}
	return true;
}

Module* Linker::load(const char* name, const Module* needed_by, Message& why)
{
	if (Module* const m = loaded(name); m != nullptr) {
		return m;
	}
	const auto fail = [&](int32_t code, const char* text) {
		why.begin(code);
		why << name << ": " << text;
		if (needed_by != nullptr) {
			why << ", needed by " << needed_by->name;
		}
		return nullptr;
	};
	loader::Image image;
	uint32_t error = KAOS_LOADER_NO_FILE, denied = 0;
	char path[1024];
	const uint64_t n = length(name);
	const bool direct = has_slash(name);
	for (uint32_t i = 0; error == KAOS_LOADER_NO_FILE && i < (direct ? 1 : dirs_); i++) {
		const uint64_t d = direct ? 0 : length(dir_[i]);
		if (d + 1 + n + 1 > sizeof path) {
			continue;
		}
		if (!direct) {
			__builtin_memcpy(path, dir_[i], d);
			path[d] = '/';
		}
		__builtin_memcpy(path + (direct ? 0 : d + 1), name, n + 1);
		error = sys::find_image(path, image);
		// A directory without EXECUTE has no libraries: the next one may.
		if (error == KAOS_LOADER_NO_RIGHTS) {
			denied = error;
			error = KAOS_LOADER_NO_FILE;
		}
	}
	error = error == KAOS_LOADER_NO_FILE && denied != 0 ? denied : error;
	if (error != 0) {
		return fail(error == KAOS_LOADER_NO_FILE     ? kMissingLibrary
		            : error == KAOS_LOADER_NO_MEMORY ? kNoMemory
		                                             : kNotAnExecutable,
		            loader::error_text(error));
	}
	// Two names for one file are one image.
	for (Module* m = head_; m != nullptr; m = m->next) {
		if (m->image_id == image.id && image.id != 0) {
			sys::drop_image(image);
			sys::release_image(image.id);
			return m;
		}
	}
	const kaos_image_segment& last = image.segments[image.segment_count - 1];
	const uint64_t pages = align_up(last.vaddr + last.memsz, sys::kPage) / sys::kPage;
	char* const base = sys::map_image(image, pages);
	if (base == nullptr) {
		sys::release_image(image.id);
		return fail(kNoMemory, "not enough memory");
	}
	Module* const m = adopt(base, pages, image.id, path, why);
	if (m != nullptr) {
		link(m);
	}
	return m;
}

// Breadth first: the list grows at its end while this walks it.
bool Linker::load_needs(Module* from, Message& why)
{
	for (Module* m = from; m != nullptr; m = m->next) {
		if (!check_private(*m, why)) {
			return false;
		}
		uint32_t count = 0;
		while (m->tables.needed(count) != nullptr) {
			count++;
		}
		m->needs = count != 0 ? heap_.make<Module*>(count) : nullptr;
		if (count != 0 && m->needs == nullptr) {
			why.begin(kNoMemory);
			why << m->name << ": not enough memory";
			return false;
		}
		m->need_count = count;
		for (uint32_t i = 0; i < count; i++) {
			m->needs[i] = load(m->tables.needed(i), m, why);
			if (m->needs[i] == nullptr) {
				return false;
			}
		}
		if (!check_versions(*m, why) || !number_tls(*m, why)) {
			return false;
		}
	}
	return true;
}

// The kits' private symbols are for what comes with the system (LLD-11.1 §3.1). It is no guard: who
// makes a team's namespace says what is `/system` in it.
bool Linker::check_private(const Module& m, Message& why)
{
#ifdef KAOS_RLD_FLAW_PRIVATE
	return true;
#endif
	constexpr char kSystem[] = "/system/";
	uint32_t same = 0;
	while (same < sizeof kSystem - 1 && m.name[same] == kSystem[same]) {
		same++;
	}
	bool inside = same == sizeof kSystem - 1;
	for (const char* p = m.name; inside && *p != 0; p++) {
		inside = !(p[0] == '/' && p[1] == '.' && p[2] == '.' && (p[3] == '/' || p[3] == 0));
	}
	for (uint32_t i = 2; i < m.version_count && !inside; i++) {
		const elf::Version& want = m.versions[i];
		if (want.name != nullptr && want.file != nullptr &&
		    elf::same_name(want.name, "KAOS_PRIVATE")) {
			why.begin(kMissingSymbol);
			why << want.file << ": KAOS_PRIVATE is for the system's own programs, needed by "
			    << m.name;
			return false;
		}
	}
	return true;
}

bool Linker::check_versions(const Module& m, Message& why)
{
	for (uint32_t i = 2; i < m.version_count; i++) {
		const elf::Version& want = m.versions[i];
		if (want.name == nullptr || want.file == nullptr || want.weak) {
			continue;
		}
		const Module* const from = loaded(want.file);
		if (from == nullptr || from->tables.verdef_count == 0) {
			continue; // a library without versions fits any
		}
		bool found = false;
		for (uint32_t k = 2; k < from->version_count && !found; k++) {
			const elf::Version& have = from->versions[k];
			found = have.name != nullptr && have.file == nullptr && have.hash == want.hash &&
			        elf::same_name(have.name, want.name);
		}
		if (!found) {
			why.begin(kMissingSymbol);
			why << want.file << ": no version " << want.name << ", needed by " << m.name;
			return false;
		}
	}
	return true;
}

// ---- Orders and scopes --------------------------------------------------------------------------

void Linker::drop(List& l)
{
	heap_.free(l.items, uint64_t{l.count} * sizeof(Module*), alignof(Module*));
	l = {};
}

void Linker::clear_marks()
{
	for (Module* m = head_; m != nullptr; m = m->next) {
		m->visited = false;
	}
}

// `root` and what it needs, nearest first; without the loader itself, which every scope has last.
bool Linker::breadth_first(Module* root, List& out)
{
	uint32_t count = 0;
	for (Module* m = head_; m != nullptr; m = m->next) {
		m->visited = false;
		count++;
	}
	out.items = heap_.make<Module*>(count);
	if (out.items == nullptr) {
		return false;
	}
	uint32_t end = 0;
	out.items[end++] = root;
	root->visited = true;
#ifdef KAOS_RLD_FLAW_DEPTH_FIRST
	const auto walk = [&](auto& again, Module* m) -> void {
		for (uint32_t i = 0; i < m->need_count; i++) {
			if (Module* const n = m->needs[i]; n != self_ && !n->visited) {
				n->visited = true;
				out.items[end++] = n;
				again(again, n);
			}
		}
	};
	walk(walk, root);
#else
	for (uint32_t at = 0; at < end; at++) {
		const Module* const m = out.items[at];
		for (uint32_t i = 0; i < m->need_count; i++) {
			if (Module* const n = m->needs[i]; n != self_ && !n->visited) {
				n->visited = true;
				out.items[end++] = n;
			}
		}
	}
#endif
	// Rounded to what was allocated: drop() frees by count.
	if (end != count) {
		List exact;
		exact.items = heap_.make<Module*>(end);
		exact.count = end;
		if (exact.items != nullptr) {
			__builtin_memcpy(exact.items, out.items, end * sizeof(Module*));
		}
		out.count = count;
		drop(out);
		out = exact;
		return exact.items != nullptr;
	}
	out.count = end;
	return true;
}

void Linker::visit(Module* m, List& out)
{
	if (m == self_ || m->visited) {
		return;
	}
	m->visited = true;
	for (uint32_t i = 0; i < m->need_count; i++) {
		visit(m->needs[i], out);
	}
	out.items[out.count++] = m;
}

// What a module needs before the module itself. A circle is cut where it is entered.
bool Linker::dependency_order(Module* const* roots, uint32_t count, List& out)
{
	clear_marks();
	uint32_t all = 0;
	for (Module* m = head_; m != nullptr; m = m->next) {
		all++;
	}
	List order;
	order.items = heap_.make<Module*>(all);
	if (order.items == nullptr) {
		return false;
	}
	for (uint32_t i = 0; i < count; i++) {
		visit(roots[i], order);
	}
	out.items = heap_.make<Module*>(order.count);
	out.count = order.count;
	if (out.items != nullptr) {
		__builtin_memcpy(out.items, order.items, order.count * sizeof(Module*));
	}
	order.count = all;
	drop(order);
	return out.items != nullptr;
}

// The program's tree, then every tree opened with RTLD_GLOBAL.
bool Linker::set_global(Message& why)
{
	List tree;
	uint32_t count = 0;
	for (Module* m = head_; m != nullptr; m = m->next) {
		count += m->open_root == nullptr ? 1 : 0;
	}
	List all;
	all.items = heap_.make<Module*>(count);
	if (all.items == nullptr || !breadth_first(program_, tree)) {
		why.begin(kNoMemory);
		why << "not enough memory";
		return false;
	}
	for (uint32_t i = 0; i < tree.count; i++) {
		all.items[all.count++] = tree.items[i];
	}
	drop(tree); // breadth_first left the marks
	for (Module* m = head_; m != nullptr; m = m->next) {
		if (m->open_root == nullptr && !m->visited) {
			all.items[all.count++] = m;
		}
	}
	drop(global_);
	global_ = all;
	return true;
}

// ---- Symbols ------------------------------------------------------------------------------------

Linker::Definition Linker::find(const char* name, uint32_t hash, const elf::Version* version,
                                const List& scope) const
{
	const auto in = [&](const Module* m) {
		return elf::lookup(m->view(), m->tables, name, hash, version);
	};
	for (uint32_t i = 0; i < global_.count; i++) {
		if (const elf::Sym* const s = in(global_.items[i]); s != nullptr) {
			return {.module = global_.items[i], .symbol = s};
		}
	}
	for (uint32_t i = 0; i < scope.count; i++) {
		if (const elf::Sym* const s = in(scope.items[i]); s != nullptr) {
			return {.module = scope.items[i], .symbol = s};
		}
	}
	if (self_ != nullptr) {
		return {.module = self_, .symbol = in(self_)};
	}
	return {};
}

// The definition a module's own symbol `index` stands for; none, if it is weak and there is none.
bool Linker::define(const Module& m, uint32_t index, const List& scope, Definition& out,
                    Message& why)
{
	if (index == 0) {
		out = {.module = &m, .symbol = nullptr};
		return true;
	}
	const elf::Sym& s = m.tables.symbols[index];
	if (s.bind() == elf::kStbLocal || (s.defined() && s.visibility() != 0)) {
		out = {.module = &m, .symbol = &s}; // protected: the module's own
		return true;
	}
	const char* const name = m.tables.strings + s.name;
	const uint32_t v =
	    m.versions != nullptr ? m.tables.versions[index] & uint32_t{elf::kVerIndex} : 0;
	const elf::Version* const version =
	    v >= 2 && m.versions[v].name != nullptr ? &m.versions[v] : nullptr;
	out = find(name, elf::gnu_hash(name), version, scope);
	if (out.symbol != nullptr) {
		return true;
	}
	out.module = nullptr;
	if (s.bind() == elf::kStbWeak) {
		return true;
	}
	why.begin(kMissingSymbol);
	why << name;
	if (version != nullptr) {
		why << "@" << version->name;
	}
	why << ": no such symbol";
	if (version != nullptr && version->file != nullptr) {
		why << " in " << version->file;
	}
	why << ", needed by " << m.name;
	return false;
}

// ---- Relocation ---------------------------------------------------------------------------------

bool Linker::relocate_table(Module& m, const elf::Rela* table, uint64_t count, const List& scope,
                            bool ifuncs, Message& why)
{
	uint32_t last = ~uint32_t{0}; // a symbol's relocations often follow each other
	Definition d;
	for (uint64_t i = 0; i < count; i++) {
		const elf::Rela& r = table[i];
		const uint32_t type = r.type();
		auto* const word = reinterpret_cast<uint64_t*>(m.address + r.offset);
		const auto addend = static_cast<uint64_t>(r.addend);
		if (type == elf::kRRelative || type == 0) {
			if (!ifuncs && type != 0) {
				*word = m.address + addend;
			}
			continue;
		}
		if (type == elf::kRIRelative) {
			if (ifuncs) {
				*word = sys::resolve(m.address + addend);
			}
			m.has_ifunc = true;
			continue;
		}
		if (r.symbol() != last) {
			if (!define(m, r.symbol(), scope, d, why)) {
				return false;
			}
			last = r.symbol();
		}
		const uint64_t value = d.symbol != nullptr ? d.symbol->value : 0;
		const bool ifunc = d.symbol != nullptr && d.symbol->type() == elf::kSttGnuIfunc;
		if (ifunc) {
			m.has_ifunc = true;
		}
		if (ifunc != ifuncs) {
			continue;
		}
		switch (type) {
		case elf::kR64:
		case elf::kRJumpSlot: {
			const uint64_t base =
			    d.symbol == nullptr || d.symbol->shndx == elf::kShnAbs ? 0 : d.module->address;
			const uint64_t address = ifunc ? sys::resolve(base + value) : base + value;
			*word = address + (type == elf::kR64 ? addend : 0);
			break;
		}
		case elf::kRTlsDtpMod64:
			*word = d.module != nullptr ? d.module->tls_id : 0;
			break;
		case elf::kRTlsDtpRel64:
			*word = value + addend - KAOS_TLS_DTV_OFFSET;
			break;
		case elf::kRTlsTpRel64: {
			if (d.module == nullptr) {
				*word = 0;
				break;
			}
			auto& owner = const_cast<Module&>(*d.module);
			if (!owner.tls_static && !make_tls_static(owner, why)) {
				return false;
			}
			*word = owner.tls_offset + value + addend;
			break;
		}
		default:
			why.begin(kNotAnExecutable);
			why << m.name << ": a relocation of an unknown type";
			return false;
		}
	}
	return true;
}

bool Linker::relocate(Module& m, const List& scope, Message& why)
{
	auto* where = reinterpret_cast<uint64_t*>(m.address); // lib/elf wants an address before bits
	for (uint64_t i = 0; i < m.tables.relr_count; i++) {
		const uint64_t entry = m.tables.relr[i];
		if ((entry & 1) == 0) {
			where = reinterpret_cast<uint64_t*>(m.address + entry);
			*where++ += m.address;
			continue;
		}
		for (uint32_t bit = 0; bit < 63; bit++) {
			if ((entry >> (bit + 1) & 1) != 0) {
				where[bit] += m.address;
			}
		}
		where += 63;
	}
	return relocate_table(m, m.tables.rela, m.tables.rela_count, scope, false, why) &&
	       relocate_table(m, m.tables.plt, m.tables.plt_count, scope, false, why);
}

// Resolvers are code of the images: they run when every word of every image is right (§4.5).
bool Linker::relocate_all(const List& order, const List& scope, Message& why)
{
#ifndef KAOS_RLD_FLAW_IFUNC_EARLY
	for (uint32_t i = 0; i < order.count; i++) {
		if (!relocate(*order.items[i], scope, why)) {
			return false;
		}
	}
	for (uint32_t i = 0; i < order.count; i++) {
		refresh_tls(*order.items[i]);
	}
#endif
	for (uint32_t i = 0; i < order.count; i++) {
		Module& m = *order.items[i];
#ifdef KAOS_RLD_FLAW_IFUNC_EARLY
		m.has_ifunc = true;
#endif
		if (m.has_ifunc &&
		    (!relocate_table(m, m.tables.rela, m.tables.rela_count, scope, true, why) ||
		     !relocate_table(m, m.tables.plt, m.tables.plt_count, scope, true, why))) {
			return false;
		}
#ifdef KAOS_RLD_FLAW_IFUNC_EARLY
		if (!relocate(m, scope, why)) {
			return false;
		}
#endif
	}
	for (uint32_t i = 0; i < order.count; i++) {
		const Module& m = *order.items[i];
		const elf::Range& r = m.headers.relro;
		// A page that has other data as well stays writable.
		const uint64_t from = r.vaddr & ~(sys::kPage - 1),
		               to = (r.vaddr + r.size) & ~(sys::kPage - 1);
		if (r.size != 0 && to > from &&
		    !sys::make_read_only(reinterpret_cast<char*>(m.address + from),
		                         (to - from) / sys::kPage)) {
			why.begin(kNoMemory);
			why << m.name << ": its constants cannot be protected";
			return false;
		}
	}
	return true;
}

// ---- The start ----------------------------------------------------------------------------------

Module* Linker::add_self(char* base, const char* name, Message& why)
{
	self_ = adopt(base, 0, 0, name, why);
	if (self_ != nullptr) {
		self_->pages = self_->headers.end() / sys::kPage;
		self_->permanent = self_->initialized = true;
	}
	return self_;
}

bool Linker::start(char* base, uint64_t pages, uint64_t image_id, const char* path, Message& why)
{
	program_ = adopt(base, pages, image_id, path, why);
	if (program_ == nullptr) {
		return false;
	}
	program_->permanent = true;
	link(program_);
	if (!load_needs(program_, why)) {
		return false;
	}
	for (Module* m = head_; m != nullptr; m = m->next) {
		m->permanent = true;
	}
	tls_size_ = tls_end_ + kSurplus;
	return set_global(why);
}

bool Linker::finish_start(Message& why)
{
	started_ = true;
	List order;
	if (!dependency_order(&program_, 1, order)) {
		why.begin(kNoMemory);
		why << "not enough memory";
		return false;
	}
	const bool ok = relocate_all(order, {}, why);
	drop(order);
	return ok;
}

// ---- dlopen and dlclose -------------------------------------------------------------------------

Module* Linker::open(const char* path, int mode, Message& why)
{
	sys::lock(sys::Lock::Init);
	sys::lock(sys::Lock::Table);
	Module* const m = open_locked(path, mode, why);
	List order;
	if (m != nullptr && !dependency_order(&m, 1, order)) {
		order = {}; // it is open, and what it needs is not initialised: say so
	}
	sys::unlock(sys::Lock::Table);
	initialize(order);
	sys::lock(sys::Lock::Table);
	drop(order);
	sys::unlock(sys::Lock::Table);
	sys::unlock(sys::Lock::Init);
	return m;
}

// Everything from `first_new` on came with `root`.
bool Linker::add_tree(Module* root, Module* first_new, Message& why)
{
	if (!load_needs(first_new, why)) {
		return false;
	}
	for (Module* m = first_new; m != nullptr; m = m->next) {
		m->open_root = root;
	}
	List scope, order;
	bool ok = breadth_first(root, scope) && dependency_order(&root, 1, order);
	if (!ok) {
		why.begin(kNoMemory);
		why << root->name << ": not enough memory";
	} else {
		// The others have been relocated.
		const uint32_t all = order.count;
		clear_marks();
		for (Module* m = first_new; m != nullptr; m = m->next) {
			m->visited = true;
		}
		order.count = 0;
		for (uint32_t i = 0; i < all; i++) {
			if (order.items[i]->visited) {
				order.items[order.count++] = order.items[i];
			}
		}
		ok = relocate_all(order, scope, why);
		order.count = all;
	}
	drop(order);
	drop(scope);
	return ok;
}

// Others may come to use it without a word: it stays.
bool Linker::make_global(Module* root, Message& why)
{
	List tree;
	if (!breadth_first(root, tree)) {
		why.begin(kNoMemory);
		why << root->name << ": not enough memory";
		return false;
	}
	for (uint32_t i = 0; i < tree.count; i++) {
		tree.items[i]->open_root = nullptr;
		tree.items[i]->permanent = true;
	}
	drop(tree);
	return set_global(why);
}

Module* Linker::open_locked(const char* path, int mode, Message& why)
{
	if (path == nullptr) {
		return program_;
	}
	Module* root = loaded(path);
	// One without a soname is known by its path alone.
	for (uint32_t i = 0; i < dirs_ && root == nullptr && !has_slash(path); i++) {
		root = loaded_in(dir_[i], path);
	}
	if (root == nullptr && (mode & RTLD_NOLOAD) != 0) {
		why.begin(kMissingLibrary);
		why << path << ": not loaded";
		return nullptr;
	}
	if (root == nullptr) {
		Module* const before = tail_;
		sys::debug_break();
		root = load(path, nullptr, why);
		// `path` may be another name of an image that is here already.
		if (root != nullptr && before->next != nullptr && !add_tree(root, before->next, why)) {
			while (tail_ != before) {
				Module* const m = tail_;
				unlink(m);
				discard(m);
			}
			root = nullptr;
		}
		sys::debug_break();
		if (root == nullptr) {
			return nullptr;
		}
	}
	root->permanent = root->permanent || (mode & RTLD_NODELETE) != 0;
	if ((mode & RTLD_GLOBAL) != 0 && root->open_root != nullptr && !make_global(root, why)) {
		return nullptr;
	}
	root->opens++;
	return root;
}

bool Linker::close(Module* m, Message& why)
{
	sys::lock(sys::Lock::Init);
	sys::lock(sys::Lock::Table);
	Module* known = head_;
	while (known != nullptr && known != m) {
		known = known->next;
	}
	const bool ok = known != nullptr ? known->opens != 0 || known == program_ : m == self_;
	if (!ok) {
		why.begin(kMissingLibrary);
		why << "dlclose: not an open library";
	} else if (known != nullptr && known->opens != 0) {
		known->opens--;
		sweep();
	}
	sys::unlock(sys::Lock::Table);
	sys::unlock(sys::Lock::Init);
	return ok;
}

void Linker::mark_kept()
{
	clear_marks();
	uint32_t count = 0;
	for (Module* m = head_; m != nullptr; m = m->next) {
		count++;
	}
	List kept;
	kept.items = heap_.make<Module*>(count);
	for (Module* m = head_; m != nullptr; m = m->next) {
		if (kept.items == nullptr) {
			m->visited = true; // no memory to find out: everything stays
		} else if (m->permanent || m->opens != 0 || m->holds != 0) {
			visit(m, kept);
		}
	}
	kept.count = count;
	drop(kept);
}

void Linker::hold(uint64_t address, int change)
{
	if (Module* const m = containing(address); m != nullptr) {
		m->holds += change;
	}
}

// Ends every image that nothing keeps. Called with both locks; its finalisers run without the
// second, and may open, close and hold again.
void Linker::sweep()
{
	mark_kept();
	for (Module* m = finished_last_; m != nullptr;) {
		if (m->visited) {
			m = m->finish_before;
			continue;
		}
		finish(m);
		mark_kept(); // what the finalisers left
		m = finished_last_;
	}
	mark_kept();
	bool told = false;
	for (Module* m = head_; m != nullptr;) {
		Module* const next = m->next;
		if (!m->visited && !m->initialized) {
			if (!told) {
				sys::debug_break();
				told = true;
			}
			unlink(m);
			discard(m);
		}
		m = next;
	}
	if (told) {
		sys::debug_break();
	}
}

void* Linker::symbol(void* handle, const char* name, uint64_t caller, Message& why)
{
	Module* const from = containing(caller);
	const uint32_t hash = elf::gnu_hash(name);
	Definition d;
	if (handle == RTLD_DEFAULT || handle == program_) {
		List scope;
		if (handle == RTLD_DEFAULT && from != nullptr && from->open_root != nullptr) {
			(void)breadth_first(from->open_root, scope);
		}
		d = find(name, hash, nullptr, scope);
		drop(scope);
	} else if (handle == RTLD_NEXT || handle == RTLD_SELF) {
		for (const Module* m = from == nullptr       ? nullptr
		                       : handle == RTLD_SELF ? from
		                                             : from->next;
		     m != nullptr && d.symbol == nullptr; m = m->next) {
			d = {.module = m, .symbol = elf::lookup(m->view(), m->tables, name, hash, nullptr)};
		}
		if (d.symbol == nullptr) {
			d = {.module = self_,
			     .symbol = elf::lookup(self_->view(), self_->tables, name, hash, nullptr)};
		}
	} else {
		Module* m = head_;
		while (m != nullptr && m != handle) {
			m = m->next;
		}
		if (m == nullptr) {
			why.begin(kMissingLibrary);
			why << "dlsym: not an open library";
			return nullptr;
		}
		List tree;
		if (breadth_first(m, tree)) {
			for (uint32_t i = 0; i < tree.count && d.symbol == nullptr; i++) {
				d = {.module = tree.items[i],
				     .symbol = elf::lookup(tree.items[i]->view(), tree.items[i]->tables, name, hash,
				                           nullptr)};
			}
			drop(tree);
		}
	}
	if (d.symbol == nullptr) {
		why.begin(kMissingSymbol);
		why << name << ": no such symbol";
		return nullptr;
	}
	if (d.symbol->type() == elf::kSttTls) {
		return tls_address(
		    {.module = d.module->tls_id, .offset = d.symbol->value - KAOS_TLS_DTV_OFFSET});
	}
	const uint64_t base = d.symbol->shndx == elf::kShnAbs ? 0 : d.module->address;
	const uint64_t at = base + d.symbol->value;
	return reinterpret_cast<void*>(d.symbol->type() == elf::kSttGnuIfunc ? sys::resolve(at) : at);
}

bool Linker::nearest(uint64_t address, const char*& name, uint64_t& value)
{
	const Module* const m = containing(address);
	const elf::Sym* best = nullptr;
	for (uint32_t i = 1; m != nullptr && i < m->tables.symbol_count; i++) {
		const elf::Sym& s = m->tables.symbols[i];
		if (s.defined() && s.type() != elf::kSttTls && s.shndx != elf::kShnAbs &&
		    m->address + s.value <= address && (best == nullptr || s.value > best->value)) {
			best = &s;
		}
	}
	if (best == nullptr) {
		return false;
	}
	name = m->tables.strings + best->name;
	value = m->address + best->value;
	return true;
}

// ---- Thread-local storage (§4.7) ----------------------------------------------------------------

namespace {

// The next offset from tp that is `vaddr` modulo `align`, as the linker assumed.
uint64_t tls_place(uint64_t from, uint64_t vaddr, uint64_t align)
{
#ifndef KAOS_RLD_FLAW_TLS_PLAIN_ALIGN
	return from + ((vaddr - from) & (align - 1));
#else
	return align_up(from, align) + (vaddr & 0);
#endif
}

constexpr uint64_t kBelow = uint64_t{KAOS_TCB_SIZE} + KAOS_TCB_PRIVATE_SIZE + sizeof(Area);

kaos_tcb* tcb_of(void* tp)
{
	return reinterpret_cast<kaos_tcb*>(static_cast<char*>(tp) - KAOS_TCB_SIZE);
}

uint64_t dtv_size(uint64_t count)
{
	return sizeof(kaos_dtv) + (count + 1) * sizeof(void*);
}

void* dtv_block(const kaos_dtv& v, uint64_t id)
{
	return __atomic_load_n(&v.block[id], __ATOMIC_RELAXED);
}

void set_dtv_block(kaos_dtv& v, uint64_t id, void* block)
{
	__atomic_store_n(&v.block[id], block, __ATOMIC_RELAXED);
}

kaos_dtv* dtv_of(const kaos_tcb& t)
{
	return __atomic_load_n(&t.dtv, __ATOMIC_RELAXED);
}

void fill_block(char* block, const Module& m)
{
	__builtin_memcpy(block, reinterpret_cast<const void*>(m.address + m.headers.tls.vaddr),
	                 m.headers.tls.size);
	__builtin_memset(block + m.headers.tls.size, 0, m.headers.tls_memsz - m.headers.tls.size);
}

} // namespace

Area* Linker::area_of(void* tp)
{
	return reinterpret_cast<Area*>(static_cast<char*>(tp) - kBelow);
}

// A number for a module with TLS; at the start, a place for its block in every thread's.
bool Linker::number_tls(Module& m, Message& why)
{
	if (!m.headers.has_tls || m.headers.tls_memsz == 0) {
		return true;
	}
	uint32_t id = 1;
	while (id <= tls_last_ && tls_[id] != nullptr) {
		id++;
	}
	if (id >= tls_capacity_) {
		const uint32_t more = tls_capacity_ == 0 ? 16 : tls_capacity_ * 2;
		auto* const table = heap_.make<Module*>(more);
		if (table == nullptr) {
			why.begin(kNoMemory);
			why << m.name << ": not enough memory";
			return false;
		}
		if (tls_ != nullptr) {
			__builtin_memcpy(table, tls_, tls_capacity_ * sizeof(Module*));
			heap_.free(tls_, tls_capacity_ * sizeof(Module*), alignof(Module*));
		}
		tls_ = table;
		tls_capacity_ = more;
	}
	tls_[id] = &m;
	tls_last_ = id > tls_last_ ? id : tls_last_;
	m.tls_id = id;
	if (!started_) {
		m.tls_offset = tls_place(tls_end_, m.headers.tls.vaddr, m.headers.tls_align);
		tls_end_ = m.tls_offset + m.headers.tls_memsz;
		tls_align_ = m.headers.tls_align > tls_align_ ? m.headers.tls_align : tls_align_;
		m.tls_static = true;
	} else if (m.tables.static_tls) {
		return make_tls_static(m, why);
	}
	return true;
}

// After the start: a place in the surplus of every thread.
bool Linker::make_tls_static(Module& m, Message& why)
{
	const uint64_t at = tls_place(tls_end_, m.headers.tls.vaddr, m.headers.tls_align);
	bool made = m.headers.tls_align <= tls_align_ && at + m.headers.tls_memsz <= tls_size_;
	for (const Area* a = areas_; a != nullptr && made; a = a->next) {
		// A thread that made its own block has it in use somewhere else.
		const char* const tp = reinterpret_cast<const char*>(a) + kBelow;
		const kaos_dtv* const v = dtv_of(*tcb_of(const_cast<char*>(tp)));
		made = m.tls_id > v->count || dtv_block(*v, m.tls_id) == nullptr;
	}
	if (!made) {
		why.begin(kNoMemory);
		why << m.name
		    << ": no room for its thread-local variables: they must be in place in every thread, "
		       "which was made with too few bytes to spare";
		return false;
	}
	m.tls_offset = at;
	m.tls_static = true;
	tls_end_ = at + m.headers.tls_memsz;
	for (Area* a = areas_; a != nullptr; a = a->next) {
		char* const tp = reinterpret_cast<char*>(a) + kBelow;
		fill_block(tp + at, m);
		if (kaos_dtv* const v = dtv_of(*tcb_of(tp)); m.tls_id <= v->count) {
			set_dtv_block(*v, m.tls_id, tp + at + KAOS_TLS_DTV_OFFSET);
		}
	}
	return true;
}

// The blocks made before the image was relocated hold its addresses as they were in the file.
void Linker::refresh_tls(const Module& m)
{
	for (Area* a = areas_; a != nullptr && m.tls_static; a = a->next) {
		fill_block(reinterpret_cast<char*>(a) + kBelow + m.tls_offset, m);
	}
}

void Linker::drop_tls(Module& m)
{
	if (m.tls_id == 0) {
		return;
	}
	for (Area* a = areas_; a != nullptr; a = a->next) {
		kaos_dtv* const v = dtv_of(*tcb_of(reinterpret_cast<char*>(a) + kBelow));
		if (m.tls_id > v->count) {
			continue;
		}
		if (void* const block = dtv_block(*v, m.tls_id); block != nullptr && !m.tls_static) {
			heap_.free(static_cast<char*>(block) - KAOS_TLS_DTV_OFFSET, m.headers.tls_memsz,
			           m.headers.tls_align);
		}
#ifndef KAOS_RLD_FLAW_STALE_BLOCK
		set_dtv_block(*v, m.tls_id, nullptr);
#endif
	}
	if (m.tls_static && m.tls_offset + m.headers.tls_memsz == tls_end_ && started_) {
		tls_end_ = m.tls_offset;
	}
	tls_[m.tls_id] = nullptr;
	m.tls_id = 0;
}

bool Linker::create_area(KaosTlsArea& out)
{
	const uint64_t below = align_up(kBelow, tls_align_), size = below + tls_size_;
	const uint64_t count = tls_capacity_ != 0 ? tls_capacity_ - 1 : 0;
	auto* const memory = static_cast<char*>(heap_.allocate(size, tls_align_));
	auto* const v = static_cast<kaos_dtv*>(heap_.allocate(dtv_size(count), alignof(kaos_dtv)));
	if (memory == nullptr || v == nullptr) {
		heap_.free(memory, size, tls_align_);
		heap_.free(v, dtv_size(count), alignof(kaos_dtv));
		return false;
	}
	char* const tp = memory + below;
	v->generation = adds_;
	v->count = count;
	for (uint32_t id = 1; id <= tls_last_; id++) {
		if (const Module* const m = tls_[id]; m != nullptr && m->tls_static) {
			fill_block(tp + m->tls_offset, *m);
			v->block[id] = tp + m->tls_offset + KAOS_TLS_DTV_OFFSET;
		}
	}
	kaos_tcb* const t = tcb_of(tp);
	t->support = sys::support();
	t->dtv = v;
	t->stack_guard = sys::stack_guard();
	t->debug = sys::debugger_list();
	t->self = tp;
	Area* const a = area_of(tp);
	a->memory = memory;
	a->size = size;
	a->align = tls_align_;
	a->next = areas_;
	if (areas_ != nullptr) {
		areas_->previous = a;
	}
	areas_ = a;
	out = {.tp = tp, .memory = memory, .size = size};
	return true;
}

void Linker::destroy_area(KaosTlsArea& area)
{
	Area* const a = area_of(area.tp);
	kaos_dtv* const v = dtv_of(*tcb_of(area.tp));
	for (uint32_t id = 1; id <= tls_last_ && id <= v->count; id++) {
		if (const Module* const m = tls_[id];
		    m != nullptr && !m->tls_static && v->block[id] != nullptr) {
			heap_.free(static_cast<char*>(v->block[id]) - KAOS_TLS_DTV_OFFSET, m->headers.tls_memsz,
			           m->headers.tls_align);
		}
	}
	heap_.free(v, dtv_size(v->count), alignof(kaos_dtv));
	(a->previous != nullptr ? a->previous->next : areas_) = a->next;
	if (a->next != nullptr) {
		a->next->previous = a->previous;
	}
	heap_.free(a->error, Message::kMax, 1);
	heap_.free(a->memory, a->size, a->align);
	area = {};
}

kaos_dtv* Linker::grow_dtv(kaos_tcb& tcb, uint64_t id)
{
	kaos_dtv* const old = dtv_of(tcb);
	if (id <= old->count) {
		return old;
	}
	const uint64_t count = tls_capacity_ - 1;
	auto* const v = static_cast<kaos_dtv*>(heap_.allocate(dtv_size(count), alignof(kaos_dtv)));
	if (v == nullptr) {
		return nullptr;
	}
	v->generation = adds_;
	v->count = count;
	for (uint64_t i = 1; i <= old->count; i++) {
		v->block[i] = old->block[i];
	}
	__atomic_store_n(&tcb.dtv, v, __ATOMIC_RELAXED);
	heap_.free(old, dtv_size(old->count), alignof(kaos_dtv));
	return v;
}

// The slow half of __tls_get_addr, under the Table lock. Null: no memory.
void* Linker::tls_address(const TlsIndex& index)
{
	void* const tp = sys::thread_pointer();
	kaos_dtv* const v = grow_dtv(*tcb_of(tp), index.module);
	if (v == nullptr || index.module == 0 || index.module > tls_last_ ||
	    tls_[index.module] == nullptr) {
		return nullptr;
	}
	void* block = dtv_block(*v, index.module);
	if (block == nullptr) {
		const Module& m = *tls_[index.module];
		char* made = static_cast<char*>(tp) + m.tls_offset;
		if (!m.tls_static) {
			made = static_cast<char*>(heap_.allocate(m.headers.tls_memsz, m.headers.tls_align));
			if (made == nullptr) {
				return nullptr;
			}
			fill_block(made, m);
		}
		block = made + KAOS_TLS_DTV_OFFSET;
		set_dtv_block(*v, index.module, block);
	}
	// The offset is less than nothing for the first 2 KiB, so this is a sum of numbers.
	return reinterpret_cast<void*>(reinterpret_cast<uint64_t>(block) + index.offset);
}

void* Linker::tls_block(const Module& m, void* tp) const
{
	if (m.tls_id == 0) {
		return nullptr;
	}
	const kaos_dtv* const v = dtv_of(*tcb_of(tp));
	void* const block = m.tls_id <= v->count ? dtv_block(*v, m.tls_id) : nullptr;
	return block != nullptr ? static_cast<char*>(block) - KAOS_TLS_DTV_OFFSET : nullptr;
}

// ---- Initialisers and finalisers ----------------------------------------------------------------

namespace {

void call_array(const Module& m, const elf::Range& r)
{
	const auto* const f = reinterpret_cast<const uint64_t*>(m.address + r.vaddr);
	for (uint64_t i = 0; i < r.size / 8; i++) {
		if (f[i] != 0 && f[i] != ~uint64_t{0}) {
			sys::call(f[i]);
		}
	}
}

} // namespace

// With the Init lock; the Table lock is not held while an initialiser runs.
void Linker::initialize(const List& order)
{
	for (uint32_t i = 0; i < order.count; i++) {
		Module* const m = order.items[i];
		if (m->initialized) {
			continue;
		}
		m->initialized = true; // an initialiser may open it again
		call_array(*m, m->tables.init);
		sys::lock(sys::Lock::Table);
		m->finish_before = finished_last_;
		finished_last_ = m;
		sys::unlock(sys::Lock::Table);
	}
}

// With both locks; runs `m`'s finalisers without the second.
void Linker::finish(Module* m)
{
	Module** at = &finished_last_;
	while (*at != nullptr && *at != m) {
		at = &(*at)->finish_before;
	}
	if (*at == nullptr) {
		return;
	}
	*at = m->finish_before;
	m->finish_before = nullptr;
	sys::unlock(sys::Lock::Table);
	const auto* const f = reinterpret_cast<const uint64_t*>(m->address + m->tables.fini.vaddr);
	for (uint64_t i = m->tables.fini.size / 8; i-- > 0;) {
		if (f[i] != 0 && f[i] != ~uint64_t{0}) {
			sys::call(f[i]);
		}
	}
	sys::lock(sys::Lock::Table);
	m->initialized = false;
}

void Linker::run_program_init()
{
	sys::lock(sys::Lock::Init);
	sys::lock(sys::Lock::Table);
	List order;
	const bool ok = dependency_order(&program_, 1, order);
	sys::unlock(sys::Lock::Table);
	if (ok) {
		call_array(*program_, program_->tables.preinit);
		initialize(order);
	}
	sys::lock(sys::Lock::Table);
	drop(order);
	sys::unlock(sys::Lock::Table);
	sys::unlock(sys::Lock::Init);
}

void Linker::run_all_fini()
{
	sys::lock(sys::Lock::Init);
	sys::lock(sys::Lock::Table);
	while (finished_last_ != nullptr) {
		finish(finished_last_);
	}
	sys::unlock(sys::Lock::Table);
	sys::unlock(sys::Lock::Init);
}

} // namespace kaos::rld
