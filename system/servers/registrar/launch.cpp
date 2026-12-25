// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "launch.hpp"

#include "../../kits/app/message/caps.hpp"
#include "desk.hpp"
#include "mimedesk.hpp"
#include "plan.hpp"
#include "programs.hpp"

#include <AppDefs.h>
#include <algorithm>
#include <cstring>
#include <kaos/abi/ipc.h>
#include <kaos/abi/rights.h>
#include <kaos/fs/protocol.h>
#include <kaos/lookup/protocol.h>
#include <kaos/messenger.h>
#include <kaos/policy/resources.hpp>
#include <kaos/service/service.hpp>
#include <kaos/service/shared.hpp>

namespace kaos::registrar {

policy::Place place_of(const std::string& path)
{
	return path.starts_with("/system/") ? policy::Place::System
	       : path.starts_with("/apps/") ? policy::Place::Apps
	                                    : policy::Place::Elsewhere;
}

namespace {

constexpr uint32_t kWorkers = 4;
constexpr size_t kOrdersMax = 256;
constexpr uint64_t kRegisterTime = 10'000'000'000;
constexpr uint32_t kWatchMax = 60;
constexpr int32 kPriority = 15;
constexpr uint32_t kTeamPriority = 10; // B_NORMAL_PRIORITY
constexpr const char* kPolicyFile = "/home/config/settings/kaos_policy";
constexpr const char* kRosterFile = "/var/lib/registrar/roster";
constexpr size_t kTypeMax = 255;
constexpr int32 kFileTypesMax = 256;
constexpr size_t kFileMax = size_t{16} * 1024 * 1024;
constexpr const char* kPlaces[] = {"/system", "/apps", "/home"};

// An attribute's or a resource's string, without its NUL.
std::string trimmed(std::string text)
{
	text.resize(std::strlen(text.c_str()));
	return text;
}

bool beneath(std::string_view path, std::string_view directory)
{
	return path.starts_with(directory) &&
	       (path.size() == directory.size() || path[directory.size()] == '/');
}

BMessage argv_message(const std::string& program, const std::vector<std::string>& argv,
                      const std::string& cwd)
{
	BMessage m(B_ARGV_RECEIVED);
	(void)m.AddInt32("argc", int32(argv.size() + 1));
	(void)m.AddString("argv", program.c_str());
	for (const std::string& a : argv) {
		(void)m.AddString("argv", a.c_str());
	}
	(void)m.AddString("cwd", cwd.c_str());
	return m;
}

status_t from_loader(uint32_t error)
{
	switch (error) {
	case 0:
		return B_OK;
	case KAOS_LOADER_NO_MEMORY:
	case KAOS_LOADER_LIMIT:
		return B_NO_MEMORY;
	case KAOS_LOADER_IO:
	case KAOS_LOADER_BUSY:
	case KAOS_LOADER_CHANGING:
		return B_LAUNCH_FAILED;
	default:
		return B_LAUNCH_FAILED_EXECUTABLE;
	}
}

} // namespace

// ---- Beginning ----------------------------------------------------------------------------------

bool Launches::open()
{
	const Caller c = me();
	const auto badge = s_.loader(c, service::now(*c.support) + kRegisterTime);
	if (badge == nullptr) {
		return false;
	}
	const kaos_handle_t loader = badge->handle;
	OpenFile file;
	Exported exported;
	loader::Image image; // it stays loaded as long as the registrar lives
	loader::ErrorDetail detail;
	uint32_t e = KAOS_LOADER_NO_FILE;
	if (s_.files.open("/system/runtime_loader", kRunFile | KAOS_FS_EXPORT, file) == B_OK &&
	    s_.files.give(file, kRunFile, exported) == B_OK) {
		e = loader::load(loader, c, exported.volume, exported.badge, 0, image, detail);
	}
	if (e != 0) { // the boot image has one too
		e = loader::load_boot(loader, c, "system/runtime_loader", 0, image, detail);
	}
	close(exported.badge);
	if (e != 0) {
		log(std::string("no program can be started: runtime_loader: ") + loader::error_text(e));
		return false;
	}
	launcher_.open(c.support, service::self().startup.slot(KAOS_SLOT_DOMAIN), image,
	               service::self().startup.header().random);
	uint8_t key[32];
	startup_key(service::self().startup.header().random, RandomUse::Entropy, key);
	random_.seed(key);
	std::string text;
	BMessage message;
	const status_t r = s_.files.read(kPolicyFile, kFileMax, text);
	if (r == B_OK &&
	    (message.Unflatten(text.data(), ssize_t(text.size())) != B_OK || !policy_.from(message))) {
		log("the policy file cannot be read: every program is asked about again");
		(void)s_.files.replace(std::string(kPolicyFile) + ".bad", text, true);
		policy_ = {};
	}
	return true;
}

uint64 Launches::random()
{
	const Hold hold(random_lock_);
	uint64 number = 0;
	random_.fill(reinterpret_cast<uint8_t*>(&number), sizeof number);
	return number;
}

void Launches::run()
{
	for (uint32_t i = 0; i < kWorkers; i++) {
		start_thread(work, reinterpret_cast<uint64_t>(this), kPriority, "launch");
	}
}

void Launches::launch(std::unique_ptr<BMessage> request, const Asking& who)
{
	Order o;
	o.who = who;
	o.request = std::move(request);
	const BMessage& m = *o.request;
	const char* text = nullptr;
	for (int32 i = 0; m.FindString("argv", i, &text) == B_OK; i++) {
		o.argv.emplace_back(text);
	}
	o.cwd = m.GetString("cwd", "/");
	o.background = m.GetBool("background", false);
	BMessage inner;
	for (int32 i = 0; m.FindMessage("message", i, &inner) == B_OK; i++) {
		o.messages.push_back(inner);
	}
	o.answer = [to = o.request](status_t status, int64 team, bool running) {
		BMessage reply(B_REPLY);
		(void)reply.AddInt32("error", status);
		(void)reply.AddInt64("team", team);
		(void)reply.AddBool("running", running);
		(void)to->SendReply(&reply, static_cast<BHandler*>(nullptr), bigtime_t{0});
	};
	const Launched refuse = o.answer;
	bool room = false;
	{
		const Hold hold(queue_lock_);
		room = queue_.size() < kOrdersMax;
		if (room) {
			queue_.push_back(std::move(o));
		}
	}
	if (!room) {
		refuse(B_BUSY, -1, false);
		return;
	}
	(void)__atomic_fetch_add(&turn_, 1, __ATOMIC_RELEASE);
	(void)kcall(KAOS_SYS_ADDR_WAKE, reinterpret_cast<uint64_t>(&turn_), 1);
}

void Launches::work(uint64_t launches)
{
	Launches& l = *reinterpret_cast<Launches*>(launches);
	for (;;) {
		const uint32_t seen = __atomic_load_n(&l.turn_, __ATOMIC_ACQUIRE);
		std::optional<Order> order;
		{
			const Hold hold(l.queue_lock_);
			if (!l.queue_.empty()) {
				order = std::move(l.queue_.front());
				l.queue_.pop_front();
			}
		}
		if (order) {
			l.run(*order);
		} else {
			(void)kcall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<uint64_t>(&l.turn_), seen, 0);
		}
	}
}

