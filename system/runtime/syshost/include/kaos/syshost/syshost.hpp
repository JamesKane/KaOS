// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// libsys-host (LLD-12.2 §5.1): the real kernel core on host threads of the test's process, and each
// domain's program in a process of its own. One SysHost at a time in a process.
#pragma once

#include <functional>
#include <kaos/abi/start.h>
#include <kaos/abi/support.h>
#include <kaos/syshost/area.hpp>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace kaos::hosttest {

class HostKernel;
using syshost::ClockMode;
using Nanos = std::uint64_t;

// The tests' controls, and what a test may lower.
struct HostFlaws {
	bool flush_lost = false; // the program's process keeps what the kernel flushed
	bool writable_early = false;
	bool no_foreign_word = false;
	bool resume_ignored = false;
	bool reap_late = false;
	bool dead_ignored = false;
	bool no_finish = false;
	std::string damaged;         // a file of the boot image: its last byte is another
	std::uint32_t program = 0;   // syshost::Flaw
	std::uint32_t edges_off = 0; // the rows of §4.10's table
	std::uint32_t max_maps = 0;  // the agent's mapping limit
};

// A machine's devices, for the drivers of a test (§4.9). Called on a core's thread with nothing
// held, from several at once; it may call SysHost's dma_* and raise, no others. It outlives the
// drivers, as hardware does.
class Board
{
  public:
	Board() = default;
	Board(const Board&) = delete;
	Board& operator=(const Board&) = delete;
	virtual ~Board() = default;
	virtual std::uint64_t read(std::uint64_t pa, std::uint32_t size) = 0;
	virtual void write(std::uint64_t pa, std::uint32_t size, std::uint64_t value) = 0;
};

struct Options {
	std::uint32_t cores = 4;
	std::uint64_t ram = std::uint64_t{512} << 20;
	ClockMode clock = ClockMode::Warp;
	std::optional<std::uint64_t> chaos; // §4.11: a seed
	enum Foreign : std::uint8_t { Fail, Deliver } foreign_faults = Fail;
	std::vector<std::string> bootfs;      // lines of a manifest (LLD-01.7 §4.7), over the stubs
	Nanos wall_limit = 20'000'000'000;    // host time; then the test ends with a dump
	bool echo = false;                    // the log to stdout, as it comes
	std::string stop_first;               // the program that waits for a debugger
	std::vector<std::uint8_t> devicetree; // for `init`, instead of the machine's own
	Board* board = nullptr;
	std::vector<int> files; // descriptors, the test's: for the programs of tests/fakes
	bool svpbmt = false;    // there is uncached memory
	std::uint64_t noncoherent = ~std::uint64_t{0}; // the device the caches do not see
	HostFlaws flaws;
};

struct Team {
	std::uint64_t koid = 0;
};
struct ExitStatus {
	std::int64_t code = 0;
	friend bool operator==(const ExitStatus&, const ExitStatus&) = default;
};
struct StartSet {
	std::uint32_t authorities = 0;
	std::uint32_t priority = KAOS_INIT_PRIORITY;
	// Of the domain inside enter(): each goes to the program with `rights`, and its handle there
	// into the words after its kaos_start_info, in order; then `words`.
	struct Grant {
		kaos_handle_t handle;
		std::uint32_t rights;
	};
	std::vector<Grant> handles;
	std::vector<std::uint64_t> words;
};

class SysHost
{
  public:
	explicit SysHost(Options o = {});
	SysHost(const SysHost&) = delete;
	SysHost& operator=(const SysHost&) = delete;
	// Ends every domain. A failure that failures() did not take, a kept frame included, ends the
	// test's process.
	~SysHost();

	// The boot image's init as the kernel starts it: LLD-02.1 §4.8's start page and authorities.
	Team start_first();
	// `program`, one of the build's, with only what the test gives it.
	Team start(std::string_view program, const StartSet& set = {});
	void kill(Team t);
	// The end of the domain. Not from inside enter().
	ExitStatus wait(Team t);

	// `body` as the one thread of a domain in this process, with what init has: a test that is a
	// client of the server it tests. A tick does not stop it.
	void enter(const std::function<void()>& body);
	const kaos_start_info* start_info() const; // inside enter()
	const kaos_support_page* support() const;

	void advance(Nanos ns); // ClockMode::Manual
	std::string log() const;
	void wait_log(std::string_view text); // until the log has it, or something failed
	const HostKernel& kernel() const;
	std::string dump() const;

	// What went wrong so far, taken: a program that ended by itself, a leak, a kept frame.
	std::string failures();
	// Ends every domain, and counts what is left: then failures() has it all.
	void end_all();
	std::uint64_t pte(Team t, std::uint64_t va) const; // the kernel's, 0: none; the domain has run
	// Clears D in it, as the scan of LLD-02.4 §4.14 will, and flushes.
	void clean(Team t, std::uint64_t va);
	// ---- The board's side of the machine (§4.9) ----
	// Copies from or to memory at a device's address, as its DMA does. A write to a page that is
	// not on loan to a device is a failure of the test, and is not done.
	void dma_read(std::uint64_t address, void* to, std::size_t bytes);
	void dma_write(std::uint64_t address, const void* from, std::size_t bytes);
	void raise(std::uint32_t source, bool level = true); // 1 to 63
	void lower(std::uint32_t source);

	std::uint32_t gave_up() const;   // ticks that parked a thread outside KaOS code
	std::uint32_t processes() const; // that there are
	// Each (call, operation, status) the kernel answered.
	std::set<std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>> statuses() const;

  private:
	class Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace kaos::hosttest
