// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The services of the volume (LLD-03.2 §4.5, LLD-03.4 §4.7). `init` says when, and watches them;
// they are started here, because `init` calls neither the vfs nor the loader.
#include "plan.hpp"

#include <algorithm>
#include <cstring>
#include <kaos/abi/ipc.h>
#include <kaos/abi/rights.h>
#include <kaos/service/protocol.h>
#include <kaos/service/service.hpp>
#include <kaos/servicetable/servicetable.hpp>
#include <kaos/servicetable/words.hpp>

namespace kaos::registrar {

namespace {

constexpr const char* kDirectory = "/system/settings/services";
constexpr int32 kPriority = 15;
constexpr bigtime_t kExtendAgain = 200'000, kExtendTime = 60'000'000;
constexpr uint64_t kLoaderTime = 10'000'000'000;

// SERVICE(index). False: there is none.
struct Listed {
	std::string name;
	uint64_t state = 0;
	kaos_koid_t team = 0;
};
bool ask(const Caller& c, uint32_t index, Listed& out)
{
	c.words[0] = index;
	const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().init,
	                                         KAOS_INIT_SERVICE, kaos_meta(1, 0), 0, 0);
	if (r.status != KAOS_OK || r.r1 != KAOS_INIT_DONE || kaos_meta_words(r.r2) < 6 ||
	    c.words[5] > KAOS_INIT_STRING_MAX) {
		return false;
	}
	out.state = c.words[0];
	out.team = c.words[2];
	out.name.assign(reinterpret_cast<const char*>(&c.words[6]), size_t(c.words[5]));
	return true;
}

// EXTEND. A KAOS_INIT_* tag.
uint64_t extend(const Caller& c, const std::string& text)
{
	const kaos_handle_t own = service::self().startup.slot(KAOS_SLOT_DOMAIN);
	const uint64_t pages = text.size() / 4096 + 1;
	kaos_handle_t memory = kcall(KAOS_SYS_MEM_CREATE, pages).r1;
	const uint64_t at =
	    kcall(KAOS_SYS_VM_MAP, own, memory, 0, pages, 0, uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)
	        .r1;
	uint64_t tag = KAOS_INIT_NO_MEMORY;
	if (at != 0) {
		std::memcpy(reinterpret_cast<void*>(at), text.data(), text.size()); // NOLINT(*-int-to-ptr)
		(void)kcall(KAOS_SYS_VM_UNMAP, own, at, pages);
		if (kcall(KAOS_SYS_MEM, KAOS_MEM_OP_SEAL, memory).status == KAOS_OK) {
			c.words[0] = text.size();
			c.words[1] = memory;
			const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().init,
			                                         KAOS_INIT_EXTEND, kaos_meta(2, 1), 0, 0);
			tag = r.status == KAOS_OK ? r.r1 : uint64_t{KAOS_INIT_BAD_REQUEST};
		}
	}
	close(memory);
	return tag;
}

std::string string_of(kstd::StrView v)
{
	return {v.data(), v.size()};
}

} // namespace

// The text that `init` has too, read by the same parser: the boot image's services are there by
// name alone, for the others' `needs`.
struct Launches::Table {
	std::string text;
	std::deque<std::string> names;
	servicetable::Entry entries[servicetable::kServicesMax];
	uint32_t count = 0;

	bool defines(std::string_view name) const
	{
		kstd::StrView rest{text.data(), text.size()};
		while (!rest.empty()) {
			size_t end = 0;
			while (end < rest.size() && rest[end] != '\n') {
				end++;
			}
			kstd::StrView line = words::trimmed(rest.substr(0, end));
			rest = end < rest.size() ? rest.substr(end + 1) : kstd::StrView();
			if (words::next_word(line) == kstd::StrView("service") &&
			    words::next_word(line) == kstd::StrView(name.data(), name.size())) {
				return true;
			}
		}
		return false;
	}
	const servicetable::Entry* find(const std::string& name) const
	{
		for (uint32_t i = 0; i < count; i++) {
			if (entries[i].origin == servicetable::Origin::Volume &&
			    string_of(entries[i].name) == name) {
				return &entries[i];
			}
		}
		return nullptr;
	}
};

