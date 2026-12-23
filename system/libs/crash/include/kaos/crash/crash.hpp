// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a crash report says (LLD-03.7 §3.2, §4.3, §4.4), read out of a team that is broken: every
// address and every string of it may be nonsense. It writes into the text it is given, and needs no
// libroot, no heap and no kernel: a Reader brings the team's memory.
#pragma once

#include <kaos/abi/ipc.h>
#include <kaos/abi/structs.h>
#include <kaos/crash.h>
#include <kaos/service/text.hpp>

namespace kaos::crash {

using service::Text;

inline constexpr uint32_t kFramesMax = 128;
inline constexpr uint32_t kImagesMax = 256;
inline constexpr uint32_t kReadWords = 32;
inline constexpr uint32_t kStackBytes = 8192, kStackBytesOther = 1024;
inline constexpr uint64_t kStackSpan = 8 << 20;

struct Reader {
	// `words` (kReadWords at most) from `at`, a multiple of 8. False: some of it cannot be read.
	bool (*read)(void* context, uint64_t at, uint64_t* out, uint32_t words) = nullptr;
	void* context = nullptr;

	bool operator()(uint64_t at, uint64_t* out, uint32_t words) const
	{
		return at % 8 == 0 && read(context, at, out, words);
	}
};

struct Image {
	uint64_t base = 0, end = 0;
	uint64_t text = 0, text_end = 0;
	uint64_t name = 0; // the string's address in the team
	uint64_t notes = 0, notes_size = 0;
};

class Images
{
  public:
	// The images of the team, by the control block that `tp` points to. Any thread's will do.
	void find(const Reader& read, uint64_t tp);
	uint32_t count() const { return count_; }
	const Image& at(uint32_t i) const { return images_[i]; }
	const Image* of(uint64_t address) const;
	bool in_text(uint64_t address) const;
	void add(const Image& image);

  private:
	Image images_[kImagesMax];
	uint32_t count_ = 0;
};

// The signal of a fault's words, with a7 at the instruction (§3.3; LLD-10.2 §4.5), and its name.
uint32_t signal_of(const uint64_t (&fault)[KAOS_KMSG_FAULT_WORDS], uint64_t a7);
const char* signal_name(uint32_t signal);
inline uint64_t exit_code(uint32_t signal)
{
	return KAOS_EXIT_SIGNALED + signal;
}

struct Crash {
	kstd::StrView program, path; // as the launcher called them; empty: not known
	kaos_koid_t team = 0;
	uint64_t fault[KAOS_KMSG_FAULT_WORDS]{};
	const kaos_regs* regs = nullptr; // null: not known
	uint64_t uptime = 0;             // ns
	uint64_t utc = 0;                // seconds; 0: not known
	kstd::StrView system;
};

// Each is one section, whole lines, as far as `out` has room.
void write_crash(Text& out, const Reader& read, const Crash& c);
void write_registers(Text& out, const kaos_regs& r, kaos_koid_t thread, kstd::StrView name);
// The frames, `most` of them, each line after `indent`; and the words of the stack that could be
// returns, if `guesses`.
void write_frames(Text& out, const Reader& read, const Images& images, const kaos_regs& r,
                  uint32_t most, const char* indent);
void write_returns(Text& out, const Reader& read, const Images& images, const kaos_regs& r,
                   kaos_koid_t thread);
void write_code(Text& out, const Reader& read, uint64_t pc);
void write_stack(Text& out, const Reader& read, const kaos_regs& r, uint32_t bytes,
                 kaos_koid_t thread);
void write_images(Text& out, const Reader& read, const Images& images);

// Its register, by number: x1 to x31.
inline uint64_t reg(const kaos_regs& r, uint32_t n)
{
	return n == 0 ? 0 : r.x[n - 1];
}

} // namespace kaos::crash
