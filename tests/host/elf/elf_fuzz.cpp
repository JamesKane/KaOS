// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// elf.fuzz (LLD-10.5 §8): lib/elf on arbitrary bytes, under libFuzzer with ASan and UBSan. What
// it accepts is then read as runtime_loader reads it. The control build
// (KAOS_ELF_FLAW_NO_SYMTAB_BOUND) does not bound DT_SYMTAB and must fault.
#include <cstring>
#include <kaos/elf/elf.hpp>
#include <memory>

using namespace kaos::elf;

namespace {

volatile u64 g_sum; // so that no read is left out as unused

void take(Bytes b)
{
	for (const std::byte x : b) {
		g_sum = g_sum + u64(x);
	}
}

void use(const View& v, const Dynamic& d)
{
	for (u32 i = 0; d.needed(i) != nullptr; i++) {
		g_sum = g_sum + gnu_hash(d.needed(i));
	}
	const u32 count = d.symbol_count < 64 ? d.symbol_count : 64;
	for (u32 i = 1; i < count; i++) {
		const char* name = d.string(d.symbols[i].name);
		g_sum = g_sum + (lookup(v, d, name, gnu_hash(name), nullptr) != nullptr);
		if (d.versions != nullptr) {
			if (const auto version = version_of(v, d, d.versions[i] & kVerIndex); version) {
				g_sum = g_sum + (lookup(v, d, name, gnu_hash(name), &*version) != nullptr);
			}
		}
	}
	for (const Range& r : {d.preinit, d.init, d.fini}) {
		if (r.size != 0) {
			take({v.at(r.vaddr, r.size), r.size});
		}
	}
	g_sum = g_sum + (check_relocations(v, d) == Error::Ok);
}

// The resources, as the loader looks for them.
void sections(Bytes file)
{
	Part table, names, found;
	if (section_table(file, file.size(), table) != Error::Ok || table.size == 0) {
		return;
	}
	const Bytes all = file.subspan(table.offset, table.size);
	if (section_names(file, all, file.size(), names) == Error::Ok &&
	    find_section(all, file.subspan(names.offset, names.size), ".kaos.rsrc", file.size(),
	                 found) == Error::Ok) {
		take(file.subspan(found.offset, found.size));
	}
}

} // namespace

extern "C" std::size_t LLVMFuzzerMutate(std::uint8_t* data, std::size_t size, std::size_t max_size);

// Half the time, one value of the dynamic table becomes another address in the image: random bytes
// hardly ever make a table that is inside the file and too short.
extern "C" std::size_t LLVMFuzzerCustomMutator(std::uint8_t* data, std::size_t size,
                                               std::size_t max_size, unsigned int seed)
{
	const u32 where = seed >> 1 & 63, what = seed >> 7;
	Ehdr h{};
	if ((seed & 1) == 0 || size < sizeof h) {
		return LLVMFuzzerMutate(data, size, max_size);
	}
	std::memcpy(&h, data, sizeof h);
	u64 end = 0; // of the segments before this header
	for (u64 i = 0; i < h.phnum && h.phoff < size && (i + 1) * sizeof(Phdr) <= size - h.phoff;
	     i++) {
		Phdr p{};
		std::memcpy(&p, data + h.phoff + i * sizeof p, sizeof p);
		end = p.type == kPtLoad ? p.vaddr + p.filesz : end;
		const u64 at = p.offset + where * sizeof(Dyn) + 8;
		if (p.type == kPtDynamic && p.offset < size && where * sizeof(Dyn) < p.filesz &&
		    at + 8 <= size) {
			// Data lies past its place in the file. Tables just short of the end are the test.
			const u64 any = what % (size + 2 * kPage);
			const u64 value = (seed >> 31) != 0 ? end - what % 256 : any;
			std::memcpy(data + at, &value, sizeof value);
		}
	}
	return size;
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	// An exactly-sized heap copy, so any read past the input is an ASan report.
	const std::unique_ptr<std::byte[]> copy(new std::byte[size != 0 ? size : 1]);
	std::memcpy(copy.get(), data, size);
	const Bytes in(copy.get(), size);
	Headers h;
	if (read_headers(in, size, {.abi_version = 0x10000, .isa_have = 7}, h) != Error::Ok) {
		return 0;
	}
	sections(in);
	for (u32 i = 0; i < h.count; i++) {
		take(in.subspan(h.segments[i].offset, h.segments[i].filesz));
	}
	const View v = View::of_file(h, in);
	Dynamic d;
	if (read_dynamic(v, d) == Error::Ok) {
		use(v, d);
	}
	return 0;
}
