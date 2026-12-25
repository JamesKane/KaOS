// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-03.4 §8 on the host: what a request must have, the MIME database's rules, which file is the
// program, and the roster.
#include "../../../system/servers/registrar/lookups.hpp"
#include "../../../system/servers/registrar/mime.hpp"
#include "../../../system/servers/registrar/mounts.hpp"
#include "../../../system/servers/registrar/programs.hpp"
#include "../../../system/servers/registrar/recent.hpp"
#include "../../../system/servers/registrar/requests.hpp"
#include "../../../system/servers/registrar/roster.hpp"

#include <AppDefs.h>
#include <TypeConstants.h>
#include <algorithm>
#include <kaos/debugclient/protocol.h>
#include <kaos/fs/protocol.h>
#include <kaos/ktest/ktest.hpp>
#include <map>
#include <random>
#include <set>
#include <string>

namespace BPrivate {
status_t copy_handle(kaos_handle_t handle, kaos_handle_t& copy); // libbe's
kaos_handle_t signal_create();
status_t copy_handle(kaos_handle_t, kaos_handle_t& copy)
{
	copy = signal_create(); // any handle that the host's kit can close
	return B_OK;
}
} // namespace BPrivate

using namespace kaos::registrar;
using kaos::policy::Place;

namespace {

constexpr type_code kTypes[] = {B_STRING_TYPE, B_INT32_TYPE,   B_INT64_TYPE,
                                B_UINT32_TYPE, B_BOOL_TYPE,    B_REF_TYPE,
                                B_HANDLE_TYPE, B_MESSAGE_TYPE, B_MESSENGER_TYPE};

// One item of that type. A handle and a messenger are taken by their type alone, so theirs is raw.
void add(BMessage& m, const char* name, type_code type)
{
	const entry_ref ref(1, 2, "file");
	const BMessage inner('innr');
	const uint64 raw[4]{};
	status_t status = B_OK;
	switch (type) {
	case B_STRING_TYPE:
	case B_ANY_TYPE:
		status = m.AddString(name, "text");
		break;
	case B_REF_TYPE:
		status = m.AddRef(name, &ref);
		break;
	case B_MESSAGE_TYPE:
		status = m.AddMessage(name, &inner);
		break;
	case B_MESSENGER_TYPE:
		status = m.AddMessenger(name, BMessenger());
		break;
	case B_HANDLE_TYPE:
		status = m.AddHandle(name, 5);
		break;
	case B_BOOL_TYPE:
		status = m.AddBool(name, true);
		break;
	case B_INT32_TYPE:
	case B_UINT32_TYPE:
		status = m.AddData(name, type, raw, 4);
		break;
	default:
		status = m.AddData(name, type, raw, 8);
		break;
	}
	if (status != B_OK) {
		(void)m.AddString("could not add", name);
	}
}

// A request that has all it needs; `but` is left out, or has `type`, or is there twice.
BMessage request(const Request& r, const char* but = nullptr, type_code type = 0,
                 bool twice = false)
{
	BMessage m(r.what);
	bool either = false;
	for (const Field& f : r.fields) {
		const bool this_one = but != nullptr && std::string_view(but) == f.name;
		if (f.rule == Rule::Either) {
			// The first of them; or the one that is asked about.
			if (either || (but != nullptr && !this_one && [&] {
				    for (const Field& g : r.fields) {
					    if (g.rule == Rule::Either && std::string_view(but) == g.name) {
						    return true;
					    }
				    }
				    return false;
			    }())) {
				continue;
			}
			either = true;
		}
		if (this_one && type == 0 && !twice) {
			continue;
		}
		add(m, f.name, this_one && type != 0 ? type : f.type);
		if (this_one && twice) {
			add(m, f.name, f.type);
		}
	}
	return m;
}

} // namespace

KTEST_CASE(reg, fields)
{
	std::set<uint32> seen;
	for (const Request& r : requests()) {
		CHECK(seen.insert(r.what).second && find_request(r.what) == &r);
		CHECK_MSG(check(request(r), r) == B_OK, "a request that has everything is refused");
		for (const Field& f : r.fields) {
			const status_t without = check(request(r, f.name), r);
			const bool must = f.rule == Rule::One || f.rule == Rule::Some;
			CHECK_MSG(without == (must || f.rule == Rule::Either ? B_BAD_VALUE : B_OK), f.name);
			for (const type_code type : kTypes) {
				if (type != f.type && f.type != B_ANY_TYPE) {
					CHECK_MSG(check(request(r, f.name, type), r) == B_BAD_VALUE,
					          "a field of the wrong type is taken");
				}
			}
			const bool one = f.rule != Rule::Many && f.rule != Rule::Some;
			CHECK_MSG(check(request(r, f.name, 0, true), r) == (one ? B_BAD_VALUE : B_OK), f.name);
		}
		BMessage more = request(r);
		(void)more.AddInt32("a newer kit's", 1);
		CHECK(check(more, r) == B_OK);
	}
	CHECK(find_request('nope') == nullptr);
	// Two of which one is wanted.
	BMessage both(kLaunch);
	add(both, "type", B_STRING_TYPE);
	add(both, "ref", B_REF_TYPE);
	CHECK(check(both, *find_request(kLaunch)) == B_BAD_VALUE);
}

// ---- The MIME database
// ----------------------------------------------------------------------------

namespace {

class Memory : public mime::Store
{
  public:
	using File = std::map<std::string, mime::Value>;
	std::map<std::pair<mime::Layer, std::string>, File> files;

