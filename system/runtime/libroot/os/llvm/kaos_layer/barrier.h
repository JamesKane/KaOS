// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// pthread_barrier_t's inside (LLD-10.1 §4.2).
#ifndef KAOS_LAYER_BARRIER_H
#define KAOS_LAYER_BARRIER_H

#include "futex_utils.h"
#include "hdr/types/pthread_barrier_t.h"
#include "include/llvm-libc-types/pthread_barrierattr_t.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

class Barrier
{
  public:
	static int init(Barrier* barrier, const pthread_barrierattr_t* attributes, unsigned count);
	static int destroy(Barrier* barrier);
	int wait();

  private:
	cpp::Atomic<uint64_t> fArrivals;
	uint32_t fCount;
	Futex fEnded;  // rounds
	Futex fInside; // threads that have not left wait(): destroy() waits for them
};

static_assert(sizeof(Barrier) <= sizeof(pthread_barrier_t));
static_assert(alignof(Barrier) <= alignof(pthread_barrier_t));

} // namespace LIBC_NAMESPACE_DECL

#endif // KAOS_LAYER_BARRIER_H
