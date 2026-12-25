// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Starting a program (LLD-10.3 §4.1).
#pragma once

#include "../root.hpp"

#include <sys/types.h>

namespace kaos::root {

struct FileAction {
	enum class What : uint8_t { Open, Duplicate, Close, ChangeDirectory, ToDirectoryOf };
	FileAction* next;
	What what;
	int fd, to; // Duplicate: from `fd` to `to`
	int flags;
	unsigned mode;
	char path[]; // with a NUL
};

struct SpawnOptions {
	const FileAction* actions = nullptr; // done in their order
	bool search = false;                 // posix_spawnp()
	bool own_group = false;              // `group`: 0 is a new one, with the child as its first
	bool own_session = false;
	int32_t priority = -1;   // the first thread's; -1: as here, at most 19
	bool controller = false; // of the terminal that it gets
	int64_t group = 0;
	uint64_t mask = 0;     // the child's signal mask,
	uint64_t defaults = 0; // and what is not ignored there though it is here
};

// An errno value. The child's pid goes into `out`, which may be null.
int spawn(const SpawnOptions& options, const char* path, char* const argv[], char* const envp[],
          pid_t* out);

} // namespace kaos::root
