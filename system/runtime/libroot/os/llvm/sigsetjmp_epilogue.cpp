// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors

#include "src/setjmp/sigsetjmp_epilogue.h"

#include "hdr/signal_macros.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

extern "C" int pthread_sigmask(int how, const sigset_t* set, sigset_t* old);

namespace LIBC_NAMESPACE_DECL {

// Called twice for one sigsetjmp: with 0 to save the mask, and after siglongjmp to restore it.
[[gnu::returns_twice]] int sigsetjmp_epilogue(sigjmp_buf buffer, int result)
{
	pthread_sigmask(SIG_SETMASK, result != 0 ? &buffer->sigmask : nullptr,
	                result != 0 ? nullptr : &buffer->sigmask);
	return result;
}

} // namespace LIBC_NAMESPACE_DECL
