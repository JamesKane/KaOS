// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A scenario executable's cases (LLD-02.8 §5.4, §8): each case runs one model and states what
// must happen. `pass` must pass; `flaw` must FAIL and for the expected reason (a substring of
// the failure), so a flaw caught for the wrong reason fails; `gap` is a known gap of the model
// (load buffering) that must still pass, so a change in the model is noticed.
#pragma once

#include <cstdio>
#include <cstring>
#include <functional>
#include <span>
#include <string>
#include <string_view>

#include "kaos/check/checker.hpp"

namespace kaos::model {

using check::Result;

struct Case {
    const char* name;
    enum class Expect { pass, flaw, gap } expect;
    std::function<Result()> run;
    const char* because = nullptr;  // flaw: a substring the failure must contain
    bool need_finals = false;       // pass: at least one passing final state must exist
};

inline bool verdict(const Case& c, const Result& r, std::string& why) {
    switch (c.expect) {
        case Case::Expect::pass:
            if (!r.ok) { why = "expected to pass"; return false; }
            if (c.need_finals && r.finals == 0) { why = "passed with no final state"; return false; }
            return true;
        case Case::Expect::gap:
            if (!r.ok) { why = "a KNOWN GAP is now caught: the model changed; update RESULTS.md"; return false; }
            return true;
        case Case::Expect::flaw:
            if (r.ok) { why = "the flaw was NOT caught"; return false; }
            if (c.because && r.failure.find(c.because) == std::string::npos) {
                why = std::string("caught, but not as '") + c.because + "'";
                return false;
            }
            return true;
    }
    return false;
}

// `<exe>` runs every case; `<exe> name...` runs those; `<exe> --list` prints the names.
// The exit status is the number of cases that did not meet their expectation.
inline int run_cases(int argc, char** argv, std::span<const Case> cases) {
    if (argc > 1 && std::strcmp(argv[1], "--list") == 0) {
        for (const Case& c : cases) std::printf("%s\n", c.name);
        return 0;
    }
    int failed = 0, ran = 0;
    for (const Case& c : cases) {
        if (argc > 1) {
            bool wanted = false;
            for (int k = 1; k < argc; ++k) wanted |= std::strcmp(argv[k], c.name) == 0;
            if (!wanted) continue;
        }
        ++ran;
        Result r = c.run();
        check::print_result_line(c.name, r);
        std::string why;
        bool met = verdict(c, r, why);
        const char* kind = c.expect == Case::Expect::pass ? "pass" : c.expect == Case::Expect::flaw ? "flaw" : "gap";
        std::printf("CASE %s expect=%s %s\n", c.name, kind, met ? "OK" : "NOT MET");
        if (c.expect != Case::Expect::pass && !r.ok) {
            auto nl = r.failure.find('\n');
            std::printf("  caught: %s\n", r.failure.substr(0, nl).c_str());
        }
        if (!met) {
            std::printf("  %s\n", why.c_str());
            if (!r.failure.empty()) std::printf("%s\n", r.failure.c_str());
            ++failed;
        }
        std::fflush(stdout);
    }
    if (argc > 1 && ran == 0) {
        std::fprintf(stderr, "no case named %s\n", argv[1]);
        return 1;
    }
    return failed;
}

}  // namespace kaos::model