void Launches::run(Order& order)
{
	std::vector<Choice> choices;
	const BMessage& m = *order.request;
	status_t status = m.HasRef("ref") ? choose_file(order, choices)
	                                  : choose_type(m.GetString("type", ""), order.who, choices);
	if (status == B_OK) {
		status = B_LAUNCH_FAILED_APP_NOT_FOUND;
		for (Choice& c : choices) {
			const status_t s = start(order, c);
			if (s == B_OK) {
				return; // the answer was given, or waits in the roster
			}
			if (s != B_ENTRY_NOT_FOUND) {
				status = s;
				break;
			}
		}
	}
	order.answer(status, -1, false);
}

// ---- Which program (§4.3) -----------------------------------------------------------------------

bool Launches::may_give(const Asking& who, const std::string& path)
{
	if (who.service || who.grants.trusted() || who.grants.has(policy::Grant::SystemAllRefs)) {
		return true;
	}
	const Hold hold(s_.lock);
	const auto t = s_.teams.find(who.badge);
	return t != s_.teams.end() && std::ranges::any_of(t->second.mounts, [&](const Mount& m) {
		       return (m.rights & KAOS_FS_READ) != 0 && m.path == m.source &&
			          beneath(path, m.source);
	       });
}

status_t Launches::choose_file(Order& order, std::vector<Choice>& out)
{
	entry_ref ref;
	(void)order.request->FindRef("ref", &ref);
	Choice c;
	constexpr uint32_t kLook = uint32_t{KAOS_FS_READ} | KAOS_FS_READ_ATTR;
	c.may_run = ref.cap != nullptr && s_.files.open(ref, kLook | KAOS_FS_EXECUTE, c.file) == B_OK &&
	            (c.file.info.rights & KAOS_FS_EXECUTE) != 0;
	status_t r = c.may_run ? B_OK : s_.files.open(ref, kLook, c.file);
	const bool by_numbers = ref.cap == nullptr;
	if (by_numbers) {
		r = s_.files.open_by_numbers(ref, kLook, c.file);
	}
	if (r != B_OK) {
		return r;
	}
	r = s_.files.path_of(c.file, c.path);
	if (r != B_OK) {
		return r;
	}
	const bool installed = place_of(c.path) != policy::Place::Elsewhere;
	if (by_numbers && !installed && !may_give(order.who, c.path)) {
		return B_PERMISSION_DENIED;
	}
	std::string head;
	constexpr std::string_view kElf("\x7f"
	                                "ELF",
	                                4);
	if (s_.files.read(c.file, 0, kElf.size(), head) == B_OK && head == kElf) {
		out.push_back(std::move(c));
		return B_OK;
	}
	if (by_numbers && !may_give(order.who, c.path)) {
		return B_PERMISSION_DENIED;
	}
	// A document. The ref that goes on has what the sender put in it, or what it could have.
	if (by_numbers) {
		if (Exported e; s_.files.give(c.file, kLook | KAOS_FS_EXPORT, e) == B_OK) {
			ref.cap = new BPrivate::SharedHandle(e.badge); // it had none
		}
	}
	std::string text;
	if (s_.files.attribute(c.file, "BEOS:PREF_APP", kTypeMax, text) != B_OK &&
	    s_.files.attribute(c.file, "BEOS:TYPE", kTypeMax, text) != B_OK) {
		text = s_.mime->guess(c.file, ref.name == nullptr ? "" : ref.name);
	}
	BMessage refs(B_REFS_RECEIVED);
	(void)refs.AddRef("refs", &ref);
	order.messages.push_back(std::move(refs));
	order.document = std::move(ref);
	return choose_type(trimmed(std::move(text)), order.who, out);
}

// FIND_APP. The ref shows the file and opens nothing.
status_t Launches::find(const BMessage& message, const Asking& who, entry_ref& ref,
                        std::string& signature)
{
	Order order;
	order.who = who;
	order.request = std::make_shared<BMessage>(message);
	std::vector<Choice> choices;
	const status_t r = message.HasRef("ref")
	                       ? choose_file(order, choices)
	                       : choose_type(message.GetString("type", ""), who, choices);
	if (r != B_OK) {
		return r;
	}
	for (Choice& c : choices) {
		std::string text;
		OpenFile above;
		const size_t slash = c.path.rfind('/');
		if (s_.files.open(c.path, KAOS_FS_READ_ATTR, c.file) == B_OK &&
		    s_.files.attribute(c.file, "BEOS:APP_SIG", kTypeMax, text) == B_OK &&
		    s_.files.open(slash == 0 ? "/" : c.path.substr(0, slash), 0, above) == B_OK) {
			signature = policy::checked_signature(trimmed(std::move(text)));
			ref = entry_ref(dev_t(above.fid.volume), ino_t(above.info.ino),
			                c.path.substr(slash + 1).c_str());
			return B_OK;
		}
	}
	return B_LAUNCH_FAILED_APP_NOT_FOUND;
}