	status_t read(mime::Layer layer, const std::string& type, const char* which,
	              mime::Value& out) const override
	{
		const auto f = files.find({layer, type});
		if (f == files.end() || !f->second.contains(which)) {
			return B_ENTRY_NOT_FOUND;
		}
		out = f->second.at(which);
		return B_OK;
	}
	status_t write(mime::Layer layer, const std::string& type, const char* which,
	               const mime::Value& value) override
	{
		if (layer == mime::Layer::System) {
			return B_READ_ONLY_DEVICE;
		}
		files[{layer, type}][which] = value;
		return B_OK;
	}
	status_t remove(mime::Layer layer, const std::string& type, const char* which) override
	{
		const auto f = files.find({layer, type});
		return f != files.end() && f->second.erase(which) != 0 ? B_OK : B_ENTRY_NOT_FOUND;
	}
	status_t make(mime::Layer layer, const std::string& type) override
	{
		return files.try_emplace({layer, type}).second ? B_OK : B_FILE_EXISTS;
	}
	status_t unmake(mime::Layer layer, const std::string& type) override
	{
		return files.erase({layer, type}) != 0 ? B_OK : B_ENTRY_NOT_FOUND;
	}
	bool has(mime::Layer layer, const std::string& type) const override
	{
		return files.contains({layer, type});
	}
};

mime::Value app(const char* signature)
{
	return {'MSIG', std::string(signature) + '\0'};
}

} // namespace

KTEST_CASE(reg_mime, names)
{
	std::string out;
	CHECK(mime::check_type("Text/X-Source.Code", out) && out == "text/x-source.code");
	CHECK(mime::check_type("image", out) && out == "image");
	CHECK(mime::check_type("application/x-vnd.Be!#$&-^_.+x", out));
	CHECK(mime::check_type(std::string(127, 'a') + "/" + std::string(127, 'b'), out));
	const std::string nul("text/a\0b", 8);
	for (const std::string& bad :
	     {std::string(), std::string("/"), std::string("text/"), std::string("/plain"),
	      std::string("text/../../etc"), std::string("../x"), std::string("text/.."),
	      std::string("text/."), std::string("text/.hidden"), std::string("..."),
	      std::string("a/b/c"), std::string("text//plain"), std::string("te xt/plain"),
	      std::string("text/pl\nain"), std::string("text/\xc3\xa9"), std::string("text\\plain"),
	      std::string(128, 'a') + "/b", "a/" + std::string(128, 'b'), nul}) {
		CHECK_MSG(!mime::check_type(bad, out) && out.empty(), "a name that is no type is a path");
	}
	CHECK(mime::supertype("text/plain") == "text" && mime::supertype("text").empty());
}

KTEST_CASE(reg_mime, layers)
{
	Memory files;
	mime::Database db(files);
	files.files[{mime::Layer::System, "text/plain"}] = {
	    {"META:PREF_APP", app("application/x-vnd.kaos-edit")},
	    {"META:S:DESC", {'MSDC', std::string("Text\0", 5)}}};
	files.files[{mime::Layer::System, "text"}] = {
	    {"META:PREF_APP", app("application/x-vnd.kaos-any")}};
	CHECK(db.preferred("text/plain") == "application/x-vnd.kaos-edit");
	CHECK(db.preferred("text/x-other") == "application/x-vnd.kaos-any");
	CHECK(db.preferred("image/png").empty());
	// The user's comes first, and one that they removed does not show the system's.
	CHECK(db.set("text/plain", "META:PREF_APP", app("application/x-vnd.mine")) == B_OK);
	CHECK(db.preferred("text/plain") == "application/x-vnd.mine");
	CHECK(db.unset("text/plain", "META:PREF_APP") == B_OK);
	mime::Value v;
	CHECK(db.get("text/plain", "META:PREF_APP", v) == B_ENTRY_NOT_FOUND);
	CHECK(db.preferred("text/plain") == "application/x-vnd.kaos-any"); // its supertype's
	CHECK(db.get("text/plain", "META:S:DESC", v) == B_OK);
	// What nobody else has leaves nothing behind.
	CHECK(db.set("a/b", "META:S:DESC", {'MSDC', "x"}) == B_OK);
	CHECK(db.unset("a/b", "META:S:DESC") == B_OK);
	CHECK((files.files[{mime::Layer::User, "a/b"}].empty()));
	// Wrong names and types.
	CHECK(db.set("a/b", "META:NOTHING", {'MSDC', "x"}) == B_BAD_VALUE);
	CHECK(db.set("a/b", "META:S:DESC", {B_INT32_TYPE, "xxxx"}) == B_BAD_VALUE);
	CHECK(db.set("a/b", "META:PPATH", {'MPTH', "/x"}) == B_BAD_VALUE);
	// A type of the system's that is deleted, and is installed again.
	CHECK(db.uninstall("text/plain") == B_OK);
	CHECK(db.get("text/plain", "META:S:DESC", v) == B_ENTRY_NOT_FOUND);
	CHECK(db.install("text/plain") == B_OK);
	CHECK(db.uninstall("no/type") == B_ENTRY_NOT_FOUND);
	CHECK(db.install("a/new") == B_OK && db.install("a/new") == B_FILE_EXISTS);
	CHECK(db.uninstall("a/new") == B_OK && !files.has(mime::Layer::User, "a/new"));
}