void Launches::start_services()
{
	start_thread(starter, reinterpret_cast<uint64_t>(this), kPriority, "starter");
}

void Launches::starter(uint64_t launches)
{
	Launches& l = *reinterpret_cast<Launches*>(launches);
	const auto table = std::make_unique<Table>();
	l.read_table(*table);
	for (;;) {
		// First: what the registrar before this one has left. `init` raises START again anyway.
		l.take_starts(*table);
		if (kcall(KAOS_SYS_SIGNAL_WAIT, service::self().control, KAOS_CONTROL_START).status !=
		    KAOS_OK) {
			return;
		}
	}
}

void Launches::read_table(Table& t)
{
	const Caller c = me();
	for (const std::string& name : s_.files.files(kDirectory)) {
		std::string text;
		if (s_.files.read(std::string(kDirectory) + "/" + name, servicetable::kTableMax, text) !=
		        B_OK ||
		    t.text.size() + text.size() + 1 > servicetable::kTableMax) {
			log(std::string(kDirectory) + "/" + name +
			    " cannot be read, or is too long: no service of the volume starts");
			t.text.clear();
			return;
		}
		t.text += text + "\n";
	}
	if (t.text.empty()) {
		return;
	}
	for (uint32_t i = 0; i < servicetable::kServicesMax; i++) {
		if (Listed k; ask(c, i, k) && !t.defines(k.name)) {
			const std::string& kept = t.names.emplace_back(std::move(k.name));
			t.entries[t.count++].name = {kept.data(), kept.size()};
		}
	}
	servicetable::Error error;
	if (!servicetable::parse({t.text.data(), t.text.size()}, servicetable::Origin::Volume,
	                         t.entries, t.count, error)) {
		log("the volume's services, line " + std::to_string(error.line) + ": " + error.text);
		return;
	}
	uint64_t tag = 0;
	for (const bigtime_t until = system_time() + kExtendTime;;) {
		tag = extend(c, t.text);
		if (tag != KAOS_INIT_NOT_READY || system_time() >= until) {
			break;
		}
		(void)snooze(kExtendAgain); // the services of the last one still end
	}
	if (tag != KAOS_INIT_DONE) { // the line is in init's own words
		log("init does not take the volume's services: " + std::to_string(tag));
	}
}

void Launches::take_starts(const Table& table)
{
	const Caller c = me();
	for (;;) {
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().init,
		                                         KAOS_INIT_TAKE_START, kaos_meta(0, 0), 0, 0);
		const uint32_t caps = kaos_meta_recv_caps(r.r2), words = kaos_meta_words(r.r2);
		if (r.status != KAOS_OK || r.r1 != KAOS_INIT_DONE) {
			return;
		}
		Taken taken;
		if (caps == 0 || caps > 3 || words != 4 + caps) {
			return;
		}
		taken.index = uint32_t(c.words[0]);
		taken.attempt = c.words[1];
		// Word 3, a start without the user's add-ons, changes nothing: a service sees no /home.
		uint32_t at = 4;
		taken.endpoint = caps == 3 ? c.words[at++] : 0;
		taken.control = caps >= 2 ? c.words[at++] : 0;
		taken.init = c.words[at];

		uint64_t status = KAOS_INVALID;
		Listed k;
		const servicetable::Entry* const e = ask(c, taken.index, k) ? table.find(k.name) : nullptr;
		if (e == nullptr) {
			log("init asks for service " + std::to_string(taken.index) + " (" + k.name +
			    "), which " + kDirectory + " does not have");
		} else {
			taken.signature = string_of(e->signature);
			for (uint32_t i = 0; i < e->arg_count; i++) {
				taken.args.push_back(string_of(e->args[i]));
			}
			taken.authorities =
			    (e->authority & servicetable::kRealtime) != 0 ? uint32_t{KAOS_AUTH_REALTIME} : 0;
			status = start_service(c, string_of(e->image), taken);
		}
		if (status != KAOS_OK) { // an older attempt's is refused there
			c.words[0] = taken.index;
			c.words[1] = status;
			c.words[2] = taken.attempt;
			(void)kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().init,
			                         KAOS_INIT_START_FAILED, kaos_meta(3, 0), 0, 0);
		}
	}
}