status_t Launches::choose_type(const std::string& type, const Asking& /*who*/,
                               std::vector<Choice>& out)
{
	std::string checked;
	if (!mime::check_type(type, checked)) {
		return B_BAD_VALUE;
	}
	const auto find = [&](const std::string& signature) {
		std::vector<Candidate> candidates;
		for (const char* const place : kPlaces) {
			for (std::string& path : s_.files.with_attribute(place, "BEOS:APP_SIG", signature)) {
				Candidate c{
				    .place = place_of(path), .path = std::move(path), .signature = signature};
				OpenFile f;
				std::string version;
				if (s_.files.open(c.path, KAOS_FS_READ_ATTR, f) == B_OK &&
				    s_.files.attribute(f, "BEOS:APP_VERSION", 4096, version) == B_OK &&
				    version.size() >= sizeof c.version) {
					std::memcpy(c.version.data(), version.data(), sizeof c.version);
				}
				c.in_trash = c.path.find("/Trash/") != std::string::npos;
				candidates.push_back(std::move(c));
			}
		}
		const bool trash = std::ranges::any_of(candidates, &Candidate::in_trash);
		for (const Candidate* const c : choose(signature, candidates)) {
			out.emplace_back();
			out.back().path = c->path;
			out.back().signature = signature;
		}
		return !out.empty() ? B_OK
		       : trash      ? B_LAUNCH_FAILED_APP_IN_TRASH
		                    : B_LAUNCH_FAILED_APP_NOT_FOUND;
	};
	const std::string itself = policy::checked_signature(checked);
	status_t status = B_LAUNCH_FAILED_NO_PREFERRED_APP;
	if (!itself.empty()) {
		status = find(itself);
	}
	if (status != B_OK) {
		if (const std::string app = policy::checked_signature(s_.mime->preferred(checked));
		    !app.empty() && app != itself) {
			status = find(app);
		}
	}
	return status;
}

// ---- One launch (§4.4) --------------------------------------------------------------------------

void Launches::deliver(Roster::Begun&& b)
{
	for (BMessage& m : b.messages) {
		if (const status_t s = b.to.SendMessage(&m, static_cast<BHandler*>(nullptr), bigtime_t{0});
		    s != B_OK) {
			log("a message for team " + std::to_string(b.team) +
			    " was not delivered: " + std::to_string(s));
		}
	}
	if (b.answer) {
		b.answer(b.status, b.status == B_ALREADY_RUNNING ? int64(b.team) : -1,
		         b.status == B_ALREADY_RUNNING);
	}
}

void Launches::answer(std::vector<Launched>&& to, status_t status, int64 team)
{
	for (const Launched& l : to) {
		l(status, team, false);
	}
}

// The record that a signature means to others: the first in the highest place.
bool Launches::stands(size_t record)
{
	const policy::Program& own = policy_.records[record].program;
	for (size_t i = 0; i < policy_.records.size(); i++) {
		const policy::Program& p = policy_.records[i].program;
		if (i != record && p.signature == own.signature &&
		    (p.place < own.place || (p.place == own.place && i < record)) &&
		    s_.files.has_name(p.path)) {
			return false;
		}
	}
	return !own.signature.empty();
}

// Who it is, and what it gets (LLD-03.5 §4.2, §4.3). Nobody can be asked yet: what the policy has
// no answer to is refused, and not remembered.
void Launches::judge(const Choice& choice, Known& k)
{
	using What = policy::Identity::What;
	const policy::Program program{.signature = k.manifest.signature,
	                              .place = k.place,
	                              .path = choice.path,
	                              .digest = k.digest};
	const Hold hold(policy_lock_);
	const policy::Identity who = policy::identify(policy_, program, [&](const policy::Record& r) {
		return s_.files.has_name(r.program.path);
	});
	size_t at = who.record;
	bool changed = true;
	if (who.what == What::Same) {
		changed = false;
	} else if (who.what == What::Updated) {
		policy_.records[at].program.digest = k.digest;
	} else {
		if (who.what == What::Changed) { // anybody could have written it
			policy_.forget(at);
		}
		policy::Record r;
		r.program = program;
		r.folder = policy::new_folder(policy_, program, random());
		policy_.records.push_back(std::move(r));
		at = policy_.records.size() - 1;
	}
	k.folder = policy_.records[at].folder;
	k.found = stands(at);
	decide(choice.path, k, &policy_.records[at]);
	if (changed) {
		(void)write_policy();
	}
}

void Launches::decide(const std::string& path, Known& k, const policy::Record* record)
{
	const auto say = [&](const char* what, const std::string& need, const char* why = "") {
		std::string line = path;
		line.append(what).append(need).append(why);
		log(line);
	};
	policy::Decision d = policy::decide(k.manifest, k.place, record);
	for (const std::string& n : d.refused) {
		say(" is not the system's and does not get ", n);
	}
	for (const policy::Need& n : d.asks) {
		say(" does not get ", n.text, ": nobody can be asked");
	}
	for (const std::string& n : k.manifest.unknown) {
		say(" asks for something unknown: ", n);
	}
	k.grants = std::move(d.granted);
}

uint32_t Launches::prepare(const Caller& c, const Choice& choice, launch::Request& r, Known& k)
{
	loader::ErrorDetail detail;
	r.load_flags = uint32_t{KAOS_LOAD_DIGEST} | KAOS_LOAD_RESOURCES;
	if (const uint32_t e = launch::Launcher::prepare(r, c, k.exe, detail); e != 0) {
		return e;
	}
	const loader::Image& image = k.exe.image();
	if (image.kind != KAOS_IMAGE_PROGRAM) {
		return KAOS_LOADER_NOT_AN_IMAGE;
	}
	std::memcpy(k.digest.data(), image.digest, sizeof image.digest);
	k.place = place_of(choice.path);
	service::Mapped map;
	const size_t whole = (size_t(image.rsrc_size) + 4095) & ~size_t{4095};
	resources::Section section;
	resources::Item item;
	std::string signature;
	if (image.rsrc != 0 && whole != 0 && map.map(image.rsrc, whole, KAOS_PROT_READ) &&
	    section.open(map.at, size_t(image.rsrc_size))) {
		if (section.find('MIMS', 1, item)) {
			signature = policy::checked_signature(
			    trimmed({static_cast<const char*>(item.data), item.size}));
		}
		uint32 flags = 0;
		if (section.find('APPF', 1, item) && item.size == sizeof flags) {
			std::memcpy(&flags, item.data, sizeof flags);
		}
		if (section.find('KMAN', 1, item) && !policy::parse(item.data, item.size, k.manifest)) {
			log(choice.path + ": its manifest cannot be read, so it gets nothing by it");
		}
		if (!k.manifest.signature.empty() && k.manifest.signature != signature) {
			log(choice.path + ": its manifest is another program's");
			k.manifest = {};
		}
		k.manifest.signature = signature;
		k.manifest.flags = flags;
		BMessage opens;
		if (section.find('MSGG', 1, item) &&
		    opens.Unflatten(static_cast<const char*>(item.data), ssize_t(item.size)) == B_OK) {
			const char* text = nullptr;
			std::string type;
			for (int32 i = 0; i < kFileTypesMax && opens.FindString("types", i, &text) == B_OK;
			     i++) {
				if (mime::check_type(text, type)) {
					k.file_types.push_back(type);
				}
			}
		}
	}
	return 0;
}

