// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The hosted ktest runner (LLD-12.6 §4.7): main() for a host test executable. It walks the
// kaos_ktest section and prints the §3.4 lines; the exit status is the number of failed cases
// (capped at 125).
//   --list                 one `suite/name` per line
//   --suite <glob>         only matching suites       --case <glob>  only matching names
//   --seed <n>             Context::seed               --repeat <n>   run each case n times
#include <kaos/ktest/ktest.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fnmatch.h>

extern "C" const kaos::ktest::Case __start_kaos_ktest[];
extern "C" const kaos::ktest::Case __stop_kaos_ktest[];

namespace {

bool matches(const char* glob, const char* s)
{
    return glob == nullptr || fnmatch(glob, s, 0) == 0;
}

int usage()
{
    std::fprintf(stderr, "usage: [--list] [--suite <glob>] [--case <glob>] [--seed <n>] [--repeat <n>]\n");
    return 2;
}

}  // namespace

int main(int argc, char** argv)
{
    const char* suite = nullptr;
    const char* name = nullptr;
    bool list = false;
    unsigned long long seed = 0;
    unsigned long repeat = 1;
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        const bool has = i + 1 < argc;
        if (std::strcmp(a, "--list") == 0)
            list = true;
        else if (std::strcmp(a, "--suite") == 0 && has)
            suite = argv[++i];
        else if (std::strcmp(a, "--case") == 0 && has)
            name = argv[++i];
        else if (std::strcmp(a, "--seed") == 0 && has)
            seed = std::strtoull(argv[++i], nullptr, 0);
        else if (std::strcmp(a, "--repeat") == 0 && has)
            repeat = std::strtoul(argv[++i], nullptr, 0);
        else
            return usage();
    }

    unsigned pass = 0, fail = 0, skip = 0;
    for (const kaos::ktest::Case* c = __start_kaos_ktest; c < __stop_kaos_ktest; ++c) {
        if (!matches(suite, c->suite) || !matches(name, c->name))
            continue;
        if (list) {
            std::printf("%s/%s\n", c->suite, c->name);
            continue;
        }
        for (unsigned long r = 0; r < repeat; ++r) {
            kaos::ktest::Context ctx;
            ctx.seed = seed + r;
            const auto t0 = std::chrono::steady_clock::now();
            c->fn(ctx);
            const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - t0).count();
            if (ctx.failed()) {
                ++fail;
                std::printf("KTEST %s/%s FAIL %s:%d %s", c->suite, c->name, ctx.file(), ctx.line(),
                            ctx.text());
                if (ctx.failures() > 1)
                    std::printf(" (+%u more)", ctx.failures() - 1);
                std::printf("\n");
            } else if (ctx.skipped()) {
                ++skip;
                std::printf("KTEST %s/%s SKIP %s\n", c->suite, c->name, ctx.skipped());
            } else {
                ++pass;
                std::printf("KTEST %s/%s PASS %lld\n", c->suite, c->name, static_cast<long long>(ns));
            }
            std::fflush(stdout);
        }
    }
    if (list)
        return 0;
    std::printf("KTEST-END %s pass=%u fail=%u skip=%u\n", argc > 0 ? argv[0] : "host", pass, fail, skip);
    if (pass + fail + skip == 0) {
        std::fprintf(stderr, "ktest: no case matched\n");
        return 1;
    }
    return fail > 125 ? 125 : static_cast<int>(fail);
}
