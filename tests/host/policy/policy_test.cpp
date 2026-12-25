// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-03.5 §8 on the host: who a program is, what it gets, and what the files may say.
#include <algorithm>
#include <cstdio>
#include <kaos/abi/types.h>
#include <kaos/ktest/ktest.hpp>
#include <kaos/policy/policy.hpp>
#include <kaos/policy/resources.hpp>
#include <random>
#include <string>
#include <vector>

using namespace kaos::policy;
namespace resources = kaos::resources;

namespace BPrivate { // no message here has a capability

status_t copy_handle(kaos_handle_t, kaos_handle_t&)
{
	return B_BAD_VALUE;
}
void close_handle(kaos_handle_t)
{
}

} // namespace BPrivate

namespace {

constexpr const char* kMail = "application/x-vnd.kaos-mail";

struct Row {
	const char* need;
	char rule; // a: allow, q: ask, Q: always ask, t: trusted-tool, s: system
};
// §3.2, written once more: the code's own table proves nothing about itself.
constexpr Row kTable[] = {
    {"files:home", 'q'},     {"files:documents", 'q'},
    {"files:desktop", 'q'},  {"files:downloads", 'q'},
    {"files:pictures", 'q'}, {"files:music", 'q'},
    {"files:video", 'q'},    {"files:apps", 'q'},
    {"net:client", 'q'},     {"net:local", 'q'},
    {"net:listen:80", 'q'},  {"net:listen:*", 'q'},
    {"net:raw", 'q'},        {"net:admin", 'q'},
    {"media:playback", 'a'}, {"media:capture", 'Q'},
    {"input:monitor", 'Q'},  {"input:synthesize", 'Q'},
    {"screen:capture", 'Q'}, {"clipboard:read", 'q'},
    {"realtime", 'Q'},       {"jit", 'Q'},
    {"script:any", 'q'},     {"script:application/x-vnd.kaos-mail", 'q'},
    {"launch:any", 'q'},     {"launch:application/x-vnd.kaos-mail", 'q'},
    {"trusted-tool", 't'},   {"system:power", 's'},
    {"system:windows", 's'}, {"system:all-refs", 's'},
    {"system:mime", 's'},    {"system:policy", 's'},
    {"system:debug", 's'},   {"system:panel", 's'},
    {"system:write", 's'},
};

Manifest wants(std::initializer_list<const char*> needs)
{
	BMessage m(kManifestWhat);
	(void)m.AddInt32("version", 1);
	(void)m.AddString("signature", kMail);
	for (const char* need : needs) {
		(void)m.AddString("need", need);
	}
	Manifest out; // empty if it does not parse: whoever calls looks at the needs
	(void)parse(m, out);
	return out;
}

Program program(const char* signature, Place place, const char* path, uint8 digest)
{
	Program p{checked_signature(signature), place, path, {}};
	p.digest.fill(digest);
	return p;
}

Record record_of(const Program& p, const char* folder)
{
	Record r;
	r.program = p;
	r.folder = folder;
	return r;
}

bool always(const Record&)
{
	return true;
}
bool never(const Record&)
{
	return false;
}

} // namespace

