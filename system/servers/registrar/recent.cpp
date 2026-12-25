// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "recent.hpp"

#include <algorithm>

namespace kaos::registrar {

namespace {

constexpr uint32 kFileWhat = 'RGrc';

bool of_type(const std::string& type, const std::string& wanted)
{
	return type == wanted ||
	       (wanted.find('/') == std::string::npos && type.size() > wanted.size() &&
	        type.starts_with(wanted) && type[wanted.size()] == '/');
}

} // namespace

void Recents::add(int32 kind, Recent&& entry)
{
	if (kind < 0 || kind >= kRecentKinds) {
		return;
	}
	std::vector<Recent>& all = kinds_[kind];
	std::erase_if(
	    all, [&](const Recent& r) { return r.path == entry.path && r.folder == entry.folder; });
	all.insert(all.begin(), std::move(entry));
	if (all.size() > kRecentMax) {
		// A program that adds many loses its own old ones, and not everybody else's.
		const std::string& folder = all.front().folder;
		const size_t own = size_t(std::ranges::count(all, folder, &Recent::folder));
		auto last = all.end() - 1;
#ifndef KAOS_REGISTRAR_FLAW_PUSH_OUT
		if (own > kRecentMax / 4) {
			while (last->folder != folder) {
				--last;
			}
		}
#else
		(void)own;
#endif
		all.erase(last);
	}
}

std::vector<Recent> Recents::list(int32 kind, const Wanted& wanted) const
{
	std::vector<Recent> out;
	if (kind < 0 || kind >= kRecentKinds) {
		return out;
	}
	for (const Recent& r : kinds_[kind]) {
#ifndef KAOS_REGISTRAR_FLAW_ANY_RECENT
		if (wanted.folder != nullptr && r.folder != *wanted.folder) {
			continue;
		}
#endif
		if ((!wanted.signature.empty() && r.signature != wanted.signature) ||
		    (!wanted.types.empty() && std::ranges::none_of(wanted.types, [&](const auto& t) {
			    return of_type(r.type, t);
		    }))) {
			continue;
		}
		if (std::ranges::none_of(out, [&](const Recent& o) { return o.path == r.path; })) {
			out.push_back(r);
		}
	}
	return out;
}

status_t Recents::to(BMessage& file) const
{
	file = BMessage(kFileWhat);
	(void)file.AddInt32("version", 1);
	for (int32 kind = 0; kind < kRecentKinds; kind++) {
		for (const Recent& r : kinds_[kind]) {
			BMessage m;
			if (m.AddInt32("kind", kind) != B_OK || m.AddString("path", r.path.c_str()) != B_OK ||
			    m.AddInt64("node", r.node) != B_OK || m.AddInt64("made", r.made) != B_OK ||
			    m.AddString("folder", r.folder.c_str()) != B_OK ||
			    m.AddString("signature", r.signature.c_str()) != B_OK ||
			    m.AddString("type", r.type.c_str()) != B_OK ||
			    m.AddUInt32("rights", r.rights) != B_OK || file.AddMessage("entry", &m) != B_OK) {
				return B_NO_MEMORY;
			}
		}
	}
	return B_OK;
}

bool Recents::from(const BMessage& file)
{
	for (auto& all : kinds_) {
		all.clear();
	}
	if (file.what != kFileWhat || file.GetInt32("version", 0) != 1) {
		return false;
	}
	BMessage m;
	for (int32 i = 0; file.FindMessage("entry", i, &m) == B_OK; i++) {
		const int32 kind = m.GetInt32("kind", -1);
		Recent r{.path = m.GetString("path", ""),
		         .node = m.GetInt64("node", 0),
		         .made = m.GetInt64("made", 0),
		         .folder = m.GetString("folder", ""),
		         .signature = m.GetString("signature", ""),
		         .type = m.GetString("type", ""),
		         .rights = m.GetUInt32("rights", 0)};
		if (kind < 0 || kind >= kRecentKinds || !r.path.starts_with('/') ||
		    kinds_[kind].size() >= kRecentMax) {
			for (auto& all : kinds_) {
				all.clear();
			}
			return false;
		}
		kinds_[kind].push_back(std::move(r));
	}
	return true;
}

} // namespace kaos::registrar