// §4.4 from step 4 on. A KAOS_* status; the log has what it means.
uint64_t Launches::start_service(const Caller& c, const std::string& path, const Taken& taken)
{
	Choice choice;
	choice.path = path;
	if (const status_t r = s_.files.open(
	        path, uint32_t{KAOS_FS_READ} | KAOS_FS_EXECUTE | KAOS_FS_READ_ATTR | KAOS_FS_EXPORT,
	        choice.file);
	    r != B_OK) {
		log(path + " cannot be opened: " + std::to_string(r));
		return KAOS_INVALID;
	}
	uint64_t made = KAOS_REVOKED;
	for (uint32_t turn = 0; turn < 2 && made == KAOS_REVOKED; turn++) { // a new loader may come
		const auto loader = s_.loader(c, service::now(*c.support) + kLoaderTime);
		Exported file;
		if (loader == nullptr ||
		    s_.files.give(choice.file, uint32_t{KAOS_FS_READ} | KAOS_FS_EXECUTE, file) != B_OK) {
			return KAOS_REVOKED;
		}
		struct Closer {
			kaos_handle_t& h;
			~Closer() { close(h); }
		} const end{file.badge};
		Known known;
		launch::Request r;
		r.exe_file = file.badge;
		r.exe_volume = file.volume;
		r.loader.badge = loader->handle;
		if (const uint32_t e = prepare(c, choice, r, known); e != 0) {
			if (e == KAOS_LOADER_IO && turn == 0) {
				continue;
			}
			log(path + ": " + loader::error_text(e));
			return KAOS_INVALID;
		}
		if (!known.manifest.signature.empty() &&
		    known.manifest.signature != policy::checked_signature(taken.signature)) {
			log(path + " is " + known.manifest.signature + " and not " + taken.signature);
			return KAOS_INVALID;
		}
		known.manifest.signature = policy::checked_signature(taken.signature);
		known.found = true;
		decide(path, known, nullptr); // no question, and so no record of an answer

		Plan plan;
		plan.server = &s_;
		plan.launches = this;
		plan.known = &known;
		plan.path = path;
		plan.name = path.substr(path.rfind('/') + 1);
		plan.request = &r;
		plan.service = &taken;
		Order order;
		order.argv = taken.args;
		order.cwd = "/";
		launch::Team team;
		made = make(c, r, plan, order, team);
		if (made == KAOS_OK) {
			{
				const Hold hold(s_.lock);
				(void)s_.roster.started(plan.id, team.koid, 0);
			}
			look_after(plan.id, team, {}); // for the log's sake: `init` sees it end as well
		} else {
			log(path + ": the launch failed, status " + std::to_string(made));
		}
	}
	return made;
}

uint64 Launches::add_service(const Plan& plan, kaos_koid_t team)
{
	Roster& roster = plan.server->roster;
	const Known& k = *plan.known;
	// The one before it has ended, or `init` would not ask; its children may go on.
	for (const Entry* before = roster.by_signature(k.manifest.signature);
	     before != nullptr && (before->flags & kService) != 0;
	     before = roster.by_signature(k.manifest.signature)) {
		(void)roster.ended(before->team, true, system_time());
	}
	Entry e;
	e.state = State::Started;
	e.team = team;
	e.signature = k.manifest.signature;
	e.path = plan.path;
	std::memcpy(e.digest, k.digest.data(), sizeof e.digest);
	e.flags = (k.manifest.flags & 0xff) | kService | kBackground;
	e.found = true;
	e.grants = k.grants.texts();
	e.rt_share = k.grants.rt_share;
	e.launched = system_time();
	return roster.add(std::move(e));
}

// The teams of `init`'s services that live.
std::vector<kaos_koid_t> Launches::service_teams(const Caller& c)
{
	std::vector<kaos_koid_t> out;
	for (uint32_t i = 0; i < servicetable::kServicesMax; i++) {
		if (Listed k; ask(c, i, k) && k.team != 0 && k.state >= KAOS_SERVICE_STARTING &&
		              k.state <= KAOS_SERVICE_STOPPING) {
			out.push_back(k.team);
		}
	}
	return out;
}

} // namespace kaos::registrar