KTEST_CASE(policy, decide)
{
	for (const Row& row : kTable) {
		for (const Place place : {Place::System, Place::Apps, Place::Elsewhere}) {
			for (const Answer said : {Answer::Ask, Answer::Allow, Answer::Deny}) {
				const Manifest m = wants({row.need});
				REQUIRE(m.needs.size() == 1);
				Record r;
				r.set(row.need, said, 5);
				const Decision d = decide(m, place, &r);
				const bool system = place == Place::System;
				char expect = 'q'; // y, n or q
				if (row.rule == 's') {
					expect = system ? 'y' : 'n';
				} else if (said != Answer::Ask && !(row.rule == 't' && system)) {
					expect = said == Answer::Allow ? 'y' : 'n';
				} else if (row.rule == 'a' || (row.rule != 'Q' && system)) {
					expect = 'y';
				}
				const bool got = d.granted.has(m.needs[0].grant);
				if (row.rule == 's' && !system) {
					CHECK_MSG(!got, "a program that is not the system's has a system need");
					CHECK(d.refused.size() == 1);
				}
				CHECK(got == (expect == 'y'));
				CHECK(d.asks.size() == (expect == 'q' ? 1U : 0U));
			}
		}
	}
	// Nobody has answered: what is asked is not granted, and the class of a tool has the rest.
	const Decision d = decide(wants({"trusted-tool"}), Place::System, nullptr);
	CHECK(d.granted.trusted() && d.granted.has(Grant::Home) && d.granted.has(Grant::Apps) &&
	      d.granted.may_launch(kMail) && d.granted.may_script(kMail));
	CHECK(!d.granted.has(Grant::NetClient) && !d.granted.has(Grant::SystemWrite) &&
	      !d.granted.has(Grant::Jit));
	const Decision away = decide(wants({"trusted-tool"}), Place::Apps, nullptr);
	CHECK(!away.granted.trusted() && !away.granted.has(Grant::Home) && away.asks.size() == 1);
}

KTEST_CASE(policy, parameters)
{
	Record r;
	r.set("net:listen:80", Answer::Allow, 0);
	r.set("script:application/x-vnd.kaos-mail", Answer::Allow, 0);
	r.set("memory:40", Answer::Allow, 0);
	const Manifest m =
	    wants({"net:listen:80", "net:listen:443", "script:application/x-vnd.KaOS-Mail"});
	const Decision d = decide(m, Place::Apps, &r);
	CHECK(d.granted.may_listen(80) && !d.granted.may_listen(443) && !d.granted.may_listen(8));
	CHECK(d.granted.may_script("application/x-vnd.KAOS-mail"));
	CHECK(!d.granted.may_script("application/x-vnd.kaos-mail2") && !d.granted.may_script(""));
	CHECK(!d.granted.may_launch(kMail));
	CHECK(d.asks.size() == 1 && d.asks[0].text == "net:listen:443");
	CHECK(d.granted.memory_percent == 40);
}

KTEST_CASE(policy, needs)
{
	Need n;
	for (const char* bad : {"",
	                        "files",
	                        "files:",
	                        "files:home ",
	                        "FILES:home",
	                        "net:listen:",
	                        "net:listen:0",
	                        "net:listen:99999",
	                        "net:listen:65536",
	                        "net:listen:080",
	                        "net:listen:+80",
	                        "net:listen:8 0",
	                        "net:listen:-1",
	                        "script:",
	                        "script:Mail",
	                        "script:application/x-vnd.",
	                        "launch:any ",
	                        "script:application/x-vnd.a/b",
	                        "system:",
	                        "system:root",
	                        "trusted-tools",
	                        "memory:90"}) {
		CHECK_MSG(!parse_need(bad, n), bad);
	}
	CHECK(parse_need("net:listen:65535", n) && n.grant == Grant::NetListen);
	CHECK(parse_need("script:application/x-vnd.KaOS-Mail", n) &&
	      n.text == "script:application/x-vnd.kaos-mail");
}

KTEST_CASE(policy, signatures)
{
	CHECK(checked_signature("application/x-vnd.KaOS-Mail_2.0") ==
	      "application/x-vnd.kaos-mail_2.0");
	const std::string longest = "application/x-vnd." + std::string(109, 'a');
	CHECK(checked_signature(longest) == longest && checked_signature(longest + "a").empty());
	for (const char* bad :
	     {"", "application/", "application/x-vnd.", "application/mail", "text/x-vnd.mail",
	      "application/x-vnd.a..b", "application/x-vnd./../config", "application/x-vnd.a/b",
	      "application/x-vnd.a~0123456789abcdef", "application/x-vnd.a b", "application/x-vnd.a\n",
	      "application/x-vnd.\xc3\xa9", " application/x-vnd.a"}) {
		CHECK_MSG(checked_signature(bad).empty(), bad);
		// What it gets is one directory's name all the same.
		const Program p = program(bad, Place::Apps, "/apps/a", 0xAB);
		CHECK(new_folder(Policy(), p, 1) == "nosig~abababababababab");
	}
}