KTEST_CASE(reg_mime, guess)
{
	Memory files;
	mime::Database db(files);
	const auto rule = [](const char* text) { return mime::Value{B_STRING_TYPE, text}; };
	const auto names = [](const char* one) {
		BMessage m;
		(void)m.AddString("extensions", one);
		std::string flat(size_t(m.FlattenedSize()), '\0');
		(void)m.Flatten(flat.data(), ssize_t(flat.size()));
		return mime::Value{B_MESSAGE_TYPE, flat};
	};
	files.files[{mime::Layer::System, "image/gif"}] = {{"META:SNIFF_RULE", rule("0.8 ('GIF8')")}};
	files.files[{mime::Layer::System, "text/html"}] = {
	    {"META:SNIFF_RULE", rule("0.4 [0:64] (-i '<html')")}, {"META:EXTENS", names("html")}};
	files.files[{mime::Layer::System, "text/x-page"}] = {
	    {"META:SNIFF_RULE", rule("0.6 ('<html page')")}};
	// One that wants every file, and a name of a type that is the system's.
	const mime::Claimant greedy{"application/x-vnd.greedy",
	                            "application/x-vnd.greedy",
	                            Place::Elsewhere,
	                            "/home/greedy",
	                            {"text/html", "application/x-own"}};
	const auto claim = [&](const char* type, const char* which, const mime::Value& v) {
		CHECK(db.claim(greedy, type, which, v) == B_OK);
	};
	claim("application/x-own", "META:SNIFF_RULE", rule("1.0 [0:4000] (0x00 & 0x00)"));
	claim("application/x-own", "META:EXTENS", names(".OWN"));
	claim("text/html", "META:SNIFF_RULE", rule("1.0 [0:4000] (0x00 & 0x00)"));
	CHECK(db.claim(greedy, "image/gif", "META:EXTENS", names("txt")) == B_NOT_ALLOWED);
	std::vector<mime::Kind> kinds;
	for (const char* const type : {"image/gif", "text/html", "text/x-page", "application/x-own"}) {
		kinds.push_back(db.kind(type));
	}
	const auto is = [&](std::string_view name, std::string_view start) {
		return mime::guess(kinds, name, std::as_bytes(std::span(start.data(), start.size())));
	};
	CHECK_MSG(is("a", "GIF89a") == "image/gif", "a claimed rule takes the system's files");
	CHECK(is("a.own", "GIF89a") == "image/gif");
	CHECK(is("a", "<HTML>") == "text/html");
	CHECK(is("a", "<html page>") == "text/x-page"); // the higher priority
	CHECK(is("a.HTML", "nothing") == "text/html");
	CHECK(is("a.own", "words") == "application/x-own");
	CHECK_MSG(is("a", "words") == "text/plain", "a claimed rule takes every text");
	CHECK(is("a", "\x01\x02") == "application/x-own"); // what would be nothing else
	CHECK(is("a", "") == "application/octet-stream");
	CHECK(is("a.gif", "\x7f"
	                  "ELF\x02") == "application/x-vnd.be-elfexecutable");
	// The program's word about a type of the system's does not make that one weaker.
	claim("text/html", "META:EXTENS", names("page"));
	CHECK(db.kind("text/html").extensions == std::vector<std::string>{"html"});
	CHECK(!db.kind("text/html").rule_claimed);
}

KTEST_CASE(reg_mime, claims)
{
	const mime::Claimant viewer{"application/x-vnd.view",
	                            "application/x-vnd.view",
	                            Place::Apps,
	                            "/apps/View/View",
	                            {"application/pdf"}};
	const mime::Claimant mail{"application/x-vnd.view~0123456789abcdef",
	                          "application/x-vnd.view",
	                          Place::Elsewhere,
	                          "/home/mail",
	                          {"application/pdf", "text/plain"}};
	const mime::Claimant second{"application/x-vnd.two",
	                            "application/x-vnd.two",
	                            Place::Apps,
	                            "/apps/Two",
	                            {"application/pdf"}};
	for (const bool mail_first : {true, false}) {
		Memory files;
		mime::Database db(files);
		files.files[{mime::Layer::System, "text/plain"}] = {
		    {"META:PREF_APP", app("application/x-vnd.kaos-edit")}};
		const auto claim = [&](const mime::Claimant& who, const char* its) {
			CHECK(db.claim(who, "application/pdf", "META:PREF_APP", app(its)) == B_OK);
		};
		if (mail_first) {
			claim(mail, "mail");
			CHECK(db.preferred("application/pdf") == "mail");
		}
		claim(viewer, "viewer");
		claim(second, "second");
		if (!mail_first) {
			claim(mail, "mail");
		}
		CHECK_MSG(db.preferred("application/pdf") == "viewer",
		          "a program outside /apps has the documents of one inside");
		// Never what the system or the user has set.
		CHECK(db.claim(mail, "text/plain", "META:PREF_APP", app("mail")) == B_OK);
		CHECK(db.preferred("text/plain") == "application/x-vnd.kaos-edit");
		// Its own type, and none that it has nothing to do with.
		CHECK(db.claim(viewer, "application/x-vnd.view", "META:S:DESC", {'MSDC', "V"}) == B_OK);
		CHECK(db.claim(viewer, "image/png", "META:PREF_APP", app("viewer")) == B_NOT_ALLOWED);
		CHECK(db.withdraw(viewer, "image/png", "META:PREF_APP") == B_NOT_ALLOWED);
		// A change keeps its turn; a new registrar knows all of it.
		claim(viewer, "viewer2");
		CHECK(db.preferred("application/pdf") == "viewer2");
		BMessage kept('KCLS');
		CHECK(db.to(kept) == B_OK);
		mime::Database again(files);
		again.from(kept);
		// The program goes, and its claims with it.
		again.sweep([](const std::string& path) { return path != "/apps/View/View"; });
		CHECK(again.preferred("application/pdf") == "second");
		mime::Value v;
		CHECK(again.get("application/x-vnd.view", "META:S:DESC", v) == B_ENTRY_NOT_FOUND);
		CHECK(again.withdraw(second, "application/pdf", "META:PREF_APP") == B_OK);
		CHECK(again.preferred("application/pdf") == "mail");
		again.sweep([](const std::string&) { return false; });
		CHECK(again.preferred("application/pdf").empty());
	}
}

// ---- Which file is the program
// ---------------------------------------------------------------------

