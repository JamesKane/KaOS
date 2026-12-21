// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BootFacts as stable text, one fact per line, for the golden files of fdt_reader_test
// (LLD-01.6 §8). rng-seed bytes are left out (QEMU's change with every dump): only the length.
#pragma once

#include "facts/facts.hpp"

#include <string>

namespace kaos::test {

std::string dump_facts(const boot::BootFacts& f, boot::ParseResult r);
std::string ext_list(boot::ExtSet s);

}  // namespace kaos::test