KTEST_CASE(policy, identity)
{
	using What = Identity::What;
	const Program apps = program(kMail, Place::Apps, "/apps/Mail/Mail", 1);
	const Program home = program(kMail, Place::Elsewhere, "/home/Downloads/Mail", 2);
	Policy p;
	CHECK(identify(p, apps, always).what == What::New);

	// The one that came first lies in /home. It does not hinder the real one.
	p.records.push_back(record_of(home, "x-vnd.kaos-mail~0000000000000001"));
	Identity i = identify(p, apps, always);
	CHECK(i.what == What::New);
	CHECK(new_folder(p, apps, 7) == "x-vnd.kaos-mail");
	p.records.push_back(record_of(apps, "x-vnd.kaos-mail"));

	i = identify(p, apps, always);
	CHECK(i.what == What::Same && i.record == 1);
	i = identify(p, home, always);
	CHECK(i.what == What::Same && i.record == 0);

	// Another in /home says that it is Mail.
	const Program false_one = program(kMail, Place::Elsewhere, "/home/x/Mail", 3);
	i = identify(p, false_one, always);
	CHECK_MSG(i.what == What::Impostor, "a program gets another's rights by its signature");
	CHECK(new_folder(p, false_one, 0xAB) == "x-vnd.kaos-mail~00000000000000ab");
	// So does one beside it in /apps, but not when that one is gone: the package has moved.
	const Program beside = program(kMail, Place::Apps, "/apps/Mail2/Mail", 4);
	CHECK(identify(p, beside, always).what == What::Impostor);
	CHECK(identify(p, beside, never).what == What::New);
	CHECK(new_folder(p, beside, 1) == "x-vnd.kaos-mail~0000000000000001");
	// One that was moved to /home is asked about: the user can say that it is the same.
	CHECK(identify(p, false_one, never).what == What::Impostor);

	// Without a signature it is known by its bytes, wherever it lies.
	const Program none = program("", Place::Elsewhere, "/home/a", 9);
	CHECK(identify(p, none, always).what == What::New);
	p.records.push_back(record_of(none, new_folder(p, none, 0).c_str()));
	CHECK(identify(p, program("", Place::Apps, "/apps/b", 9), always).record == 2);
	CHECK(identify(p, program("", Place::Elsewhere, "/home/a", 8), always).what == What::New);
}

KTEST_CASE(policy, update)
{
	using What = Identity::What;
	const Program apps = program(kMail, Place::Apps, "/apps/Mail/Mail", 1);
	const Program home = program(kMail, Place::Elsewhere, "/home/Mail", 1);
	const Program second = program(kMail, Place::Apps, "/apps/Other/Mail", 1);
	Policy p;
	p.records.push_back(record_of(apps, "x-vnd.kaos-mail"));
	p.records.push_back(record_of(home, "x-vnd.kaos-mail~1"));
	p.records.push_back(record_of(second, "x-vnd.kaos-mail~2"));
	p.records[0].set("files:home", Answer::Allow, 1);
	const auto changed = [](Program of) {
		of.digest.fill(77);
		return of;
	};
	CHECK(identify(p, changed(apps), always).what == What::Updated);
	CHECK_MSG(identify(p, changed(home), always).what == What::Changed,
	          "whoever can write a file in /home has what its owner allowed");
	CHECK_MSG(identify(p, second, always).record == 2, "two packages share one record");
	CHECK(p.records[2].answer("files:home") == Answer::Ask);

	// A folder is nobody else's after its program was forgotten.
	p.forget(0);
	CHECK(new_folder(p, apps, 3) == "x-vnd.kaos-mail~0000000000000003");
}

