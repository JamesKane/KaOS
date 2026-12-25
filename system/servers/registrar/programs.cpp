// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "programs.hpp"

#include <algorithm>
#include <tuple>

namespace kaos::registrar {

std::vector<const Candidate*> choose(std::string_view signature,
                                     const std::vector<Candidate>& candidates)
{
	std::vector<const Candidate*> out;
	for (const Candidate& c : candidates) {
		if (!signature.empty() && c.signature == signature && !c.in_trash) {
			out.push_back(&c);
		}
	}
	std::ranges::sort(out, [](const Candidate* a, const Candidate* b) {
#ifdef KAOS_REGISTRAR_FLAW_VERSION
		return std::tie(b->version, a->place, a->path) < std::tie(a->version, b->place, b->path);
#else
		return std::tie(a->place, b->version, a->path) < std::tie(b->place, a->version, b->path);
#endif
	});
	return out;
}

} // namespace kaos::registrar