KTEST_CASE(reg, recent)
{
	Recents all;
	const auto add = [&](const char* path, const char* folder, const char* type = "text/plain") {
		all.add(0, {.path = path,
		            .node = 1,
		            .made = 2,
		            .folder = folder,
		            .signature = std::string("application/x-vnd.") + folder,
		            .type = type,
		            .rights = 3});
	};
	const auto names = [&](const Recents::Wanted& w) {
		std::string text;
		for (const Recent& r : all.list(0, w)) {
			text += r.path;
		}
		return text;
	};
	const std::string one = "one", two = "two";
	add("/a", "one");
	add("/b", "one", "image/gif");
	add("/c", "two");
	add("/a", "one"); // again: the newest
	CHECK_MSG(names({.folder = &one, .signature = {}, .types = {}}) == "/a/b",
	          "a program sees what another opened");
	CHECK(names({}) == "/a/c/b");
	add("/b", "two", "image/gif"); // the same file, by two programs: once for the user
	CHECK(names({}) == "/b/a/c");
	CHECK(names({.folder = nullptr, .signature = "application/x-vnd.one", .types = {}}) == "/a/b");
	CHECK(names({.folder = nullptr, .signature = {}, .types = {"text"}}) == "/a/c");
	CHECK(names({.folder = nullptr, .signature = {}, .types = {"text/plain", "image"}}) ==
	      "/b/a/c");
	CHECK(names({.folder = nullptr, .signature = {}, .types = {"tex"}}).empty());
	CHECK(all.list(3, {}).empty() && all.list(-1, {}).empty() && all.list(1, {}).empty());

	BMessage file;
	Recents again;
	CHECK(all.to(file) == B_OK && again.from(file));
	const std::vector<Recent> back = again.list(0, {.folder = &two, .signature = {}, .types = {}});
	CHECK(back.size() == 2 && back[0].path == "/b" && back[0].rights == 3 && back[0].made == 2 &&
	      back[0].node == 1 && back[0].type == "image/gif");
	BMessage bad;
	(void)bad.AddInt32("kind", 0);
	(void)bad.AddString("path", "no/path");
	(void)file.AddMessage("entry", &bad);
	CHECK(!again.from(file) && again.list(0, {}).empty());

	// One that adds without an end has the others' entries stay.
	for (int i = 0; i < 1000; i++) {
		add(("/many/" + std::to_string(i)).c_str(), "greedy");
	}
	CHECK_MSG(names({.folder = &one, .signature = {}, .types = {}}) == "/a/b",
	          "one program pushes out the others' entries");
	CHECK(all.list(0, {}).size() == kRecentMax - 1); // `/b` is there twice
}
KTEST_CASE(reg, resolve)
{
	const std::string s = "application/x-vnd.kaos-mail";
	const std::vector<Candidate> all = {
	    {Place::Elsewhere, "/home/Mail", s, {9, 9, 9, 9}, false},
	    {Place::Apps, "/apps/Mail 1/Mail", s, {1, 0, 0, 0}, false},
	    {Place::Apps, "/apps/Mail 2/Mail", s, {1, 2, 0, 0}, false},
	    {Place::System, "/system/apps/Other", "application/x-vnd.other", {5, 0, 0, 0}, false},
	    {Place::System, "/home/Desktop/Trash/Mail", s, {9, 0, 0, 0}, true},
	};
	const auto found = choose(s, all);
	REQUIRE(found.size() == 3);
	CHECK_MSG(found[0]->path == "/apps/Mail 2/Mail", "a copy in /home takes a program's place");
	CHECK(found[1]->path == "/apps/Mail 1/Mail" && found[2]->path == "/home/Mail");
	CHECK(choose("application/x-vnd.nobody", all).empty() && choose("", all).empty());
}

// ---- The roster
// ------------------------------------------------------------------------------------

namespace {

struct Told {
	status_t status = B_ERROR;
	int64 team = -1;
	bool running = false;
	int times = 0;
};
Launched tell(Told& told)
{
	return [&told](status_t status, int64 team, bool running) {
		told = {status, team, running, told.times + 1};
	};
}
Roster::Wanted wanted(const char* signature, uint32 flags, Exe exe, Told& told)
{
	Roster::Wanted w;
	w.signature = w.folder = signature;
	w.found = true;
	w.exe = exe;
	w.path = "/apps/x";
	w.flags = flags;
	w.answer = tell(told);
	return w;
}
Roster::Registering says(const char* signature, kaos_koid_t team, kaos_koid_t badge,
                         uint32 flags = kSingle)
{
	Roster::Registering r;
	r.signature = signature;
	r.flags = flags;
	r.team = team;
	r.badge = badge;
	r.thread = team + 1000;
	return r;
}
void answer(std::vector<Launched>&& all, status_t status, int64 team)
{
	for (Launched& l : all) {
		l(status, team, false);
	}
}

constexpr const char* kMail = "application/x-vnd.mail";
constexpr const char* kEdit = "application/x-vnd.edit";

} // namespace

KTEST_CASE(reg_roster, single)
{
	// A second launch while the first one still loads: one entry, both are told its team, and the
	// messages of both come once and in order.
	for (const uint32 mode : {kSingle, kExclusive, kMultiple}) {
		Roster roster;
		Told a, b;
		Roster::Wanted first = wanted(kMail, mode, {1, 10}, a);
		first.messages.emplace_back(BMessage('one!'));
		// The exclusive one is another file with the same signature.
		Roster::Wanted second = wanted(kMail, mode, {1, mode == kSingle ? 10 : 11}, b);
		second.messages.emplace_back(BMessage('two!'));
		const Roster::Begun x = roster.begin(std::move(first), 0);
		const Roster::Begun y = roster.begin(std::move(second), 0);
		REQUIRE(x.id != 0);
		CHECK_MSG((y.id == 0) == (mode != kMultiple), "a program that starts once starts twice");
		if (y.id != 0) {
			continue;
		}
		CHECK(!y.running && y.status == B_ALREADY_RUNNING && b.times == 0);
		answer(roster.started(x.id, 50, 1050), B_OK, 50);
		CHECK(a.team == 50 && b.team == 50 && a.times == 1 && b.times == 1);
		const Roster::Registered r = roster.enroll(says(kMail, 50, 50), 0);
		CHECK(r.status == B_OK && r.fresh && !r.spawned && r.queue.size() == 2);
		CHECK(r.queue.size() == 2 && r.queue[0].what == 'one!' && r.queue[1].what == 'two!');
		// Now it runs: the caller sends.
		Told c;
		Roster::Wanted third = wanted(kMail, mode, {1, 10}, c);
		third.messages.emplace_back(BMessage('tre!'));
		Roster::Begun z = roster.begin(std::move(third), 0);
		CHECK(z.id == 0 && z.running && z.team == 50 && z.messages.size() == 1 && z.answer);
		// Itself: no message.
		Roster::Wanted own = wanted(kMail, mode, {1, 10}, c);
		own.from = 50;
		own.messages.emplace_back(BMessage('loop'));
		z = roster.begin(std::move(own), 0);
		CHECK(z.running && z.messages.empty() && z.status == B_ALREADY_RUNNING);
		// Once more after its end.
		answer(roster.ended(50, false, 0), B_OK, 50);
		CHECK(roster.begin(wanted(kMail, mode, {1, 10}, c), 0).id != 0);
	}
}

