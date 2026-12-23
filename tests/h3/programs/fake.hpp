// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the model device of the drivers' tests has, for its driver (fake.cpp), the board (the test)
// and the driver's clients (service_devices.cpp).
#pragma once

#include <cstdint>

namespace fake {

inline constexpr uint32_t kId = 0xFA4E;
inline constexpr uint64_t kFirstPage = 0x2000'0000; // each device has a page

enum Register : uint32_t { // bytes
	kIdAt = 0x00,
	kRunAt = 0x04,     // 1: it fills the memory at the address, again and again, until 0 is read
	kAddressAt = 0x08, // two words
	kLengthAt = 0x10,
	kCauseAt = 0x14, // read; a write of 1 ends it
	kNoteAt = 0x18,  // the test reads what the driver writes, in its order
	kLifeAt = 0x1C,  // adds one at each read: what a driver does at its n-th start or n-th call
	kStateAt = 0x40, // 16 words that stay: clocks that are on, and the levels of lines
};

enum : uint64_t { // a client's calls. The reply's first word is the status of what it did.
	kDie = 16,
	kSwitch = 17,   // 0: which clock of its own; 1: on
	kState = 18,    // 0: which word. Reply 1: it
	kPublish = 19,  // 0: index
	kWithdraw = 20, // 0: index
	kMemory = 21,   // 0: 1 for Shared. Reply 1: the Memory's flags; 2: who keeps the cache
	kRun = 22,      // the device fills some memory
	kHang = 23,
	kRate = 24,     // 0: which clock. Reply 1: Hz
	kWho = 25,      // Reply 1: start number; 2: the node's index
	kCard = 26,     // Reply 1: events; 2: the level it saw last
	kSetState = 27, // 0: which word; 1: its value
	// Of virtio.cpp's: reads 4096 bytes, 0: from which sector on. Reply 1: their hash.
	kRead = 28,
};

// FNV-1a.
inline constexpr uint64_t kHashStart = 0xcbf2'9ce4'8422'2325;
constexpr uint64_t hash(uint64_t h, uint8_t byte)
{
	return (h ^ byte) * 0x100'0000'01b3;
}

enum : uint32_t { kNoteStart = 1, kNoteStop = 2, kNoteOff = 3, kNoteReset = 4 };

} // namespace fake
