// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors

#include "fingerprint_set.hpp"

namespace kaos::check {

FingerprintSet::FingerprintSet() : slots_(1u << 16, Fingerprint{0, 0}), mask_((1u << 16) - 1) {}

bool FingerprintSet::insert(Fingerprint f) {
    if ((count_ + 1) * 10 > slots_.size() * 7) grow();
    for (std::size_t i = f.a & mask_;; i = (i + 1) & mask_) {
        Fingerprint& s = slots_[i];
        if (s.b == 0) {
            s = f;
            ++count_;
            return true;
        }
        if (s.a == f.a && s.b == f.b) return false;
    }
}

void FingerprintSet::grow() {
    std::vector<Fingerprint> old;
    old.swap(slots_);
    slots_.assign(old.size() * 2, Fingerprint{0, 0});
    mask_ = slots_.size() - 1;
    for (const Fingerprint& f : old) {
        if (f.b == 0) continue;
        for (std::size_t i = f.a & mask_;; i = (i + 1) & mask_) {
            if (slots_[i].b == 0) {
                slots_[i] = f;
                break;
            }
        }
    }
}

}  // namespace kaos::check
