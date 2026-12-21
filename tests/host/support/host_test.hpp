// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// KAOS_HOST_TEST (LLD-01.8 §5.2): a ktest case on a Crucible-Host machine. It builds the machine
// from the builder expression, runs the body with `m`, runs the automatic checks, and fails the
// case if any reported, printing the failures, the seed and the last 200 records.
#pragma once

#include <cstdio>

#include <crucible/host/machine.hpp>
#include <kaos/ktest/ktest.hpp>

#define KAOS_HOST_TEST(suite, name, builder_expr)                                                     \
    static void kaos_host_body_##suite##_##name(::kaos::crucible::host::HostMachine& m,               \
                                                ::kaos::ktest::Context& kt_);                         \
    KTEST_CASE(suite, name)                                                                           \
    {                                                                                                 \
        auto machine_ = (builder_expr).build();                                                       \
        kaos_host_body_##suite##_##name(*machine_, kt_);                                              \
        machine_->detach_hooks();                                                                     \
        machine_->run_checks();                                                                       \
        if (!machine_->failures().empty()) {                                                          \
            std::fprintf(stderr, "Crucible-Host checks failed in %s/%s:\n%s", #suite, #name,          \
                         machine_->report().c_str());                                                 \
            kt_.fail(__FILE__, __LINE__, "Crucible-Host checks failed");                              \
        }                                                                                             \
    }                                                                                                 \
    static void kaos_host_body_##suite##_##name([[maybe_unused]] ::kaos::crucible::host::HostMachine& m, \
                                                [[maybe_unused]] ::kaos::ktest::Context& kt_)
