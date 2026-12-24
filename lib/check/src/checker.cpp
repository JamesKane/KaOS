// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The search and the memory model of LLD-02.8 §4.2-§4.7. Structure and rules are Athanor's
// Checker.swift; departures are marked [KaOS].

#include "kaos/check/checker.hpp"

#include "fiber.hpp"
#include "fingerprint_set.hpp"
#include "kaos/check/checked_world.hpp"
#include "kaos/sync/native_world.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace kaos::check {

namespace {

enum class OpKind : std::uint8_t {
	load,
	store,
	fence,
	rmw,
	lock,
	kernel_add,
	kernel_load,
	kernel_wait,
	sync,
	plain_load, // [KaOS] a slot word in a plain region (§4.3)
	plain_store,
	halt, // a thread that hit an assertion: never enabled again
};

struct Op {
	OpKind kind = OpKind::sync;
	Order order = Order::relaxed;
	// 0 add, 1 exchange, 2 max; 3, 4 a 32-bit add to lane 0, 1 of the word; 5, 6 a 32-bit
	// exchange (a 32-bit store) to lane 0, 1. The lanes share the word, so a 32-bit write is a
	// read-modify-write of it that leaves the other lane as the newest write had it.
	// 7 or, 8 and; 9, 10 a 32-bit or to lane 0, 1; 11 compare-and-swap (`expect`, `value`), which
	// reads the newest write whether it succeeds or not.
	std::uint8_t rmw = 0;
	bool can_timeout = false;
	std::uintptr_t address = 0;
	std::uint64_t value = 0;
	std::uint64_t expect = 0;
	int counter = 0;
	std::int64_t amount = 0; // kernel_add; kernel_wait: `seen`
	const char* label = nullptr;
};

struct Write {
	std::uint64_t value;
	std::int32_t view;  // -1: none; else index into the view pool (a release's view)
	std::int8_t thread; // -1: the initial write
};

struct ThreadState {
	Fiber fiber;
	const std::function<void()>* body = nullptr;
	bool has_pending = false;
	Op pending;
	std::uint64_t result = 0;
	bool done = false;
	std::vector<std::int32_t> view;
	// Fences other than seq_cst (§4.3): what the writes read by this thread's non-acquire loads
	// carried, for a later acquire fence to join; and the view at the last release fence, which
	// this thread's later relaxed writes carry (-1: none).
	std::vector<std::int32_t> read_views;
	std::int32_t fence_release = -1;
	std::uint32_t operations = 0;
	std::uint64_t history = 0xcbf29ce484222325;
	std::uint8_t timeouts_left = 0;

	void observe(std::uint64_t value)
	{
		history = (history ^ value) * 0x100000001b3ULL;
		history ^= history >> 29;
	}
};

struct Action {
	int thread;
	int choice; // for a load: which write it reads (an index into the word's history)
	bool timeout;
};

struct Choice {
	int choice;
	int count;
};

enum class Outcome : std::uint8_t {
	final_ok,
	final_failed,
	pruned,
	truncated,
	violation,
	state_limit
};

struct RegionInfo {
	std::uintptr_t start;
	std::uintptr_t end;
	int base; // first word
	int writer;
	bool plain;
	const char* name;
};

// Two independent 64-bit folds (the 128-bit fingerprint of §4.2).
struct Hash2 {
	std::uint64_t a = 0x243F6A8885A308D3ULL;
	std::uint64_t b = 0x13198A2E03707344ULL;
	void add(std::uint64_t v)
	{
		a = (a ^ v) * 0x100000001b3ULL;
		a ^= a >> 31;
		b ^= v + 0x9E3779B97F4A7C15ULL + (b << 6) + (b >> 2);
		b *= 0xC2B2AE3D27D4EB4FULL;
		b ^= b >> 29;
	}
};

std::uint64_t mix64(std::uint64_t x)
{ // splitmix64's finaliser
	x ^= x >> 30;
	x *= 0xBF58476D1CE4E5B9ULL;
	x ^= x >> 27;
	x *= 0x94D049BB133111EBULL;
	x ^= x >> 31;
	return x;
}

class Checker;
Checker* current = nullptr;
std::optional<std::uint8_t> bound_override; // set_bound_override(); the process's `--bound`

class Checker
{
  public:
	explicit Checker(const Model& model) : model_(model)
	{
		int n = 0;
		for (const Region& r : model.regions) {
			auto start = reinterpret_cast<std::uintptr_t>(r.bytes.data());
			if (start % 8 != 0 || r.bytes.size() % 8 != 0) {
				std::fprintf(stderr, "lib/check: model %s: region not 8-aligned\n",
				             model.name.c_str());
				std::abort();
			}
			regions_.push_back({start, start + r.bytes.size(), n, r.writer, r.plain, r.name});
			n += static_cast<int>(r.bytes.size() / 8);
		}
		words_ = n;
		if (model.threads.size() > kMaxThreads) {
			std::fprintf(stderr, "lib/check: model %s: more than %d threads\n", model.name.c_str(),
			             kMaxThreads);
			std::abort();
		}
		threads_ = std::make_unique<std::array<ThreadState, kMaxThreads>>();
		thread_count_ = static_cast<int>(model.threads.size());
		bound_ = bound_override ? bound_override : model.preemption_bound;
	}

	std::optional<std::uint8_t> bound() const { return bound_; }

	Result explore();

