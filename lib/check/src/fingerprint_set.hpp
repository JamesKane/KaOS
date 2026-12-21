// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The visited set (LLD-02.8 §3.3): open addressing over 128-bit fingerprints, linear probing,
// load factor at most 0.7, grown by doubling. 16 bytes per state.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace kaos::check {

struct Fingerprint {
    std::uint64_t a;
    std::uint64_t b;  // never 0: {_, 0} marks an empty slot
};

class FingerprintSet {
public:
    FingerprintSet();
    // True if `f` was not in the set (and is now).
    bool insert(Fingerprint f);
    std::uint64_t size() const { return count_; }

private:
    void grow();
    std::vector<Fingerprint> slots_;
    std::uint64_t count_ = 0;
    std::size_t mask_ = 0;
};

}  // namespace kaos::check
