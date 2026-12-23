// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// lib/check (LLD-02.8): an exhaustive interleaving checker that runs the REAL lib/ code, as
// stackful fibers on one OS thread, over a view-based weak memory model. A C++ port of
// Athanor's checker (Athanor-workspace lib/check/src/Checker.swift), whose fiber idea and
// "run the real code" approach came from VectraOS's lib/check (BSD-3-Clause).
//
// Memory model (§4.3). Every shared 8-byte word keeps its history of writes. Each thread has a
// VIEW: per word, the oldest write it may still read. A load may read any write at or after
// its view, so store and load reordering both appear with no buffers. A release store
// attaches the writer's view to the write; an acquire load that reads it joins that view; a
// seq_cst fence joins the thread's view with a global SC view and writes it back; a kernel
// call is a seq_cst fence. NOT covered: load buffering (§4.3's table), mixed-size accesses,
// dependency ordering.
#pragma once

#include "kaos/sync/order.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kaos::check {

using sync::Order;

inline constexpr int kMaxThreads = 8;

// Checker mutations (§4.8 kind 1), per thread: bit i is thread i.
struct Mutation {
	std::uint8_t drop_fences = 0;    // seq_cst fences do nothing
	std::uint8_t relax_releases = 0; // release stores carry no view
	std::uint8_t relax_acquires = 0; // acquire loads join no view
};

struct Region {
	std::span<std::byte> bytes; // 8-aligned, size a multiple of 8
	int writer = -1;            // R.1: the only thread that may write it; -1 any
	bool plain = false;         // §4.3 plain-region race check
	const char* name = nullptr; // for traces
};

using FinalFn = std::function<std::optional<std::string>(std::span<const bool> done,
                                                         std::span<const std::int64_t> counters)>;

struct Model {
	std::string name;
	std::vector<Region> regions;
	// State the checker does not see change: plain memory that threads write between two of their
	// steps. Its bytes are part of what makes two states the same. What a thread reads there and
	// keeps past its next step it must observe(). A size that is a multiple of 8.
	std::vector<std::span<const std::byte>> folded;
	int counters = 0; // kernel counters (doorbells, signals)
	std::uint8_t timeouts = 1;
	bool early_timeouts = false; // offer timeouts at every point, not only when stuck
	std::function<void()> reset; // runs outside any thread before each execution
	std::vector<std::function<void()>> threads;
	FinalFn final; // nullptr: the default (every thread done)
	Mutation mutation;
	std::uint32_t max_depth = 1500;
	std::uint64_t max_states = 0; // 0: none
	// At most this many preemptions per execution: a switch away from the thread that ran last
	// while it could still run (§5.4's `.smoke`). Unset: unbounded, the full search.
	std::optional<std::uint8_t> preemption_bound;
};

struct Result {
	bool ok = true;
	enum class Why : std::uint8_t {
		pass,
		violation,
		final_failed,
		truncated,
		state_limit
	} why = Why::pass;
	std::uint64_t states = 0; // distinct fingerprints
	std::uint64_t executions = 0;
	std::uint64_t finals = 0; // executions that ended in a passing Final
	std::string failure;      // message plus the trace (§4.7)
	std::string replay;       // the choice prefix of the failing execution, "0.0.2.1"
	double seconds = 0;
	std::optional<std::uint8_t> bound; // the preemption bound the search ran under
	bool early_timeouts = false;
};

Result check(const Model&);

// A bound for every check() in this process, over each model's own (`<exe> --bound k`, the
// `.smoke` runs). Unset again with std::nullopt.
void set_bound_override(std::optional<std::uint8_t> bound);

// One line per run, parsed by the CI summary (§4.6).
void print_result_line(std::string_view scenario, const Result&);

// Called from inside a model thread (§5.3).
void expect(bool condition, std::string_view why);
void step(const char* label);         // a scheduling point for plain code (S2's style)
int current_thread();                 // the model thread that runs, or -1 outside one
void observe(std::uint64_t value);    // fold a value into this thread's history
std::uint64_t peek(const void* word); // newest value; for `final` only
void kernel_add(int counter, std::int64_t amount = 1);
std::int64_t kernel_load(int counter);
void kernel_wait_above(int counter, std::int64_t seen);
bool kernel_wait_above_or_timeout(int counter, std::int64_t seen); // true if it timed out

} // namespace kaos::check
