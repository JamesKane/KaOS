// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// libroot's table of threads (LLD-10.1 §3.3) under GenMC: chunks of one pair, so that every
// addition but the first makes a chunk.
//   SCENARIO  1 a thread is looked up while it goes and another takes its pair; 2 two threads are
//             added at once
//   FLAW      0 none; 1 the koid is not read again after the record
#define KAOS_ROOT_THREAD_PAIRS 1
#if defined(FLAW) && FLAW == 1
#define KAOS_ROOT_FLAW_NO_RECHECK 1
#endif
#include "table.hpp"

#include <assert.h>
#include <pthread.h>

using kaos::root::ThreadTable;

namespace {

ThreadTable g_table;
ThreadTable::Chunk g_chunks[4];
int g_taken;
int g_records[3];

ThreadTable::Chunk* more()
{
	return &g_chunks[__atomic_fetch_add(&g_taken, 1, __ATOMIC_RELAXED)];
}
void* record(int n)
{
	return &g_records[n];
}

#if SCENARIO == 1
void* other(void*)
{
	g_table.remove(1);
	assert(g_table.add(2, record(2), more));
	return nullptr;
}
void* look(void*)
{
	void* const r = g_table.find(1);
	assert(r == nullptr || r == record(1));
	return nullptr;
}
#else
void* other(void*)
{
	assert(g_table.add(2, record(2), more));
	return nullptr;
}
void* look(void*)
{
	assert(g_table.add(1, record(1), more));
	return nullptr;
}
#endif

} // namespace

int main()
{
	assert(g_table.add(SCENARIO == 1 ? 1 : 3, record(SCENARIO == 1 ? 1 : 0), more));
	pthread_t a, b;
	pthread_create(&a, nullptr, other, nullptr);
	pthread_create(&b, nullptr, look, nullptr);
	pthread_join(a, nullptr);
	pthread_join(b, nullptr);
	assert(g_table.find(2) == record(2));
	assert(g_table.find(1) == (SCENARIO == 1 ? nullptr : record(1)));
}
