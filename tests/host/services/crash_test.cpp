// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `crash.frames` and the report's text (LLD-03.7 §3.2, §4.3, §8), over a team made of bytes.
#include <cstring>
#include <kaos/crash/crash.hpp>
#include <kaos/ktest/ktest.hpp>
#include <kaos/service/time.hpp>
#include <map>
#include <string>

using namespace kaos;
using namespace kaos::crash;

namespace {

struct Memory {
	std::map<uint64_t, uint64_t> words; // what is not there is not mapped
	static bool read(void* self, uint64_t at, uint64_t* out, uint32_t n)
	{
		const auto& w = static_cast<Memory*>(self)->words;
		for (uint32_t i = 0; i < n; i++) {
			const auto x = w.find(at + uint64_t{8} * i);
			if (x == w.end()) {
				return false;
			}
			out[i] = x->second;
		}
		return true;
	}
	Reader reader() { return {.read = read, .context = this}; }
	void bytes(uint64_t at, const void* from, size_t size)
	{
		for (size_t i = 0; i < size; i++) {
			uint64_t& w = words[(at + i) & ~uint64_t{7}];
			const uint32_t shift = 8 * ((at + i) % 8);
			w = (w & ~(uint64_t{0xFF} << shift)) | uint64_t{static_cast<const uint8_t*>(from)[i]}
			                                           << shift;
		}
	}
	void clear(uint64_t at, uint64_t size)
	{
		for (uint64_t a = at; a < at + size; a += 8) {
			words[a] = 0;
		}
	}
};

constexpr uint64_t kExe = 0x10000000, kLib = 0x20000000, kStack = 0x70000000, kTp = 0x30000400;

// An image of three pages: headers, text, data.
void image(Memory& m, uint64_t base, uint8_t id)
{
	m.clear(base, 0x3000);
	const uint8_t magic[4] = {0x7F, 'E', 'L', 'F'};
	m.bytes(base, magic, 4);
	m.words[base + 32] = 64;
	m.words[base + 56] = 3;
	const uint64_t ph[3][7] = {{1 | uint64_t{5} << 32, 0x1000, 0x1000, 0, 0x1000, 0x1000, 0x1000},
	                           {1 | uint64_t{6} << 32, 0x2000, 0x2000, 0, 0x1000, 0x1000, 0x1000},
	                           {4 | uint64_t{4} << 32, 0x200, 0x200, 0, 36, 36, 4}};
	m.bytes(base + 64, ph, sizeof ph);
	const uint32_t note[3] = {4, 20, 3};
	m.bytes(base + 0x200, note, 12);
	m.bytes(base + 0x20C, "GNU", 4);
	for (uint32_t i = 0; i < 20; i++) {
		m.bytes(base + 0x210 + i, &id, 1);
	}
}

struct Team : Memory {
	Team()
	{
		image(*this, kExe, 0xAB);
		image(*this, kLib, 0xCD);
		clear(kTp - 128, 128);
		words[kTp - 8] = kTp;
		words[kTp - 72] = 0x30001000;
		words[0x30001000] = 1;
		words[0x30001008] = 0x30002000;
		link(0x30002000, kExe, 0x30003000, 0x30002100);
		link(0x30002100, kLib, 0x30003100, 0);
		bytes(0x30003000, "/apps/Styled \"Edit\"/Edit", 25);
		bytes(0x30003100, "/system/lib/libbe.so.1", 23);
		clear(kStack, 0x10000);
		std::memset(&regs, 0, sizeof regs);
		x(2) = kStack;
		x(4) = kTp;
	}
	void link(uint64_t at, uint64_t base, uint64_t name, uint64_t next)
	{
		words[at] = base;
		words[at + 8] = name;
		words[at + 16] = 0;
		words[at + 24] = next;
	}
	uint64_t& x(uint32_t n) { return regs.x[n - 1]; }
	// A frame at `f` that was called from `ra`, and whose caller's is `next`.
	void frame(uint64_t f, uint64_t next, uint64_t ra)
	{
		words[f - 16] = next;
		words[f - 8] = ra;
	}
	std::string frames(uint32_t most = kFramesMax)
	{
		static char memory[65536];
		Text t(memory, sizeof memory);
		Images i;
		i.find(reader(), x(4));
		write_frames(t, reader(), i, regs, most, "");
		return {t.data(), t.size()};
	}
	kaos_regs regs{};
};

uint32_t lines(const std::string& s)
{
	uint32_t n = 0;
	for (const char c : s) {
		n += c == '\n' ? 1 : 0;
	}
	return n;
}
bool has(const std::string& s, const char* what)
{
	return s.find(what) != std::string::npos;
}

} // namespace

