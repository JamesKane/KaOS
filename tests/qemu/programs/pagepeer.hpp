// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the pager (pager.cpp) and its clients (pagepeer.cpp) know of each other.
#pragma once

#include "p1.hpp"

#if !defined(__riscv)
#include <kaos/syshost/area.hpp>
#endif

namespace p1 {

#if defined(__riscv)
constexpr u64 kPagedVa = 0x5000'0000;
#else // in the host's window (LLD-12.2)
constexpr u64 kPagedVa = kaos::syshost::kWindowBase + 0x5000'0000;
#endif
constexpr u64 kServed = 64;  // pages the pager has; the one after them it refuses
constexpr u32 kFirstOwn = 8; // word kFirstOwn + n of each page is client n's to write
enum PeerWord : u32 { kDone, kWho, kWhat }; // start words: whom to call at the end, and what to be
enum What : u64 { kReader, kRefusedOne };

constexpr u64 content(u64 page, u64 word)
{
	return (page << 16 | word) * 0x9E37'79B9'7F4A'7C15;
}
inline volatile u64* paged(u64 page)
{
	return reinterpret_cast<volatile u64*>(kPagedVa + page * kPage);
}

} // namespace p1
