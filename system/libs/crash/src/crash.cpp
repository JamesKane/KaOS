// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/abi/version.h>
#include <kaos/crash/crash.hpp>
#include <kaos/service/time.hpp>
#include <kaos/tcb.h>

namespace kaos::crash {

namespace {

constexpr uint32_t kRa = 1, kSp = 2, kFp = 8, kA0 = 10, kA1 = 11, kA7 = 17;
constexpr uint32_t kNameMax = 255;
constexpr uint32_t kPhdrsMax = 16;
constexpr uint64_t kImageMax = uint64_t{1} << 32;

// Characters from any address, until a NUL if `string`. How many there are.
uint32_t read_bytes(const Reader& read, uint64_t at, char* out, uint32_t most, bool string)
{
	uint64_t have = 0, word = 0;
	bool any = false;
	for (uint32_t n = 0; n < most; n++) {
		const uint64_t a = at + n;
		if (!any || a - have >= 8) {
			have = a & ~uint64_t{7};
			if (!read(have, &word, 1)) {
				return n;
			}
			any = true;
		}
		out[n] = static_cast<char>(word >> (8 * (a - have)));
		if (string && out[n] == 0) {
			return n;
		}
	}
	return most;
}

struct Name {
	Name(const Reader& read, uint64_t at)
	{
		size = at != 0 ? read_bytes(read, at, text, kNameMax, true) : 0;
	}
	kstd::StrView leaf() const
	{
		uint32_t from = size;
		while (from != 0 && text[from - 1] != '/') {
			from--;
		}
		return {text + from, size - from};
	}
	char text[kNameMax]{};
	uint32_t size = 0;
};

void hex_address(Text& out, uint64_t a)
{
	out << "0x";
	out.hex(a);
}

// ` name+0x12`, if the address is in an image.
void place(Text& out, const Reader& read, const Images& images, uint64_t a)
{
	hex_address(out, a);
	if (const Image* const i = images.of(a); i != nullptr) {
		const Name name(read, i->name);
		out << " ";
		out.escaped(name.leaf());
		out << "+0x";
		uint32_t digits = 1;
		while (digits < 16 && (a - i->base) >> (4 * digits) != 0) {
			digits++;
		}
		out.hex(a - i->base, digits);
	}
	out << "\n";
}

// From the image's own headers, which lie at its start (lib/elf's rules).
bool read_image(const Reader& read, uint64_t base, Image& out)
{
	uint64_t h[8];
	if (base % KAOS_PAGE_SIZE != 0 || !read(base, h, 8) ||
	    static_cast<uint32_t>(h[0]) != 0x464C457F) {
		return false;
	}
	const uint64_t table = h[4];
	const auto count = static_cast<uint16_t>(h[7]); // e_phnum, at 56
	if (table % 8 != 0 || table >= KAOS_PAGE_SIZE || count > kPhdrsMax) {
		return false;
	}
	out.base = base;
	for (uint32_t i = 0; i < count; i++) {
		uint64_t p[7]; // type and flags, offset, vaddr, paddr, filesz, memsz, align
		if (!read(base + table + i * sizeof p, p, 7)) {
			return false;
		}
		const auto type = static_cast<uint32_t>(p[0]);
		if (p[2] >= kImageMax || p[5] >= kImageMax) {
			return false;
		}
		const uint64_t from = base + p[2], to = from + p[5];
		if (type == 1) { // PT_LOAD
			out.end = to > out.end ? to : out.end;
			if ((p[0] >> 32 & 1) != 0) { // PF_X
				out.text = out.text == 0 || from < out.text ? from : out.text;
				out.text_end = to > out.text_end ? to : out.text_end;
			}
		} else if (type == 4) { // PT_NOTE
			out.notes = from;
			out.notes_size = p[5];
		}
	}
	return out.end != 0;
}

// Does a call end at `a`?
bool behind_call(const Reader& read, uint64_t a)
{
	char c[4];
	if (a % 2 != 0 || a < 4 || read_bytes(read, a - 4, c, 4, false) != 4) {
		return false;
	}
	uint32_t code = 0;
	__builtin_memcpy(&code, c, sizeof code);
	const uint32_t short_code = code >> 16;
	const bool jal = (code & 0xFFF) == 0x0EF;    // jal ra
	const bool jalr = (code & 0x7FFF) == 0x00E7; // jalr ra
	const bool c_jalr = (short_code & 0xF07F) == 0x9002 && (short_code & 0xF80) != 0;
	return jal || jalr || c_jalr;
}

struct Frame {
	uint64_t next = 0, ra = 0;
};

// The frame that `f` points behind, if it can be one (§4.3).
bool read_frame(const Reader& read, uint64_t f, uint64_t sp, uint64_t last, Frame& out)
{
	uint64_t w[2];
	if (f % 16 != 0 || f <= sp || f - sp >= kStackSpan || !read(f - 16, w, 2)) {
		return false;
	}
#ifndef KAOS_CRASH_FLAW_NO_GROWTH
	if (f <= last) {
		return false;
	}
#endif
	(void)last;
	out = {.next = w[0], .ra = w[1]};
	return out.ra != 0; // 0: where a thread began
}

const char* const kKinds[] = {"UNMAPPED",   "PERMISSION", "BUS",      "ILLEGAL",
                              "BREAKPOINT", "MISALIGNED", "EXTENSION"};

} // namespace

void Images::add(const Image& image)
{
	if (count_ < kImagesMax) {
		images_[count_++] = image;
	}
}

const Image* Images::of(uint64_t address) const
{
	for (uint32_t i = 0; i < count_; i++) {
		if (address >= images_[i].base && address < images_[i].end) {
			return &images_[i];
		}
	}
	return nullptr;
}

bool Images::in_text(uint64_t address) const
{
	const Image* const i = of(address);
	return i != nullptr && address >= i->text && address < i->text_end;
}

void Images::find(const Reader& read, uint64_t tp)
{
	count_ = 0;
	uint64_t tcb[KAOS_TCB_SIZE / 8];
	if (tp < KAOS_TCB_SIZE || !read(tp - KAOS_TCB_SIZE, tcb, KAOS_TCB_SIZE / 8) ||
	    tcb[KAOS_TCB_SIZE / 8 - 1] != tp) {
		return;
	}
	const uint64_t list = tcb[(KAOS_TCB_SIZE - 72) / 8];
	uint64_t debug[2]; // r_version, r_map
	if (list == 0 || !read(list, debug, 2) || static_cast<uint32_t>(debug[0]) != 1) {
		return;
	}
	uint64_t at = debug[1];
#ifndef KAOS_CRASH_FLAW_NO_LIMIT
	for (uint32_t steps = 0; at != 0 && steps < kImagesMax; steps++) {
#else
	while (at != 0) {
#endif
		uint64_t map[4]; // l_addr, l_name, l_ld, l_next
		if (!read(at, map, 4)) {
			return;
		}
		Image i;
		if (of(map[0]) == nullptr && read_image(read, map[0], i)) {
			i.name = map[1];
			add(i);
		}
		at = map[3];
	}
}

uint32_t signal_of(const uint64_t (&fault)[KAOS_KMSG_FAULT_WORDS], uint64_t a7)
{
	switch (fault[KAOS_FAULT_W_KIND]) {
	case KAOS_FAULT_UNMAPPED:
	case KAOS_FAULT_PERMISSION:
		return KAOS_CRASH_SEGV;
	case KAOS_FAULT_BUS:
		return (fault[KAOS_FAULT_W_FLAGS] & KAOS_FAULT_F_OOM) != 0 ? KAOS_CRASH_KILL
		                                                           : KAOS_CRASH_BUS;
	case KAOS_FAULT_MISALIGNED:
		return KAOS_CRASH_BUS;
	case KAOS_FAULT_BREAKPOINT:
		return a7 == KAOS_ABORT_MAGIC ? KAOS_CRASH_ABRT : KAOS_CRASH_TRAP;
	default:
		return KAOS_CRASH_ILL;
	}
}

const char* signal_name(uint32_t signal)
{
	switch (signal) {
	case KAOS_CRASH_ILL:
		return "ILL";
	case KAOS_CRASH_TRAP:
		return "TRAP";
	case KAOS_CRASH_ABRT:
		return "ABRT";
	case KAOS_CRASH_KILL:
		return "KILL";
	case KAOS_CRASH_BUS:
		return "BUS";
	default:
		return "SEGV";
	}
}

void write_crash(Text& out, const Reader& read, const Crash& c)
{
	const uint64_t kind = c.fault[KAOS_FAULT_W_KIND], flags = c.fault[KAOS_FAULT_W_FLAGS];
	const uint64_t a7 = c.regs != nullptr ? reg(*c.regs, kA7) : 0;
	const uint32_t signal = signal_of(c.fault, a7);
	out << "== crash\nprogram: ";
	out.quoted(c.program) << "\n";
	if (!c.path.empty()) {
		out << "path: ";
		out.quoted(c.path) << "\n";
	}
	out << "team: " << c.team << "\n";
	if (c.utc != 0) {
		out << "time: ";
		service::write_utc(out, c.utc);
		out << "\n";
	}
	out << "uptime: ";
	out.seconds(c.uptime, 6) << "\n";
	out << "signal: " << signal_name(signal) << " " << signal << "\n";
	out << "fault: " << (kind < sizeof kKinds / sizeof kKinds[0] ? kKinds[kind] : "UNKNOWN");
	out << ((flags & KAOS_FAULT_F_FETCH) != 0   ? " fetch"
	        : (flags & KAOS_FAULT_F_WRITE) != 0 ? " write"
	                                            : " read");
	out << " address ";
	hex_address(out, c.fault[KAOS_FAULT_W_ADDRESS]);
	out << " pc ";
	hex_address(out, c.fault[KAOS_FAULT_W_PC]);
	out << "\n";
	if ((flags & KAOS_FAULT_F_OOM) != 0) {
		out << "message: \"out of memory\"\n";
	} else if (kind == KAOS_FAULT_BREAKPOINT && c.regs != nullptr &&
	           (a7 == KAOS_ABORT_MAGIC || a7 == KAOS_DEBUGGER_MAGIC) && reg(*c.regs, kA0) != 0) {
		char text[kNameMax];
		const uint64_t said = reg(*c.regs, kA1);
		const uint32_t n =
		    read_bytes(read, reg(*c.regs, kA0), text,
			           said < kNameMax ? static_cast<uint32_t>(said) : kNameMax, false);
		out << "message: ";
		out.quoted({text, n}) << "\n";
	}
	if (!c.system.empty()) {
		out << "system: " << c.system << "\n";
	}
}

void write_registers(Text& out, const kaos_regs& r, kaos_koid_t thread, kstd::StrView name)
{
	static constexpr char kNames[] = "zero ra  sp  gp  tp  t0  t1  t2  s0  s1  a0  a1  a2  a3  a4  "
	                                 "a5  a6  a7  s2  s3  s4  s5  s6  s7  s8  s9  s10 s11 t3  t4  "
	                                 "t5  t6  ";
	out << "== registers thread " << thread << " ";
	out.quoted(name) << "\npc  ";
	out.hex(r.pc);
	for (uint32_t i = 1; i < 32; i++) {
		out << (i % 4 == 0 ? "\n" : "  ");
		out << kstd::StrView{kNames + 1 + size_t{4} * i, 4};
		out.hex(reg(r, i));
	}
	out << "\n";
}

void write_frames(Text& out, const Reader& read, const Images& images, const kaos_regs& r,
                  uint32_t most, const char* indent)
{
	const uint64_t sp = reg(r, kSp), ra = reg(r, kRa);
	uint64_t f = reg(r, kFp), last = 0;
	Frame frame;
	bool more = read_frame(read, f, sp, last, frame);
	out << indent << "0 ";
	place(out, read, images, r.pc);
	if (images.in_text(ra) && !(more && frame.ra == ra)) {
		out << indent << "ra ";
		place(out, read, images, ra);
	}
	for (uint32_t n = 1; more && n < most && !out.full(); n++) {
		out << indent << n << " ";
		place(out, read, images, frame.ra);
		last = f;
		f = frame.next;
		more = read_frame(read, f, sp, last, frame);
	}
}

void write_returns(Text& out, const Reader& read, const Images& images, const kaos_regs& r,
                   kaos_koid_t thread)
{
	out << "== possible returns thread " << thread << "\n";
	const uint64_t sp = (reg(r, kSp) + 7) & ~uint64_t{7};
	uint64_t w[kReadWords];
	for (uint32_t at = 0; at < kStackBytes; at += sizeof w) {
		if (!read(sp + at, w, kReadWords)) {
			return;
		}
		for (const uint64_t a : w) {
			if (images.in_text(a) && behind_call(read, a)) {
				place(out, read, images, a);
			}
		}
	}
}

void write_code(Text& out, const Reader& read, uint64_t pc)
{
	out << "== code\n";
	const uint64_t from = (pc & ~uint64_t{1}) - 32;
	bool any = false;
	for (uint32_t line = 0; line < 4 && pc >= 32; line++) {
		char c[16];
		const uint32_t n = read_bytes(read, from + uint64_t{16} * line, c, sizeof c, false);
		if (n == 0) {
			continue;
		}
		any = true;
		out.hex(from + uint64_t{16} * line) << ":";
		for (uint32_t i = 0; i < n; i++) {
			out << " ";
			out.hex(static_cast<uint8_t>(c[i]), 2);
		}
		out << "\n";
	}
	if (!any) {
		out << "not mapped\n";
	}
}

void write_stack(Text& out, const Reader& read, const kaos_regs& r, uint32_t bytes,
                 kaos_koid_t thread)
{
	out << "== stack thread " << thread << "\n";
	const uint64_t sp = reg(r, kSp) & ~uint64_t{7};
	uint64_t w[kReadWords];
	for (uint32_t at = 0; at < bytes; at += sizeof w) {
		uint32_t n = kReadWords;
		if (!read(sp + at, w, n)) { // the last page may end in between
			n = static_cast<uint32_t>((KAOS_PAGE_SIZE - (sp + at) % KAOS_PAGE_SIZE) / 8);
			if (n >= kReadWords || !read(sp + at, w, n)) {
				out << (at == 0 ? "not mapped\n" : "");
				return;
			}
		}
		for (uint32_t i = 0; i < n; i++) {
			if (i % 4 == 0) {
				out.hex(sp + at + uint64_t{8} * i) << ":";
			}
			out << " ";
			out.hex(w[i]) << (i % 4 == 3 || i + 1 == n ? "\n" : "");
		}
		if (n != kReadWords) {
			return;
		}
	}
}

void write_images(Text& out, const Reader& read, const Images& images)
{
	out << "== images\n";
	for (uint32_t i = 0; i < images.count() && !out.full(); i++) {
		const Image& m = images.at(i);
		out.hex(m.base) << " ";
		out.hex(m.end) << " ";
		const Name name(read, m.name);
		out.quoted({name.text, name.size});
		for (uint64_t at = 0; at + 12 < m.notes_size && at < 1024;) {
			uint32_t h[3]; // name size, descriptor size, type
			if (read_bytes(read, m.notes + at, reinterpret_cast<char*>(h), 12, false) != 12 ||
			    h[0] > 64 || h[1] > 1024) {
				break;
			}
			const uint64_t text = at + 12 + (uint64_t{h[0]} + 3) / 4 * 4;
			char id[20], owner[4];
			if (h[0] == 4 && h[2] == 3 && h[1] <= sizeof id && // NT_GNU_BUILD_ID
			    read_bytes(read, m.notes + at + 12, owner, 4, false) == 4 &&
			    __builtin_memcmp(owner, "GNU", 4) == 0 &&
			    read_bytes(read, m.notes + text, id, h[1], false) == h[1]) {
				out << " build ";
				for (uint32_t b = 0; b < h[1]; b++) {
					out.hex(static_cast<uint8_t>(id[b]), 2);
				}
				break;
			}
			at = text + (uint64_t{h[1]} + 3) / 4 * 4;
		}
		out << "\n";
	}
}

} // namespace kaos::crash