status_t Launches::start(Order& order, Choice& choice)
{
	constexpr uint32_t kProgram = kRunFile | KAOS_FS_READ_ATTR | KAOS_FS_EXPORT;
	const Asking& who = order.who;
	if (const status_t r = s_.files.open(choice.path, kProgram, choice.file); r != B_OK) {
		return r;
	}
	// §4.4 step 2: nobody has code run that it wrote itself.
	const bool confined = !who.service && !who.grants.trusted();
	[[maybe_unused]] const bool installed = place_of(choice.path) != policy::Place::Elsewhere;
#ifndef KAOS_REGISTRAR_FLAW_OWN_EXE
	if (confined && !installed && !choice.may_run && !who.grants.has(policy::Grant::LaunchAny)) {
		return choice.signature.empty() ? status_t{B_PERMISSION_DENIED}
		                                : status_t{B_ENTRY_NOT_FOUND};
	}
#endif
	const bool with_words =
	    !order.argv.empty() || order.messages.size() > (order.document.name != nullptr ? 1U : 0U);
	const auto may_tell = [&](const std::string& signature) {
		return !with_words || !confined || who.grants.may_launch(signature);
	};
	std::string text;
	Roster::Wanted wanted;
	if (s_.files.attribute(choice.file, "BEOS:APP_SIG", kTypeMax, text) == B_OK) {
		wanted.signature = policy::checked_signature(trimmed(text));
	}
	if (s_.files.attribute(choice.file, "BEOS:APP_FLAGS", 4, text) == B_OK && text.size() == 4) {
		std::memcpy(&wanted.flags, text.data(), 4);
		wanted.flags &= 0xff;
	} else {
		wanted.flags = kMultiple; // until its manifest is read: refine() finds the other one then
	}
	if (!may_tell(wanted.signature)) {
		return B_PERMISSION_DENIED;
	}
	const size_t slash = choice.path.rfind('/');
	wanted.exe = {.volume = int64(choice.file.fid.volume), .inode = int64(choice.file.info.ino)};
	{
		OpenFile above;
		const std::string directory = slash == 0 ? "/" : choice.path.substr(0, slash);
		if (s_.files.open(directory, 0, above) == B_OK) {
			wanted.ref = entry_ref(dev_t(above.fid.volume), ino_t(above.info.ino),
			                       choice.path.substr(slash + 1).c_str());
		}
	}
	wanted.path = choice.path;
#ifdef KAOS_REGISTRAR_FLAW_NO_ENTRY
	wanted.flags = kMultiple;
#endif
	wanted.from = who.team;
	wanted.messages = order.messages;
	// A program that starts finds its arguments in its startup block; one that runs is told them.
	const BMessage words = argv_message(choice.path, order.argv, order.cwd);
	const bool has_words = !order.argv.empty();
	if (has_words) {
		wanted.messages.insert(wanted.messages.begin(), words);
	}
	const auto own_words = [&](uint64 id, bool there) { // with the lock
		Entry* const e = has_words ? s_.roster.change(id) : nullptr;
		if (e != nullptr && there) {
			e->queue.insert(e->queue.begin(), words);
		} else if (e != nullptr && !e->queue.empty()) {
			e->queue.erase(e->queue.begin());
		}
	};
	wanted.answer = std::move(order.answer);
	Roster::Begun begun;
	{
		const Hold hold(s_.lock);
		begun = s_.roster.begin(std::move(wanted), system_time());
		if (begun.id != 0) {
			own_words(begun.id, false);
		}
	}
	const uint64 id = begun.id;
	if (id == 0) {
		deliver(std::move(begun));
		return B_OK;
	}
	// From here on others may wait in the entry.
	const auto give_up = [&](status_t status) {
		std::vector<Launched> waiting;
		{
			const Hold hold(s_.lock);
			if (const Entry* const e = s_.roster.by_id(id);
			    e != nullptr && status == B_ENTRY_NOT_FOUND) {
				order.messages = e->queue; // for the next file, with what others sent
			}
			waiting = s_.roster.failed(id);
		}
		order.answer = [all = std::move(waiting)](status_t s, int64 team, bool running) {
			for (const Launched& l : all) {
				l(s, team, running);
			}
		};
		return status;
	};

	const Caller c = me();
	status_t status = B_LAUNCH_FAILED;
	for (uint32_t turn = 0; turn < 2; turn++) { // twice: the loader may be a new one
		const auto loader = s_.loader(c, service::now(*c.support) + kRegisterTime);
		if (loader == nullptr) {
			break;
		}
		Exported file;
		if (const status_t r = s_.files.give(choice.file, kRunFile, file); r != B_OK) {
			return give_up(r == B_ENTRY_NOT_FOUND ? status_t{B_LAUNCH_FAILED} : r);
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
		const uint32_t e = prepare(c, choice, r, known);
		if (e == KAOS_LOADER_IO && turn == 0) {
			continue;
		}
		if (e != 0) {
			log(choice.path + ": " + loader::error_text(e));
			return give_up(from_loader(e));
		}
		if (!choice.signature.empty() && known.manifest.signature != choice.signature) {
			return give_up(B_ENTRY_NOT_FOUND); // its attribute says what it is not
		}
		judge(choice, known);
		if (!may_tell(known.found ? known.manifest.signature : std::string())) {
			return give_up(B_PERMISSION_DENIED);
		}
#ifdef KAOS_REGISTRAR_FLAW_NO_ENTRY
		known.manifest.flags = kMultiple;
#endif
		const uint32 flags = (known.manifest.flags & 0xff) |
		                     (order.background || known.manifest.background ? kBackground : 0) |
		                     (known.grants.trusted() ? kTrustedTool : 0);
		std::vector<Roster::Begun> merged;
		{
			const Hold hold(s_.lock);
			own_words(id, true);
			merged =
			    s_.roster.refine(id, known.manifest.signature, known.folder, known.found, flags);
			if (merged.size() == 1 && merged[0].id == id) {
				own_words(id, false);
				merged.clear();
				Entry* const entry = s_.roster.change(id);
				std::memcpy(entry->digest, known.digest.data(), sizeof entry->digest);
				entry->grants = known.grants.texts();
				entry->rt_share = known.grants.rt_share;
				entry->file_types = known.file_types;
			}
		}
		if (!merged.empty()) { // another one that runs stands for it
			for (Roster::Begun& b : merged) {
				deliver(std::move(b));
			}
			return B_OK;
		}
		Plan plan;
		plan.server = &s_;
		plan.launches = this;
		plan.id = id;
		plan.known = &known;
		plan.path = choice.path;
		plan.name = choice.path.substr(slash + 1);
		plan.request = &r;
		launch::Team team;
		const uint64_t made = make(c, r, plan, order, team);
		if (made == KAOS_REVOKED && turn == 0) {
			continue;
		}
		if (made != KAOS_OK) {
			log(choice.path + ": the launch failed, status " + std::to_string(made));
			s_.files.remove_tree("/tmp/" + plan.tmp);
			return give_up(made == KAOS_NO_MEMORY || made == KAOS_LIMIT ? B_NO_MEMORY
			                                                            : B_LAUNCH_FAILED);
		}
		std::vector<Launched> waiting;
		{
			const Hold hold(s_.lock);
			kaos_thread_info info{};
			(void)kcall(KAOS_SYS_THREAD_INFO, team.thread, reinterpret_cast<uint64_t>(&info));
			waiting = s_.roster.started(id, team.koid, info.koid);
		}
		answer(std::move(waiting), B_OK, int64(team.koid));
		look_after(id, team, plan.tmp);
		return B_OK;
	}
	return give_up(status);
}

// ---- The team -----------------------------------------------------------------------------------

void Launches::Plan::forget(kaos_koid_t koid) const
{
	const Hold hold(server->lock);
	if (const auto t = server->teams.find(koid); t != server->teams.end()) {
		close(t->second.domain);
		server->teams.erase(t);
	}
}

// Step 5: the domain is `init`'s child, so that it lives on when the registrar does not. What has
// to know its number is made here, and the roster's file has it before its first thread runs.
uint64_t Launches::Plan::domain(void* context, uint32_t authorities, kaos_handle_t& domain,
                                kaos_koid_t& koid)
{
	Plan& p = *static_cast<Plan*>(context);
	Server& s = *p.server;
	const Known& k = *p.known;
	const Caller c = me();
	std::memset(c.words, 0, 7 * sizeof(uint64_t));
	c.words[0] = authorities;
	if (p.service != nullptr) {
		c.words[5] = uint64_t{p.service->index} + 1;
		c.words[6] = p.service->attempt;
	}
	c.words[1] = p.service != nullptr    ? KAOS_CLASS_HELPER
	             : k.grants.trusted()    ? KAOS_CLASS_TOOL
	             : k.manifest.background ? KAOS_CLASS_BACKGROUND
	                                     : KAOS_CLASS_APPLICATION;
	kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().init,
	                                   KAOS_INIT_CREATE_DOMAIN, kaos_meta(7, 0), 0, 0);
	if (r.status != KAOS_OK || r.r1 != KAOS_INIT_DONE || kaos_meta_recv_caps(r.r2) != 1) {
		return r.status != KAOS_OK           ? r.status
		       : r.r1 == KAOS_INIT_NO_MEMORY ? uint64_t{KAOS_NO_MEMORY}
		                                     : uint64_t{KAOS_NO_RIGHTS};
	}
	koid = c.words[0];
	domain = c.words[kaos_meta_words(r.r2) - 1];
	const auto fail = [&](uint64_t status) {
		p.forget(koid);
		(void)kcall(KAOS_SYS_DOMAIN_KILL, domain, KAOS_EXIT_NOT_STARTED);
		return status;
	};

	c.words[0] = p.vfs_flags;
	c.words[1] = koid;
	r = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().startup.slot(KAOS_SLOT_VFS),
	                       KAOS_VFS_SESSION, kaos_meta(2, 0), 0, 0);
	if (r.status != KAOS_OK || r.r1 != KAOS_FS_DONE || kaos_meta_recv_caps(r.r2) != 1) {
		return fail(r.status != KAOS_OK ? r.status : uint64_t{KAOS_NO_MEMORY});
	}
	p.vfs = c.words[kaos_meta_words(r.r2) - 1];
	p.request->vfs = {.badge = p.vfs, .ready = true};
	if (k.grants.trusted()) { // what it starts for good is `init`'s too
		c.words[0] = koid;
		r = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().init, KAOS_INIT_FACTORY_BADGE,
		                       kaos_meta(1, 0), 0, 0);
		if (r.status != KAOS_OK || r.r1 != KAOS_INIT_DONE || kaos_meta_recv_caps(r.r2) != 1) {
			return fail(uint64_t{KAOS_NO_RIGHTS});
		}
		p.factory = c.words[kaos_meta_words(r.r2) - 1];
		p.grants.back().handle = p.factory; // make() has put it there
		p.grants.back().aux = koid;
	}

	uint64_t cookie = 0;
	{
		const Hold hold(s.lock);
		Server::Team t;
		t.grants = k.grants;
		t.domain = kcall(KAOS_SYS_CAP_COPY, domain,
		                 uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_DEBUG |
		                     KAOS_RIGHT_KILL | KAOS_RIGHT_GRANT)
		               .r1;
		t.name = p.name;
		t.path = p.path;
		t.exe = k.exe.image().id;
		t.mounts = p.lines;
		t.doors = 1;
		s.teams[koid] = std::move(t);
		cookie = s.next_door++;
		s.doors[cookie] = {.badge = koid, .team = koid};
		if (p.service != nullptr) {
			p.id = add_service(p, koid);
		} else if (Entry* const e = s.roster.change(p.id); e != nullptr) {
			e->team = koid;
		}
	}
	p.lookup = kcall(KAOS_SYS_BADGE_MINT, service::self().endpoint, koid).r1;
	if (p.lookup == 0 ||
	    BPrivate::mint(BPrivate::messenger_for(s.desk, cookie, true), &p.desk) != B_OK) {
		return fail(uint64_t{KAOS_NO_MEMORY});
	}
	p.request->lookup = p.lookup;
	p.request->registrar = p.desk;
	p.launches->write_roster();
	return KAOS_OK;
}