KTEST_CASE(crash_frames, chain)
{
	Team t;
	t.regs.pc = kLib + 0x1234;
	t.x(8) = kStack + 0x100;
	t.x(1) = kExe + 0x1100;
	t.frame(kStack + 0x100, kStack + 0x200, kExe + 0x1100);
	t.frame(kStack + 0x200, 0, kExe + 0x1004);
	const std::string s = t.frames();
	CHECK(s == "0 0x0000000020001234 libbe.so.1+0x1234\n"
	           "1 0x0000000010001100 Edit+0x1100\n"
	           "2 0x0000000010001004 Edit+0x1004\n");
	// A leaf: ra is a caller that no frame names.
	t.x(1) = kExe + 0x1F00;
	const std::string leaf = t.frames();
	CHECK(has(leaf, "\nra 0x0000000010001f00 Edit+0x1f00\n1 "));
	t.x(1) = 0x1234; // not in any text: nothing is said
	CHECK(!has(t.frames(), "ra "));
}

KTEST_CASE(crash_frames, broken)
{
	Team t;
	t.regs.pc = 0;
	t.x(8) = kStack + 0x100;
	// 200 frames.
	for (uint32_t i = 0; i < 200; i++) {
		t.frame(kStack + 0x100 + uint64_t{32} * i, i == 199 ? 0 : kStack + 0x120 + uint64_t{32} * i,
		        kExe + 0x1000 + i);
	}
	CHECK(lines(t.frames()) == kFramesMax && lines(t.frames(32)) == 32);
	// One that points out of the stack's memory; one unaligned; one below.
	for (const uint64_t next : {kStack + 0x20000, kStack + 0x208, kStack - 0x100, uint64_t{16}}) {
		t.frame(kStack + 0x100, next, kExe + 0x1000);
		CHECK(lines(t.frames()) == 2);
	}
	t.x(8) = ~uint64_t{15};
	CHECK(lines(t.frames()) == 1);
}

KTEST_CASE(crash_frames, loop)
{
	Team t;
	t.x(8) = kStack + 0x100;
	t.frame(kStack + 0x100, kStack + 0x200, 1);
	t.frame(kStack + 0x200, kStack + 0x100, 2);
	CHECK(lines(t.frames()) == 3); // and not round and round
}