// The program's first thread runs before the launch worker says so: it may be registered by then,
// or gone.
KTEST_CASE(reg_roster, early)
{
	Roster roster;
	Told a, b;
	Roster::Wanted first = wanted(kMail, kSingle, {1, 10}, a);
	first.messages.emplace_back(BMessage('one!'));
	const uint64 id = roster.begin(std::move(first), 0).id;
	REQUIRE(id != 0);
	roster.change(id)->team = 50;
	const Roster::Registered r = roster.enroll(says(kMail, 50, 50), 0);
	CHECK(r.status == B_OK && r.fresh && !r.spawned && r.queue.size() == 1);
	answer(roster.started(id, 50, 1), B_OK, 50);
	CHECK(a.times == 1 && a.team == 50);
	const Entry* const e = roster.by_team(50);
	REQUIRE(e != nullptr);
	CHECK_MSG(e->state == State::Running,
	          "a program that registered early is not known as running");
	CHECK(e->thread == 1050); // the kernel's word, not the worker's
	Roster::Wanted again = wanted(kMail, kSingle, {1, 10}, b);
	again.messages.emplace_back(BMessage('two!'));
	const Roster::Begun more = roster.begin(std::move(again), 0);
	CHECK(more.running && more.team == 50 && more.messages.size() == 1);
	// Its end, before the worker's word; a child still has its badge.
	const uint64 other = roster.begin(wanted(kEdit, kSingle, {1, 11}, b), 0).id;
	REQUIRE(other != 0);
	roster.change(other)->team = 60;
	answer(roster.ended(60, true, 0), B_OK, 60);
	answer(roster.started(other, 60, 1060), B_OK, 60);
	CHECK(b.times == 1 && roster.by_team(60) != nullptr && !roster.by_team(60)->alive());
}
KTEST_CASE(reg_roster, refine)
{
	// Two files whose attributes said "multiple"; their manifests say "exclusive".
	Roster roster;
	Told a, b;
	const Roster::Begun x = roster.begin(wanted(kMail, kMultiple, {1, 10}, a), 0);
	Roster::Wanted w = wanted(kMail, kMultiple, {1, 11}, b);
	w.messages.emplace_back(BMessage('two!'));
	const Roster::Begun y = roster.begin(std::move(w), 0);
	REQUIRE(x.id != 0 && y.id != 0);
	// The first one that knows gives way to the other, which then finds nobody.
	std::vector<Roster::Begun> r = roster.refine(y.id, kMail, kMail, true, kExclusive);
	CHECK(r.size() == 2 && r[0].id == 0 && roster.by_id(y.id) == nullptr);
	r = roster.refine(x.id, kMail, kMail, true, kExclusive);
	CHECK(r.size() == 1 && r[0].id == x.id);
	answer(roster.started(x.id, 60, 1060), B_OK, 60);
	CHECK(a.team == 60 && b.team == 60 && b.times == 1);
	CHECK(roster.enroll(says(kMail, 60, 60), 0).queue.size() == 1);
	// A launch that fails tells everybody, and the next one is a new one.
	Told c;
	const Roster::Begun z = roster.begin(wanted(kEdit, kSingle, {1, 12}, c), 0);
	answer(roster.failed(z.id), B_LAUNCH_FAILED, -1);
	CHECK(c.status == B_LAUNCH_FAILED && c.team == -1);
	CHECK(roster.begin(wanted(kEdit, kSingle, {1, 12}, c), 0).id != 0);
	// Programs with B_ARGV_ONLY take no message.
	Roster::Wanted only = wanted("application/x-vnd.only", kSingle | kArgvOnly, {1, 13}, c);
	const uint64 id = roster.begin(std::move(only), 0).id;
	(void)roster.started(id, 70, 1070);
	only = wanted("application/x-vnd.only", kSingle | kArgvOnly, {1, 13}, c);
	only.messages.emplace_back(BMessage('msg!'));
	const Roster::Begun o = roster.begin(std::move(only), 0);
	CHECK(o.running && o.status == B_BAD_VALUE && o.messages.empty());
}