uint64_t Launches::make(const Caller& c, launch::Request& r, Plan& plan, const Order& order,
                        launch::Team& team)
{
	const Known& k = *plan.known;
	const bool tool = k.grants.trusted(), service = plan.service != nullptr;
	plan.vfs_flags = tool ? uint32_t{KAOS_VFS_SYSTEM} | KAOS_VFS_MAY_MOUNT : 0;
	plan.tmp = service ? std::string() : "team-" + std::to_string(random());
	const std::vector<std::string> home = k.grants.has(policy::Grant::Home) && !tool && !service
	                                          ? s_.files.directories("/home")
	                                          : std::vector<std::string>{};
	size_t left_out = 0;
	const bool opened = order.document.cap != nullptr && (k.manifest.flags & kArgvOnly) != 0;
	plan.lines = mounts_for({.place = k.place,
	                         .path = plan.path,
	                         .folder = k.folder,
	                         .tmp = plan.tmp,
	                         .grants = &k.grants,
	                         .home = home,
	                         .safe = s_.safe,
#ifdef KAOS_REGISTRAR_FLAW_SERVICE_MOUNTS
	                         .service = false},
#else
	                         .service = service},
#endif
	                        fs::kMountsMax - (opened ? 1 : 0), left_out);
	if (left_out != 0) {
		log(plan.path + " does not see " + std::to_string(left_out) + " directories of /home");
	}
	std::vector<launch::MountSpec> mounts;
	struct Closer {
		std::vector<launch::MountSpec>& all;
		~Closer()
		{
			for (launch::MountSpec& m : all) {
				close(m.directory);
			}
		}
	} const end{mounts};
	for (Mount& m : plan.lines) {
#ifdef KAOS_REGISTRAR_FLAW_WIDE_MOUNT
		m.rights |= KAOS_FS_WRITE;
#endif
		Exported e;
		if (s_.files.give(m.source, m.rights, m.create, e) != B_OK) {
			continue; // the volume does not have it, and the program finds it absent
		}
		mounts.push_back({.path = m.path.c_str(),
		                  .directory = e.badge,
		                  .rights = m.rights,
		                  .flags = 0,
		                  .volume = e.volume});
	}
	if (mounts.empty()) {
		return KAOS_INVALID; // not even /system
	}
	std::vector<std::string> argv{plan.path};
	argv.insert(argv.end(), order.argv.begin(), order.argv.end());
	std::string document;
	if (opened) { // it takes no refs: it sees the file under a name of its own
		OpenFile f;
		Exported e;
		constexpr uint32_t kMost =
		    uint32_t{KAOS_FS_READ} | KAOS_FS_WRITE | KAOS_FS_READ_ATTR | KAOS_FS_WRITE_ATTR;
		if (s_.files.open(order.document, KAOS_FS_READ, f) == B_OK &&
		    s_.files.give(f, f.info.rights & kMost, e) == B_OK) {
			document = std::string("/opened/1/") + order.document.name;
			mounts.push_back({.path = document.c_str(),
			                  .directory = e.badge,
			                  .rights = f.info.rights & kMost,
			                  .flags = 0,
			                  .volume = e.volume});
			argv.push_back(document);
		}
	}
	std::vector<const char*> words;
	words.reserve(argv.size());
	for (const std::string& a : argv) {
		words.push_back(a.c_str());
	}
	static constexpr const char* kEnvironment[] = {"HOME=/home", "PATH=/system/bin", "TMPDIR=/tmp"};
	static constexpr launch::DescriptorSpec kDescriptors[] = {
	    {.fd = 0, .kind = KAOS_FD_NULL, .record = 0, .status_flags = 0},
	    {.fd = 1, .kind = KAOS_FD_LOG, .record = 1, .status_flags = 1},
	    {.fd = 2, .kind = KAOS_FD_LOG, .record = 1, .status_flags = 1}};
	r.path = plan.path.c_str();
	r.name = plan.name.c_str();
	r.signature = k.manifest.signature.c_str();
	r.cwd =
	    std::ranges::any_of(plan.lines, [&](const Mount& m) { return beneath(order.cwd, m.path); })
	        ? order.cwd.c_str()
	        : "/";
	r.argv = words.data();
	r.argc = uint32_t(words.size());
	r.envp = kEnvironment;
	r.envc = uint32_t(std::size(kEnvironment));
	if (service) {
		r.flags = KAOS_STARTUP_SERVICE;
		r.envp = nullptr; // it has no home, and no /tmp
		r.envc = 0;
		constexpr uint32_t kPass = uint32_t{KAOS_RIGHT_CALL} | KAOS_RIGHT_GRANT;
		plan.grants.push_back({"init", plan.service->init, kPass, KAOS_KIND_BADGE});
		plan.grants.push_back(
		    {"control", plan.service->control, KAOS_RIGHT_WAIT, KAOS_KIND_SIGNAL});
		if (plan.service->endpoint != 0) {
			plan.grants.push_back(
			    {"service", plan.service->endpoint,
				 uint32_t{KAOS_RIGHT_REPLY} | KAOS_RIGHT_MANAGE | KAOS_RIGHT_GRANT,
				 KAOS_KIND_ENDPOINT});
		}
	}
	r.launch_flags = k.manifest.flags;
	r.authorities = service                            ? plan.service->authorities
	                : k.grants.has(policy::Grant::Jit) ? uint32_t{KAOS_AUTH_MINT_EXEC}
	                                                   : 0;
	r.mounts = mounts.data();
	r.mount_count = uint32_t(mounts.size());
	r.descriptors = kDescriptors;
	r.descriptor_count = uint32_t(std::size(kDescriptors));
	if (tool) { // the slots are counted before domain() has what it is
		plan.grants.push_back(
		    {"domain-factory", 0, uint32_t{KAOS_RIGHT_CALL} | KAOS_RIGHT_GRANT, KAOS_KIND_BADGE});
	}
	r.grants = plan.grants.data();
	r.grant_count = uint32_t(plan.grants.size());
	r.syslog.badge = service::self().startup.slot(KAOS_SLOT_SYSLOG);
	kaos_handle_t debug = 0;
	(void)service::lookup(c, "application/x-vnd.kaos-debug_server", 0, debug);
	r.debug.badge = debug;
	r.sched = kcall(KAOS_SYS_SCHED_CREATE, KAOS_SCHED_TIMESHARE, kTeamPriority).r1;
	r.domains = {.make = Plan::domain, .context = &plan};
	const uint64_t status = launcher_.start(r, c, const_cast<Known&>(k).exe, team);
	close(r.sched);
	close(debug);
	r.sched = r.debug.badge = 0; // the caller's request outlives what is this function's
	r.cwd = nullptr;
	r.argv = nullptr;
	r.mounts = nullptr;
	r.grants = nullptr;
	r.argc = r.mount_count = r.grant_count = 0;
	plan.grants.clear();
	return status;
}

