// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// In place of service_files.cpp, where the program must not need libc++: most boot images of the
// QEMU tests do not carry it.
#include "service.hpp"

namespace scenario {

const Scenario kFileScenarios[] = {{nullptr, nullptr}};

} // namespace scenario
