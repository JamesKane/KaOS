// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "mounts.hpp"

#include <algorithm>
#include <kaos/fs/protocol.h>
#include <string_view>

namespace kaos::registrar {

namespace {

using policy::Grant;

// EXPORT: what a program can read it can also put into a ref (HLD-06 §4.5), with no more rights.
constexpr uint32_t kRead =
    uint32_t{KAOS_FS_READ} | KAOS_FS_READ_ATTR | KAOS_FS_QUERY | KAOS_FS_WATCH | KAOS_FS_EXPORT;
constexpr uint32_t kRun = kRead | KAOS_FS_EXECUTE;
constexpr uint32_t kChange =
    uint32_t{KAOS_FS_WRITE} | KAOS_FS_WRITE_ATTR | KAOS_FS_CREATE | KAOS_FS_DELETE | KAOS_FS_RENAME;

constexpr struct {
	Grant need;
	const char* name;
} kFolders[] = {
    {Grant::Documents, "Documents"}, {Grant::Desktop, "Desktop"}, {Grant::Downloads, "Downloads"},
    {Grant::Pictures, "Pictures"},   {Grant::Music, "Music"},     {Grant::Video, "Video"},
};

// The directory right under /apps that the program lies in; empty: it lies in none.
std::string own_directory(const Seen& p)
{
	constexpr std::string_view kApps = "/apps/";
	if (p.place != policy::Place::Apps || !p.path.starts_with(kApps)) {
		return {};
	}
	const size_t end = p.path.find('/', kApps.size());
	return end == std::string::npos ? std::string() : p.path.substr(0, end);
}

} // namespace

std::vector<Mount> mounts_for(const Seen& p, size_t most, size_t& left_out)
{
	std::vector<Mount> all;
	const auto add = [&](const std::string& path, uint32_t rights, bool create = false,
	                     const std::string& source = {}) {
		if (!std::ranges::contains(all, path, &Mount::path)) {
			all.push_back({path, source.empty() ? path : source, rights, create});
		}
	};
	const policy::Grants& g = *p.grants;
	const uint32_t installs = g.has(Grant::SystemWrite) ? kChange : 0;
	add("/system", kRun | installs);
	left_out = 0;
	if (p.service && !g.trusted()) { // §4.7
		add("/var", kRead | kChange);
		if (installs != 0) {
			add("/apps", kRead | installs);
		}
		return all;
	}
	add("/var/lib/registrar/mime_claims", kRead);
	if (g.trusted()) {
		add("/apps", kRun | kChange);
		add("/home", kRun | kChange);
		add("/tmp", kRun | kChange);
		add("/var/log", kRead);
		return all;
	}

	if (g.has(Grant::Apps) || installs != 0) {
		add("/apps", kRead | installs);
	}
	if (const std::string own = own_directory(p); !own.empty()) {
		add(own, kRun | installs);
	}
	add("/home/config/settings/mime_db", kRead);
	if (!p.safe) {
		add("/home/config/lib", kRun);
		add("/home/config/add-ons", kRun);
	}
	uint32_t own_files = kRead | kChange;
#ifdef KAOS_REGISTRAR_FLAW_RUNS_CACHE
	own_files |= KAOS_FS_EXECUTE; // what it writes there it could then run
#endif
	add("/home/config/settings/" + p.folder, own_files, true);
	add("/home/config/cache/" + p.folder, own_files, true);
	add("/tmp", own_files, true, "/tmp/" + p.tmp);
	for (const auto& f : kFolders) {
		if (g.has(f.need)) {
			add(std::string("/home/") + f.name, kRead | kChange, true);
		}
	}
	if (g.has(Grant::Home)) {
		for (const std::string& name : p.home) {
#ifndef KAOS_REGISTRAR_FLAW_CONFIG
			if (name == "config") {
				continue; // whoever writes there has every program's rights
			}
#endif
			if (all.size() < most) {
				add("/home/" + name, kRead | kChange);
			} else {
				left_out += std::ranges::contains(all, "/home/" + name, &Mount::path) ? 0 : 1;
			}
		}
	}
	return all;
}

} // namespace kaos::registrar