// ---- Until it ends ------------------------------------------------------------------------------

void Launches::look_after(uint64 id, const launch::Team& team, const std::string& tmp)
{
	const Hold all(watches_lock_);
	Watch* w = nullptr;
	for (Watch& each : watches_) {
		const Hold hold(each.lock);
		if (each.teams.size() < kWatchMax) {
			w = &each;
			break;
		}
	}
	if (w == nullptr) {
		w = &watches_.emplace_back();
		w->owner = this;
		w->set = kcall(KAOS_SYS_WAITSET_CREATE).r1;
		w->bell = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
		(void)kcall(KAOS_SYS_WAITSET_WATCH, w->set, w->bell, 1, 0);
		start_thread(watch, reinterpret_cast<uint64_t>(w), kPriority, "teams");
	}
	{
		const Hold hold(w->lock);
		w->teams[team.koid] = {.id = id,
		                       .team = team,
		                       .tmp = tmp,
		                       .register_until = service::now(*me().support) + kRegisterTime};
	}
	(void)kcall(KAOS_SYS_WAITSET_WATCH, w->set, team.domain, KAOS_WS_ENDED, team.koid);
	(void)kcall(KAOS_SYS_SIGNAL_RAISE, w->bell, 1);
}

void Launches::watch(uint64_t watch)
{
	Watch& w = *reinterpret_cast<Watch*>(watch);
	Launches& l = *w.owner;
	const Caller c = me();
	for (;;) {
		uint64_t until = 0;
		std::vector<uint64> silent;
		{
			const uint64_t now = service::now(*c.support);
			const Hold hold(w.lock);
			for (auto& [koid, t] : w.teams) {
				if (t.register_until != 0 && t.register_until <= now) {
					t.register_until = 0;
					silent.push_back(t.id);
				}
				if (t.register_until != 0 && (until == 0 || t.register_until < until)) {
					until = t.register_until;
				}
			}
		}
		for (const uint64 id : silent) { // it is no application, or it hangs
			const Hold hold(l.s_.lock);
			l.s_.roster.drop_queue(id);
		}
		kaos_wait_event events[8];
		const kaos_sysret r = kcall(KAOS_SYS_WAITSET_WAIT, w.set,
		                            reinterpret_cast<uint64_t>(events), std::size(events), until);
		for (uint64_t i = 0; r.status == KAOS_OK && i < r.r1; i++) {
			if (events[i].cookie == 0) {
				(void)kcall(KAOS_SYS_SIGNAL_WAIT, w.bell, 1, 1); // takes it
				continue;
			}
			std::optional<Watched> over;
			{
				const Hold hold(w.lock);
				const auto t = w.teams.find(events[i].cookie);
				if (t != w.teams.end() && !service::domain_lives(t->second.team.domain)) {
					over = std::move(t->second);
					w.teams.erase(t);
				}
			}
			if (over) {
				(void)kcall(KAOS_SYS_WAITSET_WATCH, w.set, over->team.domain, 0, 0);
				l.ended(std::move(*over));
			}
		}
	}
}

