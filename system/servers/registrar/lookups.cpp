// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "lookups.hpp"

#include <algorithm>
#include <kaos/debugclient/protocol.h>
#include <kaos/lookup/protocol.h>

namespace kaos::registrar {

namespace {

using policy::Grant;

bool everyone(const Asker& /*asker*/, uint32_t& flags)
{
	flags = 0;
	return true;
}

uint32_t bit(const Asker& a, Grant g, uint32_t flag)
{
	return a.grants->has(g) ? flag : 0;
}

bool net(const Asker& a, uint32_t& flags)
{
	flags = 0;
	if (a.grants != nullptr) {
		flags = bit(a, Grant::NetClient, kNetClient) | bit(a, Grant::NetLocal, kNetLocal) |
		        bit(a, Grant::NetListen, kNetListen) | bit(a, Grant::NetListenAny, kNetListenAny) |
		        bit(a, Grant::NetRaw, kNetRaw) | bit(a, Grant::NetAdmin, kNetAdmin);
	}
#ifdef KAOS_REGISTRAR_FLAW_ANY_NET
	return true;
#endif
	return flags != 0;
}

bool media(const Asker& a, uint32_t& flags)
{
	flags = a.grants == nullptr ? 0
	                            : bit(a, Grant::MediaPlayback, kMediaPlayback) |
	                                  bit(a, Grant::MediaCapture, kMediaCapture);
	return flags != 0;
}

bool debug(const Asker& a, uint32_t& flags)
{
	const bool all = a.grants != nullptr && a.grants->has(Grant::SystemDebug);
	flags = all ? uint32_t{KAOS_DEBUG_LIST} | KAOS_DEBUG_MAY_ATTACH : uint32_t{KAOS_DEBUG_LIST};
	return all || (a.grants != nullptr && a.grants->trusted());
}

bool tools(const Asker& a, uint32_t& flags)
{
	flags = 0;
	return a.grants != nullptr && a.grants->trusted();
}

constexpr Service kServices[] = {
    {"application/x-vnd.kaos-app_server", KAOS_LOOKUP_KIND_MESSAGES, everyone},
    {"application/x-vnd.kaos-input_server", KAOS_LOOKUP_KIND_MESSAGES, everyone},
    {"application/x-vnd.kaos-loader", KAOS_LOOKUP_KIND_WORDS, everyone},
    {"application/x-vnd.kaos-syslog_daemon", KAOS_LOOKUP_KIND_WORDS, everyone},
    {"application/x-vnd.kaos-vfs", KAOS_LOOKUP_KIND_WORDS, everyone},
    {"application/x-vnd.kaos-net_server", KAOS_LOOKUP_KIND_WORDS, net},
    {"application/x-vnd.kaos-media_server", KAOS_LOOKUP_KIND_MESSAGES, media},
    {"application/x-vnd.kaos-debug_server", KAOS_LOOKUP_KIND_WORDS, debug},
    {"application/x-vnd.kaos-device_manager", KAOS_LOOKUP_KIND_WORDS, tools},
};

} // namespace

std::span<const Service> services()
{
	return kServices;
}

int find_service(std::string_view signature)
{
	for (size_t i = 0; i < std::size(kServices); i++) {
		if (signature == kServices[i].signature) {
			return int(i);
		}
	}
	return -1;
}

// ---- Those that wait ----------------------------------------------------------------------------

Lookups::Asked Lookups::ask(int service, const Waiting& who, Kept& out)
{
	Of& of = of_[size_t(service)];
	for (const Session& s : of.sessions) {
		if (s.team == who.team) {
			out = s.kept;
			return Asked::Kept;
		}
	}
	size_t others = 0;
	for (const Of& each : of_) {
		others += size_t(std::ranges::count(each.waiting, who.team, &Waiting::team));
	}
#ifdef KAOS_REGISTRAR_FLAW_NO_LIMIT
	others = 0;
#endif
	if (others >= KAOS_LOOKUP_WAITING_MAX) {
		return Asked::TooMany;
	}
	of.waiting.push_back(who);
	return Asked::Waits;
}

bool Lookups::next(int service, Waiting& out)
{
	const std::list<Waiting>& waiting = of_[size_t(service)].waiting;
	if (waiting.empty()) {
		return false;
	}
	out = waiting.front();
	return true;
}

std::vector<uint64_t> Lookups::take(std::list<Waiting>& from, kaos_koid_t team)
{
	std::vector<uint64_t> tokens;
	std::erase_if(from, [&](const Waiting& w) {
		if (w.team == team) {
			tokens.push_back(w.token);
		}
		return w.team == team;
	});
	return tokens;
}

std::vector<uint64_t> Lookups::made(int service, kaos_koid_t team, const Kept& kept,
                                    kaos_handle_t& old)
{
	Of& of = of_[size_t(service)];
	old = 0;
	const auto there = std::ranges::find(of.sessions, team, &Session::team);
	if (there == of.sessions.end()) {
		of.sessions.push_back({team, kept});
	} else {
		old = there->kept.badge;
		there->kept = kept;
	}
	return take(of.waiting, team);
}

std::vector<uint64_t> Lookups::refused(int service, kaos_koid_t team)
{
	return take(of_[size_t(service)].waiting, team);
}

void Lookups::later(int service, kaos_koid_t team)
{
	std::list<Waiting>& waiting = of_[size_t(service)].waiting;
	std::list<Waiting> last;
	for (auto w = waiting.begin(); w != waiting.end();) {
		const auto here = w++;
		if (here->team == team) {
			last.splice(last.end(), waiting, here);
		}
	}
	waiting.splice(waiting.end(), last);
}

std::vector<kaos_handle_t> Lookups::renewed(int service, uint64_t generation)
{
	std::vector<kaos_handle_t> badges;
#ifdef KAOS_REGISTRAR_FLAW_OLD_BADGE
	generation = 0;
	if (generation == 0) {
		return badges;
	}
#endif
	std::erase_if(of_[size_t(service)].sessions, [&](const Session& s) {
		if (s.kept.generation != generation) {
			badges.push_back(s.kept.badge);
		}
		return s.kept.generation != generation;
	});
	return badges;
}

std::vector<uint64_t> Lookups::expire(uint64_t now)
{
	std::vector<uint64_t> tokens;
	for (Of& of : of_) {
		std::erase_if(of.waiting, [&](const Waiting& w) {
			if (w.until <= now) {
				tokens.push_back(w.token);
			}
			return w.until <= now;
		});
	}
	return tokens;
}

uint64_t Lookups::first_end() const
{
	uint64_t first = 0;
	for (const Of& of : of_) {
		for (const Waiting& w : of.waiting) {
			first = first == 0 ? w.until : std::min(first, w.until);
		}
	}
	return first;
}

std::vector<kaos_handle_t> Lookups::forget(kaos_koid_t team, std::vector<uint64_t>& tokens)
{
	std::vector<kaos_handle_t> badges;
	for (Of& of : of_) {
		const std::vector<uint64_t> of_this = take(of.waiting, team);
		tokens.insert(tokens.end(), of_this.begin(), of_this.end());
		std::erase_if(of.sessions, [&](const Session& s) {
			if (s.team == team) {
				badges.push_back(s.kept.badge);
			}
			return s.team == team;
		});
	}
	return badges;
}

} // namespace kaos::registrar
