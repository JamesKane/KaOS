// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The memory order a lib/ algorithm names on each shared access (LLD-02.8 §2). The numbering
// matches Athanor's `Order.raw`, so ported scenario logs read the same.
#pragma once

#include <cstdint>

namespace kaos::sync {

enum class Order : std::uint8_t {
    relaxed = 0,
    acquire = 1,
    release = 2,
    seq_cst = 3,
    acq_rel = 4,  // read-modify-writes only
};

constexpr bool is_acquire(Order o) {
    return o == Order::acquire || o == Order::acq_rel || o == Order::seq_cst;
}
constexpr bool is_release(Order o) {
    return o == Order::release || o == Order::acq_rel || o == Order::seq_cst;
}

constexpr const char* order_name(Order o) {
    switch (o) {
        case Order::relaxed: return "relaxed";
        case Order::acquire: return "acquire";
        case Order::release: return "release";
        case Order::seq_cst: return "seq_cst";
        case Order::acq_rel: return "acq_rel";
    }
    return "?";
}

}  // namespace kaos::sync