	// From inside a model thread.
	std::uint64_t submit(const Op& op)
	{
		ThreadState& t = (*threads_)[static_cast<std::size_t>(running_)];
		t.pending = op;
		const bool counts = op.kind == OpKind::kernel_add || op.kind == OpKind::kernel_load ||
		                    op.kind == OpKind::kernel_wait;
		if (counts && (op.counter < 0 || op.counter >= model_.counters)) {
			fail("counter " + std::to_string(op.counter) + " is not one of the model's");
			t.pending = {};
			t.pending.kind = OpKind::sync;
		}
		t.has_pending = true;
		Fiber::yield();
		return t.result;
	}

	const RegionInfo* region_of(std::uintptr_t address) const
	{
		for (const RegionInfo& r : regions_) {
			if (address >= r.start && address < r.end) {
				return &r;
			}
		}
		return nullptr;
	}
	int location(std::uintptr_t address)
	{
		const RegionInfo* r = region_of(address);
		if (r == nullptr) {
			return -1;
		}
		if (address % 8 != 0) {
			fail("unaligned shared access at " + describe_address(address));
			return -1;
		}
		return r->base + static_cast<int>((address - r->start) / 8);
	}

	void fail(std::string why)
	{
		if (!violation_) {
			violation_ = "T" + std::to_string(running_) + ": " + std::move(why);
		}
	}

	bool in_thread() const { return in_thread_; }
	int running() const { return running_; }
	ThreadState& thread(int i) { return (*threads_)[static_cast<std::size_t>(i)]; }
	std::uint64_t newest(int loc) const
	{
		return memory_[static_cast<std::size_t>(loc)].back().value;
	}

  private:
	std::pair<std::vector<Choice>, Outcome> run(const std::vector<int>& prefix, bool trace);
	void resume(int i);
	void enabled(std::vector<Action>& out);
	void apply(const Action& a);
	std::uint64_t perform(const Op& op, ThreadState& t, int i, int choice);
	std::uint64_t read_modify_write(ThreadState& t, int i, int loc, Order order, std::uint8_t kind,
	                                std::uint64_t value, std::uint64_t expect = 0);
	void fence_sc(ThreadState& t);
	std::int32_t attach_view(const std::vector<std::int32_t>& view);
	std::int32_t attach_joined(std::int32_t carried, const std::vector<std::int32_t>& view);
	void join_into(std::vector<std::int32_t>& into, std::int32_t pool_view);
	void check_writer(int loc, int i);
	Fingerprint fingerprint() const;
	std::string describe(const Op& op) const;
	std::string describe_address(std::uintptr_t address) const;
	std::string describe_loc(int loc) const;

	const Model& model_;
	std::vector<RegionInfo> regions_;
	int words_ = 0;
	std::unique_ptr<std::array<ThreadState, kMaxThreads>> threads_;
	int thread_count_ = 0;

	// Rebuilt for every execution.
	std::vector<std::vector<Write>> memory_; // per word: its modification order, oldest first
	std::vector<std::int32_t> pool_;         // pooled views, `words_` entries each [KaOS]
	std::vector<std::uint64_t> pool_hash_;   // each pooled view's hash, for the fingerprint
	std::vector<std::int32_t> sc_view_;
	std::vector<std::int64_t> counters_;
	int running_ = 0;
	bool in_thread_ = false;
	std::optional<std::string> violation_;
	bool trace_ = false;
	std::vector<std::string> log_;
	std::vector<Action> actions_, timeouts_;
	std::optional<std::uint8_t> bound_; // the preemption bound of this check, if any
	int last_ = -1;                     // the thread of the last action applied
	int preemptions_ = 0;