KTEST_CASE(policy, manifest)
{
	BMessage m(kManifestWhat);
	(void)m.AddInt32("version", 1);
	(void)m.AddString("signature", "application/x-vnd.KaOS-Mail");
	(void)m.AddInt32("rt_share", 900'000);
	std::string why(199, 'a');
	why += "\xc3\xa9"; // its second byte would be the 201st
	for (const char* need : {"files:home", "files:home", "teleport", "jit"}) {
		(void)m.AddString("need", need);
		(void)m.AddString("why", why.c_str());
	}
	Manifest out;
	CHECK(parse(m, out));
	CHECK(out.signature == kMail && out.rt_share == kRtShareMax && !out.background);
	CHECK(out.needs.size() == 2 && out.unknown == std::vector<std::string>{"teleport"});
	CHECK(out.needs[0].why == std::string(199, 'a'));

	const auto refused = [](auto change) {
		BMessage bad(kManifestWhat);
		(void)bad.AddInt32("version", 1);
		(void)bad.AddString("signature", kMail);
		(void)bad.AddString("need", "jit");
		change(bad);
		Manifest none;
		const bool r = parse(bad, none);
		return !r && none.needs.empty() && none.signature.empty();
	};
	CHECK(refused([](BMessage& b) { b.what = 'KPOL'; }));
	CHECK(refused([](BMessage& b) { (void)b.ReplaceInt32("version", 2); }));
	CHECK(refused([](BMessage& b) { (void)b.RemoveName("version"); }));
	CHECK(refused([](BMessage& b) {
		(void)b.RemoveName("need");
		(void)b.AddInt32("need", 1);
	}));
	CHECK(refused([](BMessage& b) {
		(void)b.AddString("why", "one");
		(void)b.AddString("why", "two");
	}));
	CHECK(refused([](BMessage& b) {
		for (int i = 0; i < kNeedsMax; i++) {
			(void)b.AddString("need", "jit");
		}
	}));
}

KTEST_CASE(policy, file)
{
	Policy p;
	p.records.push_back(
	    record_of(program(kMail, Place::Apps, "/apps/Mail/Mail", 1), "x-vnd.kaos-mail"));
	p.records.push_back(record_of(program("", Place::Elsewhere, "/home/a", 2), "nosig~02"));
	p.records[0].set("files:home", Answer::Allow, 1'700'000'000);
	p.records[0].set("jit", Answer::Deny, 0);
	p.retired.emplace_back("x-vnd.kaos-old");
	BMessage m;
	REQUIRE(p.to(m) == B_OK);
	std::vector<char> flat(size_t(m.FlattenedSize()));
	REQUIRE(m.Flatten(flat.data(), ssize_t(flat.size())) == B_OK);
	BMessage back;
	REQUIRE(back.Unflatten(flat.data(), flat.size()) == B_OK);
	Policy q;
	REQUIRE(q.from(back));
	CHECK(q.records.size() == 2 && q.retired == p.retired);
	CHECK(q.records[0].program.signature == kMail && q.records[0].folder == "x-vnd.kaos-mail" &&
	      q.records[0].program.digest == p.records[0].program.digest);
	CHECK(q.records[0].answer("files:home") == Answer::Allow &&
	      q.records[0].answers[0].when == 1'700'000'000 &&
	      q.records[0].answer("jit") == Answer::Deny && q.records[1].answers.empty());

	// One that is wrong anywhere counts as none: half of the answers would be another policy.
	const auto refused = [&](auto change) {
		BMessage one, bad;
		(void)p.to(bad);
		(void)bad.FindMessage("program", 0, &one);
		change(one);
		(void)bad.ReplaceMessage("program", 0, &one);
		Policy none;
		none.retired.emplace_back("x");
		return !none.from(bad) && none.records.empty() && none.retired.empty();
	};
	CHECK(refused([](BMessage& b) { (void)b.ReplaceInt32("place", 4); }));
	CHECK(refused([](BMessage& b) { (void)b.ReplaceString("folder", ".."); }));
	CHECK(refused([](BMessage& b) { (void)b.ReplaceString("folder", "a/b"); }));
	CHECK(refused([](BMessage& b) { (void)b.ReplaceString("folder", ""); }));
	CHECK(refused([](BMessage& b) { (void)b.ReplaceString("signature", "application/Mail"); }));
	CHECK(refused([](BMessage& b) { (void)b.ReplaceInt32("answer", 1, 7); }));
	CHECK(refused([](BMessage& b) { (void)b.RemoveData("answer", 1); }));
	CHECK(refused([](BMessage& b) { (void)b.RemoveName("digest"); }));
}

// What tools/mkmanifest wrote from tests/data/policy/sample.manifest.
KTEST_CASE(policy, tool)
{
	std::vector<char> bytes(65536);
	std::FILE* const f = std::fopen(KAOS_SAMPLE_RSRC, "rb");
	REQUIRE(f != nullptr);
	const size_t size = std::fread(bytes.data(), 1, bytes.size(), f);
	(void)std::fclose(f);
	resources::Section s;
	REQUIRE(s.open(bytes.data(), bytes.size())); // with a page's rest after it
	CHECK(s.open(bytes.data(), size) && s.count() == 3);
	resources::Item sig, flags, manifest;
	REQUIRE(s.find(B_MIME_STRING_TYPE, "BEOS:APP_SIG", sig));
	CHECK(std::string(static_cast<const char*>(sig.data)) == "application/x-vnd.KaOS-Sample");
	uint32 word = 0;
	REQUIRE(s.find('APPF', 1, flags) && flags.size == 4);
	std::memcpy(&word, flags.data, 4);
	CHECK(word == (1 | 8));
	REQUIRE(s.find(kManifestWhat, 1, manifest) &&
	        manifest.name == "application/x-vnd.kaos-manifest");
	CHECK(!s.find(kManifestWhat, 2, sig) && !s.find('ZZZZ', 1, sig));
	Manifest m;
	REQUIRE(size > 112 && parse(manifest.data, manifest.size, m));
	CHECK(m.signature == "application/x-vnd.kaos-sample" && m.name == "Sample é" && m.flags == 9 &&
	      m.background && m.rt_share == 50'000 && m.unknown.empty());
	REQUIRE(m.needs.size() == 3);
	CHECK(m.needs[0].grant == Grant::Documents && m.needs[0].why == "To open your letters.");
	CHECK(m.needs[1].grant == Grant::Realtime && m.needs[1].why.empty());
	CHECK(m.needs[2].text == "net:listen:8080");

	// Whatever byte is wrong: it is refused, or everything that it gives lies inside.
	std::mt19937 random(uint32_t(kt_.seed) + 1);
	for (int i = 0; i < 200'000; i++) {
		std::vector<char> bad(bytes.begin(), bytes.begin() + ptrdiff_t(size));
		for (unsigned n = random() % 3 + 1; n > 0; n--) {
			bad[random() % (random() % 2 != 0 ? 112 : std::max<size_t>(size, 1))] = char(random());
		}
		bad.resize(random() % 4 == 0 ? std::uniform_int_distribution<size_t>(0, size)(random)
		                             : size);
		if (!s.open(bad.data(), bad.size())) {
			continue;
		}
		for (uint32_t k = 0; k < s.count(); k++) {
			const resources::Item item = s.at(k);
			const auto inside = [&](const void* at, size_t n) {
				const auto* p = static_cast<const char*>(at);
				return p >= bad.data() && p + n <= bad.data() + bad.size();
			};
			REQUIRE(inside(item.data, item.size) && inside(item.name.data(), item.name.size() + 1));
		}
	}
}