void Launches::ended(Watched&& w)
{
	launch::Failure why;
	if (w.team.status != 0 && launcher_.read_failure(w.team, why)) {
		log("team " + std::to_string(w.team.koid) + " did not start: stage " +
		    std::to_string(why.stage) + ", error " + std::to_string(why.error) + " " + why.text);
	}
	Entry over;
	std::vector<Launched> waiting;
	{
		const Hold hold(s_.lock);
		if (const Entry* const e = s_.roster.by_team(w.team.koid); e != nullptr) {
			over = *e;
		}
		const auto t = s_.teams.find(w.team.koid);
		// Its children may have its badge still: then what it was given is needed on.
		const bool children = t != s_.teams.end() && !t->second.badge_gone;
		waiting = s_.roster.ended(w.team.koid, children, system_time());
		if (t != s_.teams.end()) {
			close(t->second.domain);
			t->second.domain = 0;
			if (!children) {
				s_.teams.erase(t);
			}
		}
	}
	answer(std::move(waiting), B_LAUNCH_FAILED, -1);
	if (over.state == State::Running) {
		BMessage notice = notice_of(kSomeAppQuit, over);
		(void)BMessenger(s_.desk).SendMessage(&notice, static_cast<BHandler*>(nullptr),
		                                      bigtime_t{1'000'000});
	}
	launch::Launcher::close(w.team);
	if (!w.tmp.empty()) {
		s_.files.remove_tree("/tmp/" + w.tmp);
	}
	write_roster();
}

// ---- The files (§3.5, LLD-03.5 §3.3) ------------------------------------------------------------

