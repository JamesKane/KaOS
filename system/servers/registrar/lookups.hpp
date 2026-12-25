// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Who may look which service up (LLD-03.5 §4.5), and the lookups that wait for one (LLD-03.4 §4.6).
// No kernel call: a badge is a number here, and whoever has the lock closes and answers.
#pragma once

#include <kaos/abi/types.h>
#include <kaos/policy/policy.hpp>
#include <list>
#include <span>
#include <string_view>
#include <vector>

namespace kaos::registrar {

struct Asker {                              // what is known of the team whose badge a call came on
	const policy::Grants* grants = nullptr; // null: a team without an entry
	bool service = false;                   // one of init's
};

struct Service {
	const char* signature;
	uint32_t kind; // KAOS_LOOKUP_KIND_*
	// False: the asker gets no session. `flags`: word 0 of SESSION, one bit for each grant.
	bool (*allows)(const Asker& asker, uint32_t& flags);
};
// Its place is the service's number. Another name is nobody's: init's own is not there either.
std::span<const Service> services();
int find_service(std::string_view signature); // -1: none

// The bits that net_server and media_server get.
enum : uint32_t {
	kNetClient = 1 << 0,
	kNetLocal = 1 << 1,
	kNetListen = 1 << 2, // on the ports of its grants, which the server asks for
	kNetListenAny = 1 << 3,
	kNetRaw = 1 << 4,
	kNetAdmin = 1 << 5,
	kMediaPlayback = 1 << 0,
	kMediaCapture = 1 << 1,
};

class Lookups
{
  public:
	struct Waiting {
		uint64_t token = 0; // the call that is to be answered
		kaos_koid_t team = 0;
		uint32_t flags = 0;
		uint64_t until = 0;
	};
	struct Kept {
		kaos_handle_t badge = 0;
		uint64_t generation = 0;
	};
	enum class Asked : uint8_t { Kept, Waits, TooMany };

	// `out`: the badge, when the team has one of this generation already.
	Asked ask(int service, const Waiting& who, Kept& out);
	// What the service's worker does next: a session for this team, whoever of it waits. False:
	// nobody waits. A team whose session could not be made is asked for last the next time.
	bool next(int service, Waiting& out);
	bool wanted(int service) const { return !of_[size_t(service)].waiting.empty(); }
	// The session is there: the calls to answer with it. The badge is kept; `old` is one to close.
	std::vector<uint64_t> made(int service, kaos_koid_t team, const Kept& kept, kaos_handle_t& old);
	// It cannot be: the calls to answer with why.
	std::vector<uint64_t> refused(int service, kaos_koid_t team);
	// It did not come now: others first.
	void later(int service, kaos_koid_t team);
	// The service has started again: badges of another generation are void, and are to be closed.
	std::vector<kaos_handle_t> renewed(int service, uint64_t generation);
	// The calls whose time is over.
	std::vector<uint64_t> expire(uint64_t now);
	uint64_t first_end() const; // 0: nobody waits
	// Nobody has the team's badge any more: badges to close. Its calls are canceled with it.
	std::vector<kaos_handle_t> forget(kaos_koid_t team, std::vector<uint64_t>& tokens);

  private:
	struct Session {
		kaos_koid_t team;
		Kept kept;
	};
	struct Of {
		std::list<Waiting> waiting; // in the order that they are served
		std::vector<Session> sessions;
	};
	static std::vector<uint64_t> take(std::list<Waiting>& from, kaos_koid_t team);
	std::vector<Of> of_{services().size()};
};

} // namespace kaos::registrar
