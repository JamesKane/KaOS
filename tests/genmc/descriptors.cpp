// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// libroot's table of descriptors (LLD-10.1 §3.1, §8 `fd.race`) under GenMC.
//   SCENARIO  1 a number is closed while another thread uses it; 2 two threads put a file at one
//             number at once
//   FLAW      0 none; 1 the reference is taken after the lock is dropped
#define KAOS_ROOT_FD_ENTRIES 2
#if defined(FLAW) && FLAW == 1
#define KAOS_ROOT_FLAW_LATE_REFERENCE 1
#endif
#include "fd/table.hpp"

#include <assert.h>
#include <pthread.h>

namespace {

struct File {
	uint32_t refs;
	int contents; // not atomic: whoever closes the file writes it, whoever uses it reads it
	int closed;
};
class Hold
{
  public:
	explicit Hold(pthread_mutex_t& lock) : lock_(lock) { pthread_mutex_lock(&lock_); }
	~Hold() { pthread_mutex_unlock(&lock_); }

  private:
	pthread_mutex_t& lock_;
};
using Table = kaos::root::FdTable<File, pthread_mutex_t, Hold, 2>;

constinit Table g_table; // as libroot has it: used before any constructor has run
Table::Chunk g_chunk;
File g_files[3];

Table::Chunk* more()
{
	return &g_chunk;
}
void drop(File* file)
{
	if (file != nullptr && Table::drop(*file)) {
		file->contents = 0;
		file->closed++;
	}
}

#if SCENARIO == 1
void* one(void*)
{
	drop(g_table.remove(0));
	return nullptr;
}
void* two(void*)
{
	File* const file = g_table.find(0);
	if (file != nullptr) {
		assert(file->contents == 7);
		drop(file);
	}
	return nullptr;
}
#else
void* put(File* file)
{
	File* was = nullptr;
	assert(g_table.put(0, file, 0, was, more) == 0);
	drop(was);
	return nullptr;
}
void* one(void*)
{
	return put(&g_files[1]);
}
void* two(void*)
{
	return put(&g_files[2]);
}
#endif

} // namespace

int main()
{
	for (File& f : g_files) {
		f.refs = 1;
		f.contents = 7;
	}
	assert(g_table.add(&g_files[0], 0, 0, more) == 0);
	pthread_t a, b;
	pthread_create(&a, nullptr, one, nullptr);
	pthread_create(&b, nullptr, two, nullptr);
	pthread_join(a, nullptr);
	pthread_join(b, nullptr);
	assert(g_files[0].closed == 1);
	assert(g_files[1].closed + g_files[2].closed == (SCENARIO == 1 ? 0 : 1));
}