KTEST_CASE(crash_report, text)
{
	Team t;
	static char memory[131072];
	Text out(memory, sizeof memory);
	const Reader read = t.reader();
	Images images;
	images.find(read, kTp);
	REQUIRE(images.count() == 2);
	CHECK(images.at(0).text == kExe + 0x1000 && images.at(0).text_end == kExe + 0x2000);
	CHECK(images.at(1).end == kLib + 0x3000);
	Crash c;
	c.program = "Styled\nEdit";
	c.path = "/apps/StyledEdit";
	c.team = 4711;
	c.uptime = 812'043'117'999;
	c.utc = 1798034531;
	c.regs = &t.regs;
	c.fault[KAOS_FAULT_W_ADDRESS] = 0x18;
	c.fault[KAOS_FAULT_W_PC] = kExe + 0x1010;
	c.fault[KAOS_FAULT_W_FLAGS] = KAOS_FAULT_F_WRITE;
	t.regs.pc = kExe + 0x1010;
	write_crash(out, read, c);
	CHECK(std::string(out.data(), out.size()) ==
	      "== crash\nprogram: \"Styled\\x0aEdit\"\npath: \"/apps/StyledEdit\"\nteam: 4711\n"
	      "time: 2026-12-23T14:02:11Z\nuptime: 812.043117\nsignal: SEGV 11\n"
	      "fault: UNMAPPED write address 0x0000000000000018 pc 0x0000000010001010\n");
	out.cut(0);
	c.utc = 0;
	c.fault[KAOS_FAULT_W_KIND] = KAOS_FAULT_BREAKPOINT;
	t.x(17) = KAOS_ABORT_MAGIC;
	t.x(10) = 0x30003003;
	t.x(11) = 10;
	write_crash(out, read, c);
	const std::string abort(out.data(), out.size());
	CHECK(has(abort, "signal: ABRT 6\n") && has(abort, "message: \"ps/Styled \"\n"));
	out.cut(0);
	const uint32_t call = 0x000080E7; // jalr ra, ra
	t.bytes(kExe + 0x1100, &call, 4);
	t.words[kStack + 0x40] = kExe + 0x1104;
	t.words[kStack + 0x48] = kExe + 0x1108; // behind no call
	write_registers(out, t.regs, 4712, "main");
	write_returns(out, read, images, t.regs, 4712);
	write_code(out, read, t.regs.pc);
	write_stack(out, read, t.regs, 64, 4712);
	write_images(out, read, images);
	const std::string s(out.data(), out.size());
	CHECK(has(s, "== registers thread 4712 \"main\"\npc  0000000010001010  ra  "));
	CHECK(has(s, "\na0  ") == false && has(s, "  a0  0000000030003003  a1  000000000000000a"));
	CHECK(has(s, "== possible returns thread 4712\n0x0000000010001104 Edit+0x1104\n== code\n"));
	CHECK(has(s, "\n0000000010000ff0: 00 00"));
	CHECK(has(s, "\n0000000070000040: 0000000010001104 0000000010001108 "));
	CHECK(has(
	    s,
	    "\"/apps/Styled \\x22Edit\\x22/Edit\" build abababababababababababababababababababab\n"));
	CHECK(has(s, "\"/system/lib/libbe.so.1\" build cdcd"));
	// Nothing is mapped where they point.
	out.cut(0);
	t.x(2) = 0x5000;
	write_stack(out, read, t.regs, 64, 1);
	write_code(out, read, 0);
	CHECK(std::string(out.data(), out.size()) ==
	      "== stack thread 1\nnot mapped\n== code\nnot mapped\n");
}

KTEST_CASE(crash_report, hostile_images)
{
	Team t;
	Images i;
	t.link(0x30002100, kLib, 0x30003100, 0x30002000); // a circle
	i.find(t.reader(), kTp);
	CHECK(i.count() == 2);
	i.find(t.reader(), kTp + 8); // not a thread's block
	CHECK(i.count() == 0);
	i.find(t.reader(), 5);
	CHECK(i.count() == 0);
	t.words[kLib + 56] = 60000; // too many headers
	i.find(t.reader(), kTp);
	CHECK(i.count() == 1);
}

KTEST_CASE(crash_report, dates)
{
	const auto utc = [](uint64_t s, uint32_t ms) {
		service::TextOf<40> t;
		service::write_utc(t, s, ms);
		return std::string(t.data(), t.size());
	};
	CHECK(utc(0, 1000) == "1970-01-01T00:00:00Z");
	CHECK(utc(951782399, 7) == "2000-02-28T23:59:59.007Z");
	CHECK(utc(951782400, 1000) == "2000-02-29T00:00:00Z");
	CHECK(utc(4107542399, 1000) == "2100-02-28T23:59:59Z");
	CHECK(utc(4107542400, 1000) == "2100-03-01T00:00:00Z");
}