KTEST_CASE(reg_roster, identity)
{
	Roster roster;
	Told a, b;
	// A confined Edit, and a shell, which is a trusted tool.
	const uint64 edit = roster.begin(wanted(kEdit, kSingle, {1, 10}, a), 0).id;
	(void)roster.started(edit, 50, 1050);
	const uint64 shell =
	    roster.begin(wanted("application/x-vnd.sh", kMultiple | kTrustedTool, {1, 20}, b), 0).id;
	(void)roster.started(shell, 80, 1080);
	CHECK(roster.enroll(says(kMail, 50, 50), 0).status == B_BAD_VALUE); // not its manifest's
	CHECK(roster.enroll(says(kEdit, 50, 50), 0).status == B_OK);
	CHECK(!roster.enroll(says(kEdit, 50, 50), 0).fresh); // twice

	// Edit's child says that it is Mail.
	CHECK_MSG(roster.enroll(says(kMail, 51, 50, kExclusive), 0).status == B_BAD_VALUE,
	          "a confined program's child is Mail");
	// As Edit it may run, and nobody finds it.
	const Roster::Registered child = roster.enroll(says(kEdit, 52, 50, kMultiple), 0);
	CHECK(child.status == B_OK && child.spawned);
	CHECK(roster.by_signature(kEdit)->team == 50);
	const Roster::Registered once = roster.enroll(says(kEdit, 53, 50, kSingle), 0);
	CHECK(once.status == B_ALREADY_RUNNING && once.other != 0);
	(void)roster.ended(50, false, 0);
	CHECK(roster.by_signature(kEdit) == nullptr);

	// A program that uses Mail's name was kept apart: Mail starts and is the one that is found.
	Told c, d;
	Roster::Wanted false_mail = wanted(kMail, kExclusive, {9, 9}, c);
	false_mail.folder = std::string(kMail) + "~0123456789abcdef";
	false_mail.found = false;
	const uint64 bad = roster.begin(std::move(false_mail), 0).id;
	(void)roster.started(bad, 90, 1090);
	CHECK(roster.enroll(says(kMail, 90, 90, kExclusive), 0).status == B_OK);
	CHECK(roster.by_signature(kMail) == nullptr);
	const Roster::Begun real = roster.begin(wanted(kMail, kExclusive, {1, 30}, d), 0);
	CHECK_MSG(real.id != 0, "a program with Mail's name keeps Mail from starting");
	(void)roster.started(real.id, 91, 1091);
	CHECK(roster.by_signature(kMail)->team == 91);

	// The shell's child is believed; its class is the shell's.
	const Roster::Registered tool =
	    roster.enroll(says("application/x-vnd.new", 81, 80, kSingle), 0);
	CHECK(tool.status == B_OK && roster.by_signature("application/x-vnd.new")->tool());
	CHECK(roster.enroll(says("application/x-vnd.new", 82, 80, kSingle), 0).other == 81);
	CHECK(roster.enroll(says("Application/X-vnd.New", 81, 81, kSingle), 0).status == B_OK);
	// A badge that nobody has an entry for.
	CHECK(roster.enroll(says(kEdit, 99, 98), 0).status == B_BAD_VALUE);
	// A shell that ended while its background jobs have its badge.
	(void)roster.ended(80, true, 100);
	CHECK(roster.by_team(80) != nullptr && roster.by_team(80)->tool());
	CHECK(roster.enroll(says("application/x-vnd.late", 83, 80), 0).status == B_OK);
	CHECK(std::ranges::none_of(roster.all(), [](const Entry* e) { return e->team == 80; }));
	roster.used(80, 200);
	roster.sweep(150);
	CHECK(roster.by_team(80) != nullptr);
	roster.sweep(250);
	CHECK(roster.by_team(80) == nullptr);
}

