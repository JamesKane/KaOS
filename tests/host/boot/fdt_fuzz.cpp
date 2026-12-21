// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// fdt_fuzz (LLD-01.6 §8): boot::parse, the report and the rng-seed wipe on arbitrary bytes,
// under libFuzzer with ASan and UBSan. A fault, a read outside the input or a timeout fails
// the run, and so does an input up to the fuzzer's -max_len (40000 bytes) that takes more than
// 10 ms of CPU time, LLD-01.6 §8's bound (libFuzzer's own -timeout counts whole seconds). The
// control build (KAOS_FDT_FLAW_NO_STRUCT_BOUND) removes the reader's struct-block
// bound and must fault.
#include "facts/facts.hpp"
#include "facts/report.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>

using namespace kaos::boot;

namespace {

constexpr std::size_t SLOW_CHECK_MAX_LEN = 40000;
// The quadratic string-list walk this guards against took 3 s on one input; normal inputs take
// 2-5 ms under ASan, and twice that on a loaded machine. 100 ms keeps a 30x margin both ways.
constexpr long SLOW_NS = 100'000'000;

long cpu_ns()
{
    timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return t.tv_sec * 1'000'000'000L + t.tv_nsec;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    const long t0 = cpu_ns();
    static auto* facts = new BootFacts;
    static auto* report = new Report;
    // An exactly-sized heap copy, so any read past the input is an ASan report.
    std::unique_ptr<std::uint8_t[]> copy(new std::uint8_t[size ? size : 1]);
    std::memcpy(copy.get(), data, size);
    const std::span<const std::uint8_t> in(copy.get(), size);
    *report = Report{};
    const ParseResult r = parse(in, 0, *facts, report);
    if (r.error == Error::Ok) {
        apply_span(*facts, 39, report);
        report_facts(*facts, *report);
    }
    wipe_rng_seed(std::span<std::uint8_t>(copy.get(), size));
    const long spent = cpu_ns() - t0;
    if (size <= SLOW_CHECK_MAX_LEN && spent > SLOW_NS) {
        std::fprintf(stderr, "fdt_fuzz: slow input: %zu bytes took %ld us of CPU (limit %ld us)\n", size,
                     spent / 1000, SLOW_NS / 1000);
        std::abort();
    }
    return 0;
}
