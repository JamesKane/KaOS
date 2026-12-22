// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The boot image in the kernel (LLD-01.7 §4.1).
#pragma once

#include "facts/facts.hpp"

namespace kaos::crucible {

// Steps 1 to 4: checks the header of the image firmware loaded and prints a line about it. A bad
// image is a panic. With none this does nothing: whoever starts the first program needs one.
void boot_image_check(const boot::BootFacts& f);

} // namespace kaos::crucible
