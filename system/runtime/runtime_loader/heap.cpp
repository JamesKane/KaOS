// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "heap.hpp"

namespace kaos::rld {

uint32_t Heap::size_class(uint64_t size, uint64_t align)
{
	uint32_t c = kSmallest;
	while ((uint64_t{1} << c) < size || (uint64_t{1} << c) < align) {
		c++;
	}
	return c;
}

void* Heap::allocate(uint64_t size, uint64_t align)
{
	const uint32_t c = size_class(size, align);
	if (c > kLargest) {
		const uint64_t pages = (size + sys::kPage - 1) / sys::kPage;
		void* const at = align > sys::kPage ? nullptr : sys::map_pages(pages);
		in_use_ += at != nullptr ? pages * sys::kPage : 0;
		return at;
	}
	const uint64_t piece = uint64_t{1} << c;
	if (free_[c] == nullptr) {
		auto* const run = static_cast<char*>(sys::map_pages(kRunPages));
		if (run == nullptr) {
			return nullptr;
		}
		for (uint64_t at = 0; at < kRunPages * sys::kPage; at += piece) {
			auto* const p = reinterpret_cast<Piece*>(run + at);
			p->next = free_[c];
			free_[c] = p;
		}
	}
	Piece* const p = free_[c];
	free_[c] = p->next;
	in_use_ += piece;
	__builtin_memset(p, 0, piece);
	return p;
}

void Heap::free(void* at, uint64_t size, uint64_t align)
{
	if (at == nullptr) {
		return;
	}
	const uint32_t c = size_class(size, align);
	if (c > kLargest) {
		const uint64_t pages = (size + sys::kPage - 1) / sys::kPage;
		in_use_ -= pages * sys::kPage;
		sys::unmap_pages(at, pages);
		return;
	}
	in_use_ -= uint64_t{1} << c;
	auto* const p = static_cast<Piece*>(at);
	p->next = free_[c];
	free_[c] = p;
}

} // namespace kaos::rld
