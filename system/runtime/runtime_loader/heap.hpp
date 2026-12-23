// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The loader's own memory (LLD-10.5 §4.6): it cannot use malloc, whose thread-local state it makes.
// Sizes are powers of two with a list of free pieces each, cut from runs of pages; a piece is
// aligned to its size, up to a page. Above that, pages. Used under the Table lock.
#pragma once

#include "system.hpp"

namespace kaos::rld {

class Heap
{
  public:
	void* allocate(uint64_t size, uint64_t align = 16);
	void free(void* at, uint64_t size, uint64_t align = 16);
	uint64_t in_use() const { return in_use_; } // for tests: bytes, as rounded

	template <class T> T* make(uint64_t count = 1)
	{
		return static_cast<T*>(allocate(count * sizeof(T), alignof(T)));
	}

  private:
	static constexpr uint32_t kSmallest = 5, kLargest = 12; // 32 bytes to a page
	static constexpr uint64_t kRunPages = 16;
	struct Piece {
		Piece* next;
	};
	static uint32_t size_class(uint64_t size, uint64_t align);

	Piece* free_[kLargest + 1]{};
	uint64_t in_use_ = 0;
};

} // namespace kaos::rld
