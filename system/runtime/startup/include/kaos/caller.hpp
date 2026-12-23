// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a library below libroot has to be told of the thread that calls it.
#pragma once

#include <kaos/abi/support.h>

namespace kaos {

struct Caller {
	uint64_t* words = nullptr; // the calling thread's message page
	const kaos_support_page* support = nullptr;
};

} // namespace kaos
