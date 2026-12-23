// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#pragma once

#include <span>

namespace kaos::image {

// `mkimage script` and `mkimage card` (LLD-12.3 §4.4): what follows the command's name. They return
// the exit code: 0 done, 1 refused, 2 bad usage.
int script_command(std::span<char*> args);
int card_command(std::span<char*> args);

} // namespace kaos::image