	FingerprintSet visited_;
};

// ---- Exploring (§4.2) --------------------------------------------------------------------------

std::string join_choices(const std::vector<Choice>& choices)
{
	std::string s;
	for (std::size_t k = 0; k < choices.size(); ++k) {
		if (k) {
			s += '.';
		}
		s += std::to_string(choices[k].choice);
	}
	return s;
}

std::vector<int> parse_prefix(const char* text)
{
	std::vector<int> prefix;
	const char* p = text;
	while (*p) {
		char* end = nullptr;
		long v = std::strtol(p, &end, 10);
		if (end == p) {
			break;
		}
		prefix.push_back(static_cast<int>(v));
		p = (*end == '.') ? end + 1 : end;
	}
	return prefix;
}

Result Checker::explore()
{
	Result result;
	auto t0 = std::chrono::steady_clock::now();
	auto finish = [&] {
		result.states = visited_.size();
		result.seconds =
		    std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
		return result;
	};

	// NOLINTNEXTLINE(concurrency-mt-unsafe): read before any fiber or thread starts
	if (const char* replay = std::getenv("KAOS_CHECK_REPLAY"); replay && *replay) {
		auto [choices, outcome] = run(parse_prefix(replay), true);
		result.executions = 1;
		result.ok = outcome == Outcome::final_ok;
		result.replay = join_choices(choices);
		result.failure =
		    model_.name + ": replay " + replay + " -> " + (violation_ ? *violation_ : "end");
		for (const std::string& line : log_) {
			result.failure += "\n  " + line;
		}
		return finish();
	}

	std::vector<int> prefix;
	std::string why;
	for (;;) {
		auto [choices, outcome] = run(prefix, false);
		++result.executions;
		bool failed = false;
		switch (outcome) {
		case Outcome::pruned:
			break;
		case Outcome::final_ok:
			++result.finals;
			break;
		case Outcome::final_failed:
			failed = true;
			result.why = Result::Why::final_failed;
			why = *violation_;
			break;
		case Outcome::truncated:
			failed = true;
			result.why = Result::Why::truncated;
			why = "no end within " + std::to_string(model_.max_depth) + " steps";
			break;
		case Outcome::violation:
			failed = true;
			result.why = Result::Why::violation;
			why = *violation_;
			break;
		case Outcome::state_limit:
			failed = true;
			result.why = Result::Why::state_limit;
			why = "state limit " + std::to_string(model_.max_states) + " reached";
			break;
		}
		if (failed) {
			result.ok = false;
			result.replay = join_choices(choices);
			// §4.7: run the failing execution again, logging every action.
			std::vector<int> full;
			for (const Choice& c : choices) {
				full.push_back(c.choice);
			}
			run(full, true);
			result.failure = model_.name + ": " + why;
			std::size_t from = log_.size() > 200 ? log_.size() - 200 : 0;
			if (from) {
				result.failure += "\n  ... (" + std::to_string(from) + " earlier actions)";
			}
			for (std::size_t k = from; k < log_.size(); ++k) {
				result.failure += "\n  " + log_[k];
			}
			result.failure += "\n  replay: KAOS_CHECK_REPLAY=" + result.replay;
			if (bound_) {
				result.failure += " with --bound " + std::to_string(*bound_);
			}
			break;
		}
		while (!choices.empty() && choices.back().choice + 1 >= choices.back().count) {
			choices.pop_back();
		}
		if (choices.empty()) {
			break;
		}
		prefix.clear();
		for (const Choice& c : choices) {
			prefix.push_back(c.choice);
		}
		++prefix.back();
	}
	return finish();
}

void thread_entry(void* arg)
{
	auto* t = static_cast<ThreadState*>(arg);
	(*t->body)();
}

std::pair<std::vector<Choice>, Outcome> Checker::run(const std::vector<int>& prefix, bool trace)
{
	for (const Region& r : model_.regions) {
		std::memset(r.bytes.data(), 0, r.bytes.size());
	}
	if (model_.reset) {
		model_.reset();
	}
	// Start state: what `reset` left in the regions is every word's first write.
	memory_.assign(static_cast<std::size_t>(words_), {});
	for (const RegionInfo& r : regions_) {
		for (std::uintptr_t a = r.start; a < r.end; a += 8) {
			std::uint64_t v;
			std::memcpy(&v, reinterpret_cast<const void*>(a), 8);
			memory_[static_cast<std::size_t>(r.base) + static_cast<std::size_t>((a - r.start) / 8)]
			    .push_back({v, -1, -1});
		}
	}
	pool_.clear();
	pool_hash_.clear();
	sc_view_.assign(static_cast<std::size_t>(words_), 0);
	counters_.assign(static_cast<std::size_t>(model_.counters), 0);
	violation_.reset();
	trace_ = trace;
	log_.clear();
	last_ = -1;
	preemptions_ = 0;
	for (int i = 0; i < thread_count_; ++i) {
		ThreadState& t = thread(i);
		t.body = &model_.threads[static_cast<std::size_t>(i)];
		t.has_pending = false;
		t.result = 0;
		t.done = false;
		t.view.assign(static_cast<std::size_t>(words_), 0);
		t.read_views.assign(static_cast<std::size_t>(words_), 0);
		t.fence_release = -1;
		t.operations = 0;
		t.history = 0xcbf29ce484222325;
		t.timeouts_left = model_.timeouts;
		t.fiber.start(&thread_entry, &t);
	}
	for (int i = 0; i < thread_count_; ++i) {
		resume(i);
	}

	std::vector<Choice> choices;
	std::size_t depth = 0;
	for (;;) {
		if (violation_) {
			return {choices, Outcome::violation};
		}
		if (!trace && depth >= prefix.size() && !visited_.insert(fingerprint())) {
			return {choices, Outcome::pruned};
		}
		if (model_.max_states && visited_.size() > model_.max_states) {
			return {choices, Outcome::state_limit};
		}
		enabled(actions_);
		if (actions_.empty()) {
			std::array<bool, kMaxThreads> done{};
			for (int i = 0; i < thread_count_; ++i) {
				done[static_cast<std::size_t>(i)] = thread(i).done;
			}
			std::span<const bool> d(done.data(), static_cast<std::size_t>(thread_count_));
			std::optional<std::string> why;
			if (model_.final) {
				why = model_.final(d, counters_);
			} else {
				for (int i = 0; i < thread_count_; ++i) {
					if (!done[static_cast<std::size_t>(i)]) {
						why = "stranded: T" + std::to_string(i) + " never finished";
					}
				}
			}
			if (why) {
				violation_ = *why;
				return {choices, Outcome::final_failed};
			}
			return {choices, Outcome::final_ok};
		}
		if (depth >= model_.max_depth) {
			return {choices, Outcome::truncated};
		}
		// Preemption bounding: once the budget is spent, the last thread runs on while it can.
		bool last_enabled = false;
		if (bound_) {
			for (const Action& x : actions_) {
				last_enabled |= x.thread == last_;
			}
			if (last_enabled && preemptions_ >= *bound_) {
				std::erase_if(actions_, [this](const Action& x) { return x.thread != last_; });
			}
		}
		int c = depth < prefix.size() ? prefix[depth] : 0;
		if (c < 0 || c >= static_cast<int>(actions_.size())) {
			c = 0; // a replay prefix from another build
		}
		choices.push_back({c, static_cast<int>(actions_.size())});
		Action a = actions_[static_cast<std::size_t>(c)];
		if (last_enabled && a.thread != last_) {
			++preemptions_;
		}
		last_ = a.thread;
		apply(a);
		++depth;
	}
}

void Checker::resume(int i)
{
	running_ = i;
	in_thread_ = true;
	Checker* outer = current;
	current = this;
	if (thread(i).fiber.resume()) {
		thread(i).done = true;
	}
	current = outer;
	in_thread_ = false;
}

// ---- What can happen next (§4.4) ---------------------------------------------------------------

void Checker::enabled(std::vector<Action>& out)
{
	out.clear();
	timeouts_.clear();
	for (int i = 0; i < thread_count_; ++i) {
		ThreadState& t = thread(i);
		if (t.done || !t.has_pending) {
			continue;
		}
		const Op& op = t.pending;
		switch (op.kind) {
		case OpKind::load: {
			int loc = location(op.address);
			auto& h = memory_[static_cast<std::size_t>(loc)];
			int newest_ts = static_cast<int>(h.size()) - 1;
			// Newest first, so the first execution explored is the sequentially consistent
			// one. A seq_cst load reads only the newest.
			int oldest =
			    op.order == Order::seq_cst ? newest_ts : t.view[static_cast<std::size_t>(loc)];
			for (int ts = newest_ts; ts >= oldest; --ts) {
				out.push_back({i, ts, false});
			}
			break;
		}
		case OpKind::lock:
			if (newest(location(op.address)) == 0) {
				out.push_back({i, 0, false});
			}
			break;
		case OpKind::kernel_wait:
			if (counters_[static_cast<std::size_t>(op.counter)] > op.amount) {
				out.push_back({i, 0, false});
			}
			if (op.can_timeout && t.timeouts_left > 0) {
				timeouts_.push_back({i, 0, true});
			}
			break;
		case OpKind::halt:
			break;
		default:
			out.push_back({i, 0, false});
		}
	}
	// A deadline is long next to the code's own activity: by default it fires only when nothing
	// else can move (what R.7 needs shown is that it RESCUES a waiter nothing else will wake).
	// [KaOS] early_timeouts offers it at every point.
	if (model_.early_timeouts || out.empty()) {
		out.insert(out.end(), timeouts_.begin(), timeouts_.end());
	}
}

void Checker::apply(const Action& a)
{
	ThreadState& t = thread(a.thread);
	if (a.timeout) {
		t.has_pending = false;
		--t.timeouts_left;
		fence_sc(t); // returning from a system call: a full barrier, like a wake
		t.result = 1;
		++t.operations;
		t.observe(t.operations);
		t.observe(1);
		if (trace_) {
			log_.push_back("T" + std::to_string(a.thread) + " wait timed out");
		}
		resume(a.thread);
		return;
	}
	Op op = t.pending;
	t.has_pending = false;
	running_ = a.thread; // for violations raised by perform
	t.result = perform(op, t, a.thread, a.choice);
	++t.operations;
	t.observe(t.operations);
	t.observe(t.result);
	if (trace_) {
		log_.push_back("T" + std::to_string(a.thread) + " " + describe(op) + " -> " +
		               std::to_string(t.result));
	}
	resume(a.thread);
}

// ---- The memory model (§4.3) -------------------------------------------------------------------

void Checker::join_into(std::vector<std::int32_t>& into, std::int32_t pool_view)
{
	const std::int32_t* v =
	    pool_.data() + static_cast<std::size_t>(pool_view) * static_cast<std::size_t>(words_);
	for (std::size_t k = 0; k < into.size(); ++k) {
		into[k] = std::max(into[k], v[k]);
	}
}

std::int32_t Checker::attach_view(const std::vector<std::int32_t>& view)
{
	auto id = static_cast<std::int32_t>(pool_hash_.size());
	pool_.insert(pool_.end(), view.begin(), view.end());
	std::uint64_t h = 0x9E3779B97F4A7C15ULL;
	for (std::int32_t x : view) {
		h = mix64(h ^ static_cast<std::uint32_t>(x));
	}
	pool_hash_.push_back(h);
	return id;
}

std::int32_t Checker::attach_joined(std::int32_t carried, const std::vector<std::int32_t>& view)
{
	if (carried < 0) {
		return attach_view(view);
	}
	std::vector<std::int32_t> joined(view);
	join_into(joined, carried);
	return attach_view(joined);
}

void Checker::fence_sc(ThreadState& t)
{
	for (std::size_t k = 0; k < t.view.size(); ++k) {
		t.view[k] = std::max(t.view[k], sc_view_[k]);
	}
	sc_view_ = t.view;
}

void Checker::check_writer(int loc, int i)
{
	for (std::size_t r = 0; r < regions_.size(); ++r) {
		const RegionInfo& info = regions_[r];
		int end = info.base + static_cast<int>((info.end - info.start) / 8);
		if (loc >= info.base && loc < end) {
			if (info.writer >= 0 && info.writer != i && !violation_) {
				violation_ = "R.1: T" + std::to_string(i) + " wrote region " + std::to_string(r) +
				             (info.name ? std::string(" (") + info.name + ")" : std::string()) +
				             ", which only T" + std::to_string(info.writer) + " may write";
			}
			return;
		}
	}
}

std::uint64_t Checker::perform(const Op& op, ThreadState& t, int i, int choice)
{
	const auto bit = static_cast<std::uint8_t>(1u << unsigned(i));
	const Mutation& m = model_.mutation;
	switch (op.kind) {
	case OpKind::rmw:
		return read_modify_write(t, i, location(op.address), op.order, op.rmw, op.value, op.expect);
	case OpKind::lock:
		read_modify_write(t, i, location(op.address), op.order, 1, 1);
		return 0;
	case OpKind::load: {
		int loc = location(op.address);
		if (op.order == Order::seq_cst) {
			fence_sc(t);
		}
		const Write w = memory_[static_cast<std::size_t>(loc)][static_cast<std::size_t>(choice)];
		auto& v = t.view[static_cast<std::size_t>(loc)];
		v = std::max(v, choice);
		// [KaOS] a seq_cst load also joins what it reads (is_acquire includes seq_cst, §2).
		bool acquire =
		    op.order == Order::seq_cst || (sync::is_acquire(op.order) && !(m.relax_acquires & bit));
		if (acquire && w.view >= 0) {
			join_into(t.view, w.view);
		} else if (w.view >= 0) {
			join_into(t.read_views, w.view);
		}
		return w.value;
	}
	case OpKind::store: {
		int loc = location(op.address);
		check_writer(loc, i);
		auto& h = memory_[static_cast<std::size_t>(loc)];
		h.push_back({op.value, -1, static_cast<std::int8_t>(i)});
		t.view[static_cast<std::size_t>(loc)] = static_cast<std::int32_t>(h.size() - 1);
		if (op.order == Order::seq_cst) {
			h.back().view = attach_view(t.view);
			fence_sc(t);
		} else if (sync::is_release(op.order) && !(m.relax_releases & bit)) {
			h.back().view = attach_view(t.view);
		} else {
			h.back().view = t.fence_release; // a release fence before orders it too
		}
		return 0;
	}
	case OpKind::plain_load: {
		int loc = location(op.address);
		const auto& h = memory_[static_cast<std::size_t>(loc)];
		auto newest_ts = static_cast<std::int32_t>(h.size() - 1);
		if (t.view[static_cast<std::size_t>(loc)] < newest_ts && !violation_) {
			violation_ = "data race: T" + std::to_string(i) + " read " + describe_loc(loc) +
			             " written by T" + std::to_string(h.back().thread) +
			             " without happens-before";
		}
		t.view[static_cast<std::size_t>(loc)] = newest_ts;
		return h.back().value;
	}
	case OpKind::plain_store: {
		int loc = location(op.address);
		check_writer(loc, i);
		auto& h = memory_[static_cast<std::size_t>(loc)];
		auto newest_ts = static_cast<std::int32_t>(h.size() - 1);
		if (t.view[static_cast<std::size_t>(loc)] < newest_ts && !violation_) {
			violation_ = "data race: T" + std::to_string(i) + " wrote " + describe_loc(loc) +
			             " written by T" + std::to_string(h.back().thread) +
			             " without happens-before";
		}
		h.push_back({op.value, -1, static_cast<std::int8_t>(i)});
		t.view[static_cast<std::size_t>(loc)] = newest_ts + 1;
		return 0;
	}
	case OpKind::fence:
		if (m.drop_fences & bit) {
			return 0;
		}
		if (op.order == Order::seq_cst) {
			fence_sc(t);
			return 0;
		}
		// An acquire fence: what the earlier non-acquire loads read now synchronizes. A release
		// fence: the later relaxed writes carry this view.
		if (sync::is_acquire(op.order) && !(m.relax_acquires & bit)) {
			for (std::size_t k = 0; k < t.view.size(); ++k) {
				t.view[k] = std::max(t.view[k], t.read_views[k]);
			}
		}
		if (sync::is_release(op.order) && !(m.relax_releases & bit)) {
			t.fence_release = attach_view(t.view);
		}
		return 0;
	case OpKind::kernel_add:
		fence_sc(t);
		counters_[static_cast<std::size_t>(op.counter)] += op.amount;
		return 0;
	case OpKind::kernel_load:
		fence_sc(t);
		return static_cast<std::uint64_t>(counters_[static_cast<std::size_t>(op.counter)]);
	case OpKind::kernel_wait:
		fence_sc(t);
		return 0;
	case OpKind::sync:
	case OpKind::halt:
		return 0;
	}
	return 0;
}

// An atomic read-modify-write. It reads the newest write in the word's order. Acquire joins
// that write's view; release attaches this thread's view; the new write carries the one it read
// forward (a release sequence). seq_cst also joins and publishes the global SC view.
std::uint64_t Checker::read_modify_write(ThreadState& t, int i, int loc, Order order,
                                         std::uint8_t kind, std::uint64_t value,
                                         std::uint64_t expect)
{
	const auto bit = static_cast<std::uint8_t>(1u << unsigned(i));
	const Mutation& m = model_.mutation;
	check_writer(loc, i);
	bool sc = order == Order::seq_cst;
	if (sc) {
		fence_sc(t);
	}
	auto& h = memory_[static_cast<std::size_t>(loc)];
	const Write last = h.back();
	bool acquire = (sc || sync::is_acquire(order)) && !(m.relax_acquires & bit);
	if (acquire && last.view >= 0) {
		join_into(t.view, last.view);
	} else if (last.view >= 0) {
		join_into(t.read_views, last.view);
	}
	const unsigned cas_shift = kind == 13 ? 32 : 0;
	if ((kind == 11 && last.value != expect) || // no write: a load of the newest one
	    ((kind == 12 || kind == 13) && (last.value >> cas_shift & 0xFFFF'FFFF) != expect)) {
		t.view[static_cast<std::size_t>(loc)] = static_cast<std::int32_t>(h.size()) - 1;
		return last.value;
	}
	std::uint64_t updated = 0;
	if (kind == 7) {
		updated = last.value | value;
	} else if (kind == 8) {
		updated = last.value & value;
	} else if (kind == 9 || kind == 10) {
		updated = last.value | value << (kind == 10 ? 32U : 0U);
	} else if (kind == 11) {
		updated = value;
	} else if (kind >= 12) {
		updated = (last.value & ~(std::uint64_t{0xFFFF'FFFF} << cas_shift)) | value << cas_shift;
	} else if (kind >= 3) {
		const unsigned shift = (kind == 4 || kind == 6) ? 32 : 0;
		const std::uint64_t mask = std::uint64_t{0xFFFF'FFFF} << shift;
		const std::uint64_t lane =
		    kind <= 4 ? ((last.value >> shift) + value) & 0xFFFF'FFFF : value & 0xFFFF'FFFF;
		updated = (last.value & ~mask) | lane << shift;
	} else {
		updated = kind == 1 ? value : kind == 2 ? std::max(last.value, value) : last.value + value;
	}
	t.view[static_cast<std::size_t>(loc)] = static_cast<std::int32_t>(h.size());
	std::int32_t carried = last.view;
	if (sc || (sync::is_release(order) && !(m.relax_releases & bit))) {
		carried = attach_joined(carried, t.view);
	} else if (t.fence_release >= 0) {
		const std::int32_t* f = pool_.data() + static_cast<std::size_t>(t.fence_release) *
		                                           static_cast<std::size_t>(words_);
		carried = attach_joined(carried, std::vector<std::int32_t>(f, f + words_));
	}
	h.push_back({updated, carried, static_cast<std::int8_t>(i)});
	if (sc) {
		fence_sc(t);
	}
	return last.value;
}

// ---- States ------------------------------------------------------------------------------------

Fingerprint Checker::fingerprint() const
{
	Hash2 h;
	for (const auto& word : memory_) {
		h.add(word.size());
		for (const Write& w : word) {
			h.add(w.value);
			h.add(w.view < 0 ? 0x5bd1e995 : pool_hash_[static_cast<std::size_t>(w.view)]);
		}
	}
	for (const std::span<const std::byte> bytes : model_.folded) {
		for (std::size_t at = 0; at + 8 <= bytes.size(); at += 8) {
			std::uint64_t v = 0;
			std::memcpy(&v, bytes.data() + at, sizeof(v));
			h.add(v);
		}
	}
	for (std::int32_t x : sc_view_) {
		h.add(static_cast<std::uint32_t>(x));
	}
	for (std::int64_t c : counters_) {
		h.add(static_cast<std::uint64_t>(c));
	}
	if (bound_) { // a bounded search's state includes what the bound has left to spend
		h.add(static_cast<std::uint64_t>(last_) + 1);
		h.add(static_cast<std::uint64_t>(preemptions_));
	}
	for (int i = 0; i < thread_count_; ++i) {
		const ThreadState& t = (*threads_)[static_cast<std::size_t>(i)];
		h.add(t.done);
		h.add(t.operations);
		h.add(t.history);
		h.add(t.timeouts_left);
		for (std::int32_t x : t.view) {
			h.add(static_cast<std::uint32_t>(x));
		}
		for (std::int32_t x : t.read_views) {
			h.add(static_cast<std::uint32_t>(x));
		}
		h.add(t.fence_release < 0 ? 0x5bd1e995
		                          : pool_hash_[static_cast<std::size_t>(t.fence_release)]);
	}
	return {h.a, h.b | 1}; // never the empty marker
}

std::string Checker::describe_loc(int loc) const
{
	for (std::size_t r = 0; r < regions_.size(); ++r) {
		const RegionInfo& info = regions_[r];
		int end = info.base + static_cast<int>((info.end - info.start) / 8);
		if (loc >= info.base && loc < end) {
			std::string name = info.name ? info.name : "r" + std::to_string(r);
			return name + "+" + std::to_string((loc - info.base) * 8);
		}
	}
	return "?";
}

std::string Checker::describe_address(std::uintptr_t address) const
{
	for (std::size_t r = 0; r < regions_.size(); ++r) {
		const RegionInfo& info = regions_[r];
		if (address >= info.start && address < info.end) {
			std::string name = info.name ? info.name : "r" + std::to_string(r);
			return name + "+" + std::to_string(address - info.start);
		}
	}
	return "private";
}

std::string Checker::describe(const Op& op) const
{
	static const char* rmw_names[] = {
	    "fetch_add", "exchange",  "fetch_max",  "fetch_add32", "fetch_add32", "store32", "store32",
	    "fetch_or",  "fetch_and", "fetch_or32", "fetch_or32",  "cas",         "cas32",   "cas32"};
	switch (op.kind) {
	case OpKind::load:
		return "load " + describe_address(op.address) + " " + sync::order_name(op.order);
	case OpKind::store:
		return "store " + describe_address(op.address) + " = " + std::to_string(op.value) + " " +
		       sync::order_name(op.order);
	case OpKind::plain_load:
		return "plain load " + describe_address(op.address);
	case OpKind::plain_store:
		return "plain store " + describe_address(op.address) + " = " + std::to_string(op.value);
	case OpKind::fence:
		return std::string("fence ") + sync::order_name(op.order);
	case OpKind::rmw:
		return std::string(rmw_names[op.rmw]) + " " + describe_address(op.address) + " " +
		       std::to_string(op.value) + " " + sync::order_name(op.order);
	case OpKind::lock:
		return "lock " + describe_address(op.address) + " " + sync::order_name(op.order);
	case OpKind::kernel_add:
		return "counter " + std::to_string(op.counter) + " += " + std::to_string(op.amount);
	case OpKind::kernel_load:
		return "counter " + std::to_string(op.counter) + "?";
	case OpKind::kernel_wait:
		return "wait counter " + std::to_string(op.counter) + " > " + std::to_string(op.amount) +
		       (op.can_timeout ? " (timed)" : "");
	case OpKind::sync:
		return op.label ? op.label : "step";
	case OpKind::halt:
		return "halt";
	}
	return "?";
}

Checker* active_in_thread()
{
	Checker* c = current;
	return (c != nullptr && c->in_thread()) ? c : nullptr;
}

} // namespace

// ---- Public API --------------------------------------------------------------------------------

Result check(const Model& model)
{
	auto checker = std::make_unique<Checker>(model);
	Checker* outer = current;
	current = checker.get(); // for the whole check: `final` and `reset` may peek
	Result r = checker->explore();
	r.bound = checker->bound();
	r.early_timeouts = model.early_timeouts;
	current = outer;
	return r;
}

void set_bound_override(std::optional<std::uint8_t> bound)
{
	bound_override = bound;
}

void print_result_line(std::string_view scenario, const Result& r)
{
	const std::string bound = r.bound ? std::to_string(*r.bound) : "none";
	std::printf("MODEL %.*s result=%s states=%llu executions=%llu finals=%llu seconds=%.2f "
	            "bound=%s early_timeouts=%d\n",
	            static_cast<int>(scenario.size()), scenario.data(), r.ok ? "PASS" : "FAIL",
	            static_cast<unsigned long long>(r.states),
	            static_cast<unsigned long long>(r.executions),
	            static_cast<unsigned long long>(r.finals), r.seconds, bound.c_str(),
	            r.early_timeouts ? 1 : 0);
	std::fflush(stdout);
}

void expect(bool condition, std::string_view why)
{
	if (condition) {
		return;
	}
	if (Checker* c = active_in_thread()) {
		c->fail(std::string(why));
	}
}

void step(const char* label)
{
	if (Checker* c = active_in_thread()) {
		Op op;
		op.kind = OpKind::sync;
		op.label = label;
		c->submit(op);
	}
}

int current_thread()
{
	Checker* c = active_in_thread();
	return c != nullptr ? c->running() : -1;
}

void observe(std::uint64_t value)
{
	if (Checker* c = active_in_thread()) {
		c->thread(c->running()).observe(value);
	}
}

std::uint64_t peek(const void* word)
{
	Checker* c = current;
	int loc = c->location(reinterpret_cast<std::uintptr_t>(word));
	return c->newest(loc);
}

void kernel_add(int counter, std::int64_t amount)
{
	Op op;
	op.kind = OpKind::kernel_add;
	op.counter = counter;
	op.amount = amount;
	current->submit(op);
}

std::int64_t kernel_load(int counter)
{
	Op op;
	op.kind = OpKind::kernel_load;
	op.counter = counter;
	return static_cast<std::int64_t>(current->submit(op));
}

void kernel_wait_above(int counter, std::int64_t seen)
{
	Op op;
	op.kind = OpKind::kernel_wait;
	op.counter = counter;
	op.amount = seen;
	current->submit(op);
}

bool kernel_wait_above_or_timeout(int counter, std::int64_t seen)
{
	Op op;
	op.kind = OpKind::kernel_wait;
	op.counter = counter;
	op.amount = seen;
	op.can_timeout = true;
	return current->submit(op) == 1;
}

namespace detail {

std::uint64_t world_load(const void* p, Order o)
{
	auto a = reinterpret_cast<std::uintptr_t>(p);
	Checker* c = active_in_thread();
	if (c == nullptr || c->region_of(a) == nullptr) {
		return sync::NativeWorld::load(p, o);
	}
	Op op;
	op.kind = OpKind::load;
	op.address = a;
	op.order = o;
	return c->submit(op);
}

void world_store(void* p, std::uint64_t v, Order o)
{
	auto a = reinterpret_cast<std::uintptr_t>(p);
	Checker* c = active_in_thread();
	if (c == nullptr || c->region_of(a) == nullptr) {
		return sync::NativeWorld::store(p, v, o);
	}
	Op op;
	op.kind = OpKind::store;
	op.address = a;
	op.value = v;
	op.order = o;
	c->submit(op);
}

std::uint64_t world_rmw(void* p, int kind, std::uint64_t v, Order o)
{
	Checker* c = active_in_thread();
	if (c == nullptr || c->region_of(reinterpret_cast<std::uintptr_t>(p)) == nullptr) {
		// `reset`, or memory that is not the model's: the hardware's
		std::uint64_t old;
		std::memcpy(&old, p, 8);
		std::uint64_t updated = kind == 1   ? v
		                        : kind == 2 ? std::max(old, v)
		                        : kind == 7 ? old | v
		                        : kind == 8 ? old & v
		                                    : old + v;
		std::memcpy(p, &updated, 8);
		return old;
	}
	Op op;
	op.kind = OpKind::rmw;
	op.address = reinterpret_cast<std::uintptr_t>(p);
	op.rmw = static_cast<std::uint8_t>(kind);
	op.value = v;
	op.order = o;
	return c->submit(op);
}

bool world_cas(void* p, std::uint64_t expect, std::uint64_t want, Order o)
{
	Checker* c = active_in_thread();
	if (c == nullptr || c->region_of(reinterpret_cast<std::uintptr_t>(p)) == nullptr) {
		return sync::NativeWorld::cas(p, expect, want, o);
	}
	Op op;
	op.kind = OpKind::rmw;
	op.address = reinterpret_cast<std::uintptr_t>(p);
	op.rmw = 11;
	op.value = want;
	op.expect = expect;
	op.order = o;
	return c->submit(op) == expect;
}

bool world_cas32(std::uint32_t* p, std::uint32_t expect, std::uint32_t want, Order o)
{
	const auto a = reinterpret_cast<std::uintptr_t>(p);
	Checker* c = active_in_thread();
	if (c == nullptr || c->region_of(a) == nullptr) {
		return sync::NativeWorld::cas32(p, expect, want, o);
	}
	const bool high = (a & 4) != 0;
	Op op;
	op.kind = OpKind::rmw;
	op.address = a & ~std::uintptr_t{7};
	op.rmw = high ? 13 : 12;
	op.value = want;
	op.expect = expect;
	op.order = o;
	return static_cast<std::uint32_t>(c->submit(op) >> (high ? 32U : 0U)) == expect;
}

// 32-bit accesses (sync::World32): a load of the word, a lane taken; writes as above.
std::uint32_t world_load32(const std::uint32_t* p, Order o)
{
	auto a = reinterpret_cast<std::uintptr_t>(p);
	Checker* c = active_in_thread();
	if (c == nullptr || c->region_of(a) == nullptr) {
		return sync::NativeWorld::load32(p, o);
	}
	const std::uint64_t w = world_load(reinterpret_cast<const void*>(a & ~std::uintptr_t{7}), o);
	return static_cast<std::uint32_t>(w >> ((a & 4) * 8));
}

std::uint32_t world_rmw32(std::uint32_t* p, int kind, std::uint32_t v, Order o)
{
	auto a = reinterpret_cast<std::uintptr_t>(p);
	Checker* c = active_in_thread();
	if (c == nullptr || c->region_of(a) == nullptr) {
		if (kind == 0) {
			return sync::NativeWorld::fetch_add32(p, v, o);
		}
		if (kind == 2) {
			return sync::NativeWorld::fetch_or32(p, v, o);
		}
		const std::uint32_t old = sync::NativeWorld::load32(p, Order::relaxed);
		sync::NativeWorld::store32(p, v, o);
		return old;
	}
	const bool high = (a & 4) != 0;
	const std::uint64_t old = world_rmw(reinterpret_cast<void*>(a & ~std::uintptr_t{7}),
	                                    (kind == 0   ? 3
	                                     : kind == 1 ? 5
	                                                 : 9) +
	                                        (high ? 1 : 0),
	                                    v, o);
	return static_cast<std::uint32_t>(old >> (high ? 32U : 0U));
}

void world_fence(Order o)
{
	Checker* c = active_in_thread();
	if (c == nullptr) {
		return;
	}
	if (o == Order::relaxed) {
		c->fail("a relaxed fence orders nothing");
		return;
	}
	Op op;
	op.kind = OpKind::fence;
	op.order = o;
	c->submit(op);
}

void world_lock(void* p, Order o)
{
	Checker* c = active_in_thread();
	if (c == nullptr || c->region_of(reinterpret_cast<std::uintptr_t>(p)) == nullptr) {
		sync::NativeWorld::lock(p); // `reset`, or a lock that is not the model's
		return;
	}
	Op op;
	op.kind = OpKind::lock;
	op.address = reinterpret_cast<std::uintptr_t>(p);
	op.order = o;
	c->submit(op);
}

// One load or store per word on the shared side, so each word is its own scheduling point and
// may be stale on its own. Plain regions take plain accesses (§4.3).
void world_copy(void* to, const void* from, std::size_t n)
{
	Checker* c = active_in_thread();
	if (c == nullptr) {
		std::memcpy(to, from, n);
		return;
	}
	if (n % 8 != 0) {
		c->fail("copy of a partial word");
		return;
	}
	for (std::size_t off = 0; off < n; off += 8) {
		auto src = reinterpret_cast<std::uintptr_t>(from) + off;
		auto dst = reinterpret_cast<std::uintptr_t>(to) + off;
		std::uint64_t value;
		if (const RegionInfo* r = c->region_of(src)) {
			Op op;
			op.kind = r->plain ? OpKind::plain_load : OpKind::load;
			op.address = src;
			op.order = Order::relaxed;
			value = c->submit(op);
		} else {
			std::memcpy(&value, reinterpret_cast<const void*>(src), 8);
		}
		if (const RegionInfo* r = c->region_of(dst)) {
			Op op;
			op.kind = r->plain ? OpKind::plain_store : OpKind::store;
			op.address = dst;
			op.value = value;
			op.order = Order::relaxed;
			c->submit(op);
		} else {
			std::memcpy(reinterpret_cast<void*>(dst), &value, 8);
		}
	}
}

void world_assert_failed(const char* file, int line, const char* what)
{
	Checker* c = active_in_thread();
	if (c == nullptr) {
		std::fprintf(stderr, "%s:%d: assertion failed: %s\n", file, line, what);
		std::abort();
	}
	c->fail(std::string("assertion failed: ") + what + " (" + file + ":" + std::to_string(line) +
	        ")");
	Op op;
	op.kind = OpKind::halt;
	for (;;) {
		c->submit(op); // never enabled: the execution ends as a violation
	}
}

} // namespace detail

} // namespace kaos::check