KTEST_CASE(reg_roster, quitting)
{
	Roster roster;
	Told told;
	std::vector<uint64> asked;
	const auto runs = [&](const char* signature, int64 file, uint32 flags = 0) {
		const kaos_koid_t team = kaos_koid_t(100 + file);
		const uint64 id = roster.begin(wanted(signature, kMultiple | flags, {1, file}, told), 0).id;
		answer(roster.started(id, team, 1), B_OK, int64(team));
		CHECK(roster.enroll(says(signature, team, team), 0).status == B_OK);
		return id;
	};
	const uint64 tracker = runs("application/x-vnd.be-trak", 1);
	const uint64 old = runs(kMail, 2), quiet = runs(kEdit, 3, kBackground), fresh = runs(kMail, 4);
	(void)runs("application/x-vnd.who-asks", 5);
	(void)runs("application/x-vnd.service", 6, kService);
	const uint64 silent = roster.begin(wanted(kEdit, kMultiple, {1, 7}, told), 0).id;
	answer(roster.started(silent, 107, 1), B_OK, 107); // no application: `init` ends it
	for (const uint64 each : {fresh, old, quiet, tracker, uint64{0}}) {
		const uint64 next = roster.next_to_quit(asked, 105);
		CHECK(next == each);
		asked.push_back(next);
	}
}
KTEST_CASE(reg_roster, file)
{
	const uint8 boot[16] = {1, 2, 3}, other[16] = {1, 2, 4};
	Roster roster;
	Told a;
	Roster::Wanted w = wanted(kMail, kExclusive | kTrustedTool, {1, 10}, a);
	w.ref = entry_ref(7, 8, "Mail");
	const uint64 id = roster.begin(std::move(w), 5).id;
	(void)roster.begin(wanted(kEdit, kSingle, {1, 11}, a), 5); // in progress: it is lost
	Entry* const e = roster.change(id);
	REQUIRE(e != nullptr);
	e->grants = {"files:home", "net:client"};
	e->rt_share = 50'000;
	e->digest[3] = 9;
	(void)roster.started(id, 50, 1050);
	(void)roster.enroll(says(kMail, 50, 50), 5);
	CHECK(roster.enroll(says(kEdit, 51, 50, kMultiple), 5).status == B_OK);
	(void)roster.ended(51, true, 6);
	BMessage kept;
	REQUIRE(roster.to(kept, boot) == B_OK);
	std::vector<char> flat(size_t(kept.FlattenedSize()));
	REQUIRE(kept.Flatten(flat.data(), ssize_t(flat.size())) == B_OK);
	BMessage read;
	REQUIRE(read.Unflatten(flat.data(), ssize_t(flat.size())) == B_OK);

	Roster next;
	CHECK_MSG(!next.from(read, other) && next.all().empty(),
	          "a koid of another boot is taken for a team");
	REQUIRE(next.from(read, boot));
	const Entry* const m = next.by_signature(kMail);
	REQUIRE(m != nullptr);
	CHECK(m->team == 50 && m->tool() && m->state == State::Started && m->grants.size() == 2 &&
	      m->digest[3] == 9 && m->ref == entry_ref(7, 8, "Mail") && m->exe == Exe(1, 10));
	CHECK(next.rt_given() == 50'000 && next.all().size() == 1);
	CHECK(next.by_team(51) != nullptr && !next.by_team(51)->alive());
	// It registers again, and is known.
	CHECK(next.enroll(says(kMail, 50, 50), 9).status == B_OK);
	// Damaged files: none of it is believed, or it is a roster.
	std::mt19937 random(uint32_t(kt_.seed) + 1);
	for (int i = 0; i < 20'000; i++) {
		std::vector<char> bad = flat;
		for (uint32_t n = random() % 4 + 1; n > 0; n--) {
			bad[random() % std::max<size_t>(bad.size(), 1)] = char(random());
		}
		BMessage damaged;
		if (damaged.Unflatten(bad.data(), ssize_t(bad.size())) == B_OK) {
			Roster r;
			(void)r.from(damaged, boot);
			CHECK(r.all().size() <= 2);
		}
	}
}

// Random launches, registrations and ends: never two of what starts once, and everybody is
// answered once.
KTEST_CASE(reg_roster, at_random)
{
	std::mt19937 random(uint32_t(kt_.seed) + 7);
	Roster roster;
	std::vector<std::unique_ptr<Told>> asked;
	std::vector<std::pair<uint64, int64>> launching; // its entry, its program
	std::map<kaos_koid_t, int64> running;
	kaos_koid_t next = 100;
	for (int i = 0; i < 20'000; i++) {
		const int64 p = int64(random() % 5) + 1;
		const std::string signature = "application/x-vnd.p" + std::to_string(p);
		switch (random() % 4) {
		case 0:
		case 1: {
			asked.push_back(std::make_unique<Told>());
			Roster::Begun b = roster.begin(
			    wanted(signature.c_str(), p % 2 == 0 ? kSingle : kExclusive, {1, p}, *asked.back()),
			    i);
			if (b.id != 0) {
				CHECK(std::ranges::none_of(launching, [&](auto& l) { return l.second == p; }));
				CHECK(std::ranges::none_of(running, [&](auto& r) { return r.second == p; }));
				launching.emplace_back(b.id, p);
			} else if (b.running) {
				CHECK(running.contains(b.team) && running[b.team] == p);
				b.answer(b.status, int64(b.team), true);
			}
			break;
		}
		case 2:
			if (!launching.empty()) {
				const auto [id, its] = launching.back();
				launching.pop_back();
				if (random() % 4 == 0) {
					answer(roster.failed(id), B_LAUNCH_FAILED, -1);
				} else {
					running[++next] = its;
					answer(roster.started(id, next, next + 1), B_OK, int64(next));
				}
			}
			break;
		default:
			if (!running.empty()) {
				const kaos_koid_t team = running.begin()->first;
				running.erase(team);
				answer(roster.ended(team, false, i), B_OK, int64(team));
			}
			break;
		}
	}
	for (const auto& l : launching) {
		answer(roster.failed(l.first), B_LAUNCH_FAILED, -1);
	}
	CHECK(std::ranges::all_of(asked, [](const auto& t) { return t->times == 1; }));
}

// ---- Looking services up ------------------------------------------------------------------------

namespace {
kaos::policy::Grants granted(std::initializer_list<const char*> texts)
{
	kaos::policy::Grants g;
	for (const char* const text : texts) {
		kaos::policy::Need need;
		if (!kaos::policy::parse_need(text, need)) {
			return {}; // which no test expects
		}
		g.add(need);
	}
	return g;
}
} // namespace

KTEST_CASE(reg_lookup, allowed)
{
	const auto may = [&](const char* name, const kaos::policy::Grants* g, uint32_t& flags) {
		const int s = find_service(std::string("application/x-vnd.kaos-") + name);
		CHECK_MSG(s >= 0, name);
		return s >= 0 && services()[size_t(s)].allows({.grants = g}, flags);
	};
	const kaos::policy::Grants none, net = granted({"net:client", "net:listen:80"}),
	                                 tool = granted({"trusted-tool"}),
	                                 all = granted({"system:debug"});
	uint32_t flags = 7;
	for (const char* const name :
	     {"app_server", "input_server", "loader", "syslog_daemon", "vfs"}) {
		CHECK_MSG(may(name, nullptr, flags) && flags == 0 && may(name, &none, flags), name);
	}
	CHECK_MSG(!may("net_server", nullptr, flags) && !may("net_server", &none, flags) &&
	              !may("net_server", &tool, flags),
	          "a program without a net need has the network");
	CHECK(may("net_server", &net, flags) && flags == (kNetClient | kNetListen));
	CHECK(!may("media_server", &net, flags) && !may("media_server", nullptr, flags));
	CHECK(!may("debug_server", &none, flags) && !may("debug_server", nullptr, flags));
	CHECK(may("debug_server", &tool, flags) && flags == KAOS_DEBUG_LIST);
	CHECK(may("debug_server", &all, flags) && flags == (KAOS_DEBUG_LIST | KAOS_DEBUG_MAY_ATTACH));
	CHECK(may("device_manager", &tool, flags) && !may("device_manager", &all, flags));
	CHECK(find_service("application/x-vnd.kaos-init") == -1 && find_service("") == -1);
}

KTEST_CASE(reg_lookup, waits)
{
	Lookups l;
	using Tokens = std::vector<uint64_t>;
	Lookups::Kept kept;
	Lookups::Waiting w;
	const auto ask = [&](int service, uint64_t token, kaos_koid_t team, uint64_t until) {
		return l.ask(service, {.token = token, .team = team, .flags = 0, .until = until}, kept);
	};
	CHECK(l.first_end() == 0 && !l.next(5, w) && !l.wanted(5));
	CHECK(ask(5, 1, 100, 50) == Lookups::Asked::Waits &&
	      ask(5, 2, 200, 40) == Lookups::Asked::Waits &&
	      ask(5, 3, 100, 60) == Lookups::Asked::Waits &&
	      ask(6, 4, 100, 70) == Lookups::Asked::Waits);
	CHECK(l.first_end() == 40 && l.next(5, w) && w.team == 100 && w.token == 1);
	// One that does not come holds nobody up.
	l.later(5, 100);
	CHECK(l.next(5, w) && w.team == 200);
	l.later(5, 200);
	CHECK(l.next(5, w) && w.token == 1);
	// One session answers all calls of the team for it, and later ones at once.
	kaos_handle_t old = 9;
	CHECK((l.made(5, 100, {.badge = 77, .generation = 3}, old) == Tokens{1, 3}) && old == 0);
	CHECK(ask(5, 5, 100, 90) == Lookups::Asked::Kept && kept.badge == 77 && kept.generation == 3);
	CHECK(ask(5, 6, 200, 90) == Lookups::Asked::Waits);
	CHECK((l.expire(40) == Tokens{2}) && l.first_end() == 70);
	CHECK((l.refused(5, 200) == Tokens{6}) && !l.wanted(5) && l.wanted(6));
	// The service has started again.
	CHECK(l.renewed(5, 3).empty());
	CHECK_MSG((l.renewed(5, 4) == std::vector<kaos_handle_t>{77}) &&
	              ask(5, 7, 100, 90) == Lookups::Asked::Waits,
	          "a badge of the service's last life is given");
	CHECK((l.made(5, 100, {.badge = 78, .generation = 4}, old) == Tokens{7}) && old == 0 &&
	      l.made(5, 100, {.badge = 79, .generation = 5}, old).empty() && old == 78);
	Tokens calls;
	CHECK((l.forget(100, calls) == std::vector<kaos_handle_t>{79}) && calls == Tokens{4} &&
	      l.first_end() == 0);
	// Sixteen of a team, over all services.
	for (uint64_t i = 0; i < 16; i++) {
		CHECK(ask(int(i % 3), 100 + i, 300, 90) == Lookups::Asked::Waits);
	}
	CHECK_MSG(ask(4, 200, 300, 90) == Lookups::Asked::TooMany, "a team waits without a limit");
	CHECK(ask(4, 201, 301, 90) == Lookups::Asked::Waits && l.expire(90).size() == 17);
}

// ---- What a program sees ------------------------------------------------------------------------

KTEST_CASE(reg_mounts, table)
{
	using kaos::policy::Place;
	constexpr uint32_t kWrites = uint32_t{KAOS_FS_WRITE} | KAOS_FS_WRITE_ATTR | KAOS_FS_CREATE |
	                             KAOS_FS_DELETE | KAOS_FS_RENAME;
	const std::vector<std::string> home = {"Documents", "Letters", "config", "Games"};
	struct Line {
		char writes, runs;
		bool operator==(const Line&) const = default;
	};
	size_t left = 0;
	std::vector<Mount> all;
	const auto seen = [&](Place place, const char* path, const kaos::policy::Grants& g,
	                      bool safe = false, size_t most = 16) {
		all = mounts_for({.place = place,
		                  .path = path,
		                  .folder = "x-vnd.me",
		                  .tmp = "77",
		                  .grants = &g,
		                  .home = home,
		                  .safe = safe},
		                 most, left);
		std::map<std::string, Line> lines;
		for (const Mount& m : all) {
			const uint32_t w = m.rights & kWrites;
			CHECK(w == 0 || w == kWrites);
			CHECK((m.rights & KAOS_FS_READ) != 0 && (m.rights & KAOS_FS_MANAGE) == 0);
			CHECK_MSG(lines
			              .emplace(m.path, Line{w != 0 ? 'w' : '-',
			                                    (m.rights & KAOS_FS_EXECUTE) != 0 ? 'x' : '-'})
			              .second,
			          m.path.c_str());
			CHECK(m.source == (m.path == "/tmp" && !g.trusted() ? "/tmp/77" : m.path));
		}
		return lines;
	};
	const Line read{'-', '-'}, run{'-', 'x'}, own{'w', '-'}, whole{'w', 'x'};
	using Lines = std::map<std::string, Line>;
	const Lines least = {{"/system", run},
	                     {"/var/lib/registrar/mime_claims", read},
	                     {"/home/config/settings/mime_db", read},
	                     {"/home/config/lib", run},
	                     {"/home/config/add-ons", run},
	                     {"/home/config/settings/x-vnd.me", own},
	                     {"/home/config/cache/x-vnd.me", own},
	                     {"/tmp", own}};
	const kaos::policy::Grants none;
	CHECK_MSG(seen(Place::Elsewhere, "/home/Downloads/app", none) == least,
	          "a program can run what it wrote");
	CHECK(seen(Place::System, "/system/apps/Mail", none) == least);
	CHECK(seen(Place::Apps, "/apps/app", none) == least);
	Lines more = least;
	more["/apps/Mail"] = run;
	CHECK(seen(Place::Apps, "/apps/Mail/bin/Mail", none) == more);
	more["/apps"] = read;
	CHECK(seen(Place::Apps, "/apps/Mail/Mail", granted({"files:apps"})) == more);
	Lines safe = least;
	safe.erase("/home/config/lib");
	safe.erase("/home/config/add-ons");
	CHECK(seen(Place::System, "/system/apps/Mail", none, true) == safe);
	// The user's directories, each once, and never the one where every program's rights are.
	more = least;
	more["/home/Documents"] = more["/home/Music"] = own;
	CHECK(seen(Place::System, "/system/x", granted({"files:documents", "files:music"})) == more);
	more["/home/Letters"] = more["/home/Games"] = own;
	more.erase("/home/Music");
	CHECK_MSG(seen(Place::System, "/system/x", granted({"files:home", "files:documents"})) == more,
	          "files:home has the policy file");
	CHECK(left == 0);
	CHECK(seen(Place::System, "/system/x", granted({"files:home"}), false, 9).size() == 9 &&
	      left == 2);
	// What a tool and the installer have.
	CHECK((seen(Place::System, "/system/bin/sh", granted({"trusted-tool"})) ==
	       Lines{{"/system", run},
	             {"/var/lib/registrar/mime_claims", read},
	             {"/apps", whole},
	             {"/home", whole},
	             {"/tmp", whole},
	             {"/var/log", read}}));
	more = least;
	more["/system"] = whole;
	more["/apps"] = own;
	CHECK(seen(Place::System, "/system/x", granted({"system:write"})) == more);
}
