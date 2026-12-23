// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/loader/client.hpp>

namespace kaos::loader {

const char* error_text(uint32_t error)
{
	switch (error) {
	case 0:
		return "no error";
	case KAOS_LOADER_NO_VOLUME:
	case KAOS_LOADER_NO_FILE:
		return "no such file";
	case KAOS_LOADER_NO_RIGHTS:
		return "it may not be executed";
	case KAOS_LOADER_NOT_AN_IMAGE:
		return "not an image KaOS can load";
	case KAOS_LOADER_NEEDS_ISA:
		return "it needs a processor extension this computer lacks";
	case KAOS_LOADER_NEEDS_ABI:
		return "it was built for another version of KaOS";
	case KAOS_LOADER_BAD_DIGEST:
		return "it is damaged";
	case KAOS_LOADER_IO:
		return "it cannot be read";
	case KAOS_LOADER_CHANGING:
		return "it is being changed";
	case KAOS_LOADER_BUSY:
		return "the loader is busy";
	case KAOS_LOADER_LIMIT:
		return "too many images are loaded";
	case KAOS_LOADER_NO_MEMORY:
		return "not enough memory";
	default:
		return "the loader's answer makes no sense";
	}
}

} // namespace kaos::loader