void Launches::write_roster()
{
	const Hold one(file_lock_);
	BMessage file;
	{
		const Hold hold(s_.lock);
		if (s_.roster.to(file, s_.boot) != B_OK) {
			return;
		}
	}
	std::string flat(size_t(file.FlattenedSize()), '\0');
	if (file.Flatten(flat.data(), ssize_t(flat.size())) == B_OK) {
		const status_t r = s_.files.replace(kRosterFile, flat, false);
		if (r != B_OK && !told_) {
			told_ = true;
			log("the roster cannot be kept, so a new registrar will not know who runs: " +
			    std::to_string(r));
		}
	}
}

status_t Launches::change_policy(const BMessage& message, BMessage& reply)
{
	enum : int32 { kList = 0, kSet = 1, kForget = 2, kForgetAll = 3 };
	const int32 op = message.GetInt32("op", -1);
	const std::string signature = message.GetString("signature", "");
	const std::string path = message.GetString("path", "");
	std::string folder;
	{
		const Hold hold(policy_lock_);
		if (op == kList) {
			BMessage all;
			const status_t s = policy_.to(all);
			return s == B_OK ? reply.AddMessage("policy", &all) : s;
		}
		if (op == kForgetAll) {
			while (!policy_.records.empty()) {
				policy_.forget(policy_.records.size() - 1);
			}
			return write_policy();
		}
		if (op != kSet && op != kForget) {
			return B_BAD_VALUE;
		}
		const auto r = std::ranges::find_if(policy_.records, [&](const policy::Record& each) {
			return each.program.path == path && each.program.signature == signature;
		});
		if (r == policy_.records.end()) {
			return B_NAME_NOT_FOUND;
		}
		if (op == kForget) {
			policy_.forget(size_t(r - policy_.records.begin()));
			return write_policy();
		}
		policy::Need need;
		const int32 answer = message.GetInt32("answer", -1);
		if (!policy::parse_need(message.GetString("need", ""), need) || answer < 0 || answer > 2) {
			return B_BAD_VALUE;
		}
		r->set(need.text, policy::Answer(answer), int64(real_time_clock()));
		folder = r->folder;
		if (const status_t s = write_policy(); s != B_OK) {
			return s;
		}
	}
	const Hold hold(s_.lock);
	const std::vector<const Entry*> run = s_.roster.all();
	return reply.AddBool(
	    "running", std::ranges::any_of(run, [&](const Entry* e) { return e->folder == folder; }));
}

status_t Launches::write_policy()
{
	BMessage file;
	if (const status_t s = policy_.to(file); s != B_OK) {
		return s;
	}
	std::string flat(size_t(file.FlattenedSize()), '\0');
	status_t s = file.Flatten(flat.data(), ssize_t(flat.size()));
	s = s == B_OK ? s_.files.replace(kPolicyFile, flat, true) : s;
	if (s != B_OK) {
		log("the policy file cannot be written");
	}
	return s;
}

// §4.10. Before any thread: whoever calls waits in the kept endpoint.
void Launches::take_over()
{
	std::string text;
	BMessage file;
	const Caller c = me();
	if (s_.files.read(kRosterFile, kFileMax, text) == B_OK &&
	    file.Unflatten(text.data(), ssize_t(text.size())) == B_OK) {
		(void)s_.roster.from(file, s_.boot);
	}
	std::vector<kaos_koid_t> known;
	std::vector<std::pair<uint64, launch::Team>> alive;
	const std::vector<kaos_koid_t> served = service_teams(c);
	const auto claim = [&](kaos_koid_t koid) -> kaos_handle_t {
		c.words[0] = koid;
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().init,
		                                         KAOS_INIT_CLAIM_DOMAIN, kaos_meta(1, 0), 0, 0);
		return r.status == KAOS_OK && r.r1 == KAOS_INIT_DONE && kaos_meta_recv_caps(r.r2) == 1
		           ? c.words[kaos_meta_words(r.r2) - 1]
				   : 0;
	};
	for (const kaos_koid_t koid : s_.roster.kept()) {
		const Entry* const e = s_.roster.by_team(koid);
		if (e->spawned) {
			s_.roster.forget(koid); // it registers again, with its parent's badge
			continue;
		}
		Server::Team t;
		for (const std::string& g : e->grants) {
			if (policy::Need need; policy::parse_need(g, need)) {
				t.grants.add(need);
			}
		}
		t.grants.rt_share = e->rt_share;
		t.path = e->path;
		t.name = e->path.substr(e->path.rfind('/') + 1);
		if ((e->flags & kService) != 0 && e->alive() && std::ranges::contains(served, koid)) {
			s_.teams[koid] = std::move(t); // `init` watches it, and its badge's end is seen here
			continue;
		}
		launch::Team team{.domain = e->alive() ? claim(koid) : 0, .koid = koid};
		if (team.domain != 0) {
			t.domain = kcall(KAOS_SYS_CAP_COPY, team.domain,
			                 uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_DEBUG |
			                     KAOS_RIGHT_KILL | KAOS_RIGHT_GRANT)
			               .r1;
			alive.emplace_back(e->id, team);
			known.push_back(koid);
		} else {
			(void)s_.roster.ended(koid, true, system_time());
		}
		s_.teams[koid] = std::move(t);
	}
	// One that is not in the file has no thread yet, and nobody who waits for it.
	std::vector<kaos_koid_t> strangers;
	for (kaos_koid_t after = 0;;) {
		c.words[0] = after;
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().init,
		                                         KAOS_INIT_LIST_DOMAINS, kaos_meta(1, 0), 0, 0);
		const uint64_t n = r.status == KAOS_OK && r.r1 == KAOS_INIT_DONE ? c.words[0] : 0;
		if (n == 0 || n > KAOS_INIT_LIST_MAX) {
			break;
		}
		for (uint64_t i = 1; i <= n; i++) {
			after = c.words[i];
			if (!std::ranges::contains(known, after)) {
				strangers.push_back(after);
			}
		}
	}
	for (const kaos_koid_t koid : strangers) {
		kaos_handle_t domain = claim(koid);
		(void)kcall(KAOS_SYS_DOMAIN_KILL, domain, KAOS_EXIT_NOT_STARTED);
		close(domain);
	}
	for (const auto& [id, team] : alive) {
		look_after(id, team, {});
	}
	if (!alive.empty()) {
		log("the registrar has started again; " + std::to_string(alive.size()) + " programs run");
	}
}

} // namespace kaos::registrar
