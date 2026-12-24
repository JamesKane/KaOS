// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Waiting for loopers: the records, what is said about a cycle, and in debug builds the order in
// which a thread takes loopers' locks (LLD-04.3 §4.7, §4.8).
#include "core.hpp"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <map>
#include <set>
#include <string>

namespace BPrivate {

namespace {

#ifdef KAOS_BE_FLAW_WAIT
constinit WaitTable<KitWorld, {.KAOS_BE_FLAW_WAIT = true}> g_waits;
#else
constinit WaitTable<KitWorld> g_waits;
#endif

// "'window' waits for ..." for each of them. Under the table's lock.
void describe(const WaitCycle& cycle, char* to, size_t size)
{
	std::string text = "loopers wait for each other:";
	for (const WaitRecord* r = cycle.first; r != nullptr; r = r->via) {
		const char* const what = r->kind == WaitKind::lock    ? "the lock of"
		                         : r->kind == WaitKind::reply ? "an answer of"
		                                                      : "the end of";
		text += r == cycle.first ? " thread " : ", thread ";
		text += std::to_string(r->thread) + " waits for " + what + " '" +
		        static_cast<const LooperCore*>(r->looper)->name + "'";
	}
	(void)strlcpy(to, text.c_str(), size);
}

} // namespace

Waiting::Waiting(WaitKind kind, LooperCore& on, bool forever, uint32* slot, uint32 word)
    : record_{.kind = kind,
	          .forever = forever,
	          .word = word,
	          .on = &on.wait,
	          .slot = slot,
	          .thread = uint64(find_thread(nullptr)),
	          .looper = &on,
	          .next = nullptr,
	          .via = nullptr}
{
	char text[512];
	bool say = false;
	bool halt = false;
	g_waits.begin(record_, [&](const WaitCycle& cycle) {
		const bool hangs = cycle.forever && !cycle.reply;
		say = hangs || kDebug;
		halt = hangs && kDebug;
		if (say) {
			describe(cycle, text, sizeof text);
		}
	});
	if (say) {
		halt ? stop(text) : report(text);
	}
}
Waiting::~Waiting()
{
	g_waits.end(record_);
}

void wait_for_end(LooperCore& core)
{
	const Waiting record(WaitKind::end, core, true);
	while (__atomic_load_n(&core.ended, __ATOMIC_ACQUIRE) == 0) {
		(void)word_wait(&core.ended, 0, kForEver);
	}
}

// ---- The order of locks -------------------------------------------------------------------------

namespace {

struct Held {
	const LooperCore* core;
	const void* where;
};
struct Edge {
	const void* first;
	const void* second;
};
// By the cores' serial numbers, which are not used again.
struct Orders {
	benaphore lock = BENAPHORE_INITIALIZER;
	std::map<uint64, std::map<uint64, Edge>> from;
	std::map<uint64, std::string> names;
	std::set<const void*> sends; // places that were reported
};
Orders& orders()
{
	static auto* const all = new Orders;
	return *all;
}
std::vector<Held>& held()
{
	static thread_local std::vector<Held> mine;
	return mine;
}

// Whether `from` leads to `to`; `last` is the edge that comes in there.
bool leads(const Orders& o, uint64 from, uint64 to, Edge& last)
{
	std::set<uint64> seen{from};
	std::deque<uint64> next{from};
	while (!next.empty()) {
		const auto at = o.from.find(next.front());
		next.pop_front();
		if (at == o.from.end()) {
			continue;
		}
		for (const auto& [there, edge] : at->second) {
			if (there == to) {
				last = edge;
				return true;
			}
			if (seen.insert(there).second) {
				next.push_back(there);
			}
		}
	}
	return false;
}

} // namespace

void order_locked(const LooperCore& core, bool forever, const void* caller)
{
	std::vector<Held>& mine = held();
	std::string text;
	{
		Orders& o = orders();
		const BenaphoreGuard hold(o.lock);
		for (const Held& h : mine) {
			if (!forever && !kLooperFlaws.all_edges) {
				break; // it could not have hung
			}
			auto& edges = o.from[h.core->serial];
			if (edges.contains(core.serial)) {
				continue;
			}
			Edge back{};
			if (leads(o, core.serial, h.core->serial, back)) {
				char line[400];
				(void)std::snprintf(line, sizeof line,
				                    "loopers are locked in two orders: '%s' (at %p) then '%s' (at "
				                    "%p), and elsewhere the other way (at %p, %p)",
				                    h.core->name, h.where, core.name, caller, back.first,
				                    back.second);
				text = line;
			}
			edges[core.serial] = {.first = h.where, .second = caller}; // reported once
		}
	}
	mine.push_back({.core = &core, .where = caller});
	if (!text.empty()) {
		report(text.c_str());
	}
}
void order_unlocked(const LooperCore& core)
{
	std::erase_if(held(), [&](const Held& h) { return h.core == &core; });
}
void order_gone(const LooperCore& core)
{
	Orders& o = orders();
	const BenaphoreGuard hold(o.lock);
	o.from.erase(core.serial);
	for (auto& [from, edges] : o.from) {
		edges.erase(core.serial);
	}
}
void order_sync_send(const LooperCore& to)
{
	for (const Held& h : held()) {
		if (uint64(find_thread(nullptr)) == h.core->wait.thread) {
			continue; // its own looper, in a handler
		}
		{
			Orders& o = orders();
			const BenaphoreGuard hold(o.lock);
			if (!o.sends.insert(h.where).second) {
				continue;
			}
		}
		char line[200];
		(void)std::snprintf(line, sizeof line,
		                    "a thread waits for an answer of '%s' while it has locked '%s' (at %p)",
		                    to.name, h.core->name, h.where);
		report(line);
	}
}

} // namespace BPrivate
