// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <kaos/policy/policy.hpp>

namespace kaos::policy {

namespace {

#ifdef KAOS_POLICY_FLAW_SYSTEM_ANYWHERE
constexpr bool kFlawSystemAnywhere = true;
#else
constexpr bool kFlawSystemAnywhere = false;
#endif
#ifdef KAOS_POLICY_FLAW_SIGNATURE_ALONE
constexpr bool kFlawSignatureAlone = true;
#else
constexpr bool kFlawSignatureAlone = false;
#endif

enum class Rule : uint8 { Allow, Ask, AlwaysAsk, Trusted, System };

struct Entry {
	std::string_view text;
	Rule rule;
};

// By Grant's order.
constexpr Entry kNeeds[] = {
    {"files:home", Rule::Ask},
    {"files:documents", Rule::Ask},
    {"files:desktop", Rule::Ask},
    {"files:downloads", Rule::Ask},
    {"files:pictures", Rule::Ask},
    {"files:music", Rule::Ask},
    {"files:video", Rule::Ask},
    {"files:apps", Rule::Ask},
    {"net:client", Rule::Ask},
    {"net:local", Rule::Ask},
    {"net:listen:*", Rule::Ask},
    {"net:raw", Rule::Ask},
    {"net:admin", Rule::Ask},
    {"media:playback", Rule::Allow},
    {"media:capture", Rule::AlwaysAsk},
    {"input:monitor", Rule::AlwaysAsk},
    {"input:synthesize", Rule::AlwaysAsk},
    {"screen:capture", Rule::AlwaysAsk},
    {"clipboard:read", Rule::Ask},
    {"realtime", Rule::AlwaysAsk},
    {"jit", Rule::AlwaysAsk},
    {"script:any", Rule::Ask},
    {"launch:any", Rule::Ask},
    {"trusted-tool", Rule::Trusted},
    {"system:power", Rule::System},
    {"system:windows", Rule::System},
    {"system:all-refs", Rule::System},
    {"system:mime", Rule::System},
    {"system:policy", Rule::System},
    {"system:debug", Rule::System},
    {"system:panel", Rule::System},
    {"system:write", Rule::System},
    {"net:listen:", Rule::Ask},
    {"script:", Rule::Ask},
    {"launch:", Rule::Ask},
};
constexpr size_t kExact = size_t(Grant::NetListen);
static_assert(std::size(kNeeds) == size_t(Grant::Launch) + 1);

constexpr std::string_view kApplication = "application/";

Rule rule_of(Grant g)
{
	return kNeeds[size_t(g)].rule;
}

// The whole of `text` as a decimal number without a sign or a zero before it.
bool number(std::string_view text, int32 most, int32& out)
{
	if (text.empty() || text[0] < '1' || text[0] > '9') {
		return false;
	}
	const auto [end, e] = std::from_chars(text.data(), text.data() + text.size(), out);
	return e == std::errc() && end == text.data() + text.size() && out <= most;
}

// Of the user's answers only: memory:<percent> (§4.8).
int32 memory_of(std::string_view need)
{
	constexpr std::string_view kMemory = "memory:";
	int32 percent = 0;
	return need.starts_with(kMemory) && number(need.substr(kMemory.size()), 100, percent) ? percent
	                                                                                      : 0;
}

// At most `most` bytes, and no part of a UTF-8 character.
std::string cut(std::string_view text, size_t most)
{
	if (text.size() > most) {
		while (most > 0 && (uint8(text[most]) & 0xC0) == 0x80) {
			most--;
		}
		text = text.substr(0, most);
	}
	return std::string(text);
}

std::string with_digits(std::string_view name, uint64 digits)
{
	char text[24];
	(void)std::snprintf(text, sizeof text, "~%016llx", static_cast<unsigned long long>(digits));
	return std::string(name) + text;
}

bool place_of(int32 n, Place& out)
{
	out = Place(n);
	return n >= int32(Place::System) && n <= int32(Place::Elsewhere);
}

// One directory's name, and nobody else's.
bool good_folder(std::string_view name)
{
	return !name.empty() && name.size() <= 255 && name[0] != '.' &&
	       name.find('/') == std::string_view::npos;
}

} // namespace

bool parse_need(std::string_view text, Need& out)
{
	for (size_t i = 0; i < kExact; i++) {
		if (text == kNeeds[i].text) {
			out.grant = Grant(i);
			out.text = text;
			return true;
		}
	}
	for (size_t i = kExact; i < std::size(kNeeds); i++) {
		const std::string_view head = kNeeds[i].text;
		if (!text.starts_with(head)) {
			continue;
		}
		const std::string_view rest = text.substr(head.size());
		int32 port = 0;
		const std::string value =
		    Grant(i) != Grant::NetListen
		        ? checked_signature(rest)
		        : std::string(number(rest, 65535, port) ? rest : std::string_view());
		if (value.empty()) {
			return false;
		}
		out.grant = Grant(i);
		out.text = std::string(head) + value;
		return true;
	}
	return false;
}

std::string checked_signature(std::string_view signature)
{
	std::string s(signature);
	for (char& c : s) {
		c = c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
	}
	constexpr std::string_view kHead = "application/x-vnd.";
	if (s.size() > 127 || s.size() == kHead.size() || !s.starts_with(kHead) ||
	    s.find("..") != std::string::npos) {
		return {};
	}
	const bool good = std::all_of(s.begin() + kApplication.size(), s.end(), [](char c) {
		return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_';
	});
	return good ? s : std::string();
}

bool parse(const BMessage& message, Manifest& out)
{
	out = Manifest();
	Manifest m;
	int32 needs = 0, whys = 0;
	type_code type = 0;
	const char* text = nullptr;
	if (message.what != kManifestWhat || message.GetInt32("version", 0) != 1) {
		return false;
	}
	if (message.GetInfo("need", &type, &needs) == B_OK && type != B_STRING_TYPE) {
		return false;
	}
	if (message.GetInfo("why", &type, &whys) == B_OK && type != B_STRING_TYPE) {
		return false;
	}
#ifndef KAOS_POLICY_FLAW_NO_COUNT
	if (needs > kNeedsMax || (whys != 0 && whys != needs)) {
		return false;
	}
#endif
	m.signature = checked_signature(message.GetString("signature", ""));
	m.name = message.GetString("name", "");
	m.flags = message.GetUInt32("flags", 0);
	m.background = std::string_view(message.GetString("class", "")) == "background";
	m.rt_share = std::clamp(message.GetInt32("rt_share", 0), int32(0), kRtShareMax);
	for (int32 i = 0; i < needs; i++) {
		Need need;
		if (message.FindString("need", i, &text) != B_OK) {
			return false;
		}
		if (!parse_need(text, need)) {
			m.unknown.emplace_back(text);
			continue;
		}
		if (whys != 0 && message.FindString("why", i, &text) == B_OK) {
			need.why = cut(text, kWhyMax);
		}
		const auto same = [&](const Need& n) { return n.text == need.text; };
		if (std::none_of(m.needs.begin(), m.needs.end(), same)) {
			m.needs.push_back(std::move(need));
		}
	}
	out = std::move(m);
	return true;
}

bool parse(const void* flat, size_t size, Manifest& out)
{
	out = Manifest();
	BMessage message;
	return size <= kManifestMax && message.Unflatten(flat, size) == B_OK && parse(message, out);
}

// ---- Policy -------------------------------------------------------------------------------------

Answer Record::answer(std::string_view need) const
{
	for (const Given& g : answers) {
		if (g.need == need) {
			return g.answer;
		}
	}
	return Answer::Ask;
}

void Record::set(std::string_view need, Answer answer, int64 when)
{
	std::erase_if(answers, [&](const Given& g) { return g.need == need; });
	if (answer != Answer::Ask) {
		answers.push_back({std::string(need), answer, when});
	}
}

status_t Policy::to(BMessage& message) const
{
	message.MakeEmpty();
	message.what = kPolicyWhat;
	status_t e = message.AddInt32("version", 1);
	for (const Record& r : records) {
		BMessage one;
		const auto add = [&](status_t s) { e = e == B_OK ? s : e; };
		add(one.AddString("signature", r.program.signature.c_str()));
		add(one.AddInt32("place", int32(r.program.place)));
		add(one.AddString("path", r.program.path.c_str()));
		add(one.AddData("digest", B_RAW_TYPE, r.program.digest.data(),
		                ssize_t(r.program.digest.size())));
		add(one.AddString("folder", r.folder.c_str()));
		for (const Record::Given& g : r.answers) {
			add(one.AddString("need", g.need.c_str()));
			add(one.AddInt32("answer", int32(g.answer)));
			add(one.AddInt64("when", g.when));
		}
		add(message.AddMessage("program", &one));
	}
	for (const std::string& folder : retired) {
		e = e == B_OK ? message.AddString("retired", folder.c_str()) : e;
	}
	return e;
}

bool Policy::from(const BMessage& message)
{
	*this = Policy();
	Policy p;
	if (message.what != kPolicyWhat || message.GetInt32("version", 0) != 1) {
		return false;
	}
	BMessage one;
	for (int32 i = 0; message.FindMessage("program", i, &one) == B_OK; i++) {
		Record r;
		const void* digest = nullptr;
		ssize_t size = 0;
		const char* const signature = one.GetString("signature", nullptr);
		const char* const path = one.GetString("path", nullptr);
		const char* const folder = one.GetString("folder", nullptr);
		if (signature == nullptr || path == nullptr || folder == nullptr ||
		    !place_of(one.GetInt32("place", 0), r.program.place) ||
		    one.FindData("digest", B_RAW_TYPE, &digest, &size) != B_OK ||
		    size != ssize_t(r.program.digest.size()) || !good_folder(folder) ||
		    (*signature != 0 && checked_signature(signature) != signature)) {
			return false;
		}
		r.program.signature = signature;
		r.program.path = path;
		r.folder = folder;
		std::memcpy(r.program.digest.data(), digest, r.program.digest.size());
		const char* need = nullptr;
		for (int32 n = 0; one.FindString("need", n, &need) == B_OK; n++) {
			const int32 answer = one.GetInt32("answer", n, 0);
			if (answer != int32(Answer::Allow) && answer != int32(Answer::Deny)) {
				return false;
			}
			r.set(need, Answer(answer), one.GetInt64("when", n, 0));
		}
		p.records.push_back(std::move(r));
	}
	const char* folder = nullptr;
	for (int32 i = 0; message.FindString("retired", i, &folder) == B_OK; i++) {
		p.retired.emplace_back(folder);
	}
	*this = std::move(p);
	return true;
}

void Policy::forget(size_t record)
{
	const std::string folder = records[record].folder;
	records.erase(records.begin() + ptrdiff_t(record));
	// The user may have given one folder to two programs.
	const auto has = [&](const Record& r) { return r.folder == folder; };
	if (std::none_of(records.begin(), records.end(), has)) {
		retired.push_back(folder);
	}
}

// ---- Who it is ----------------------------------------------------------------------------------

Identity identify(const Policy& policy, const Program& program,
                  const std::function<bool(const Record&)>& there)
{
	using What = Identity::What;
	const auto& records = policy.records;
	if (program.signature.empty()) { // known by its bytes alone
		for (size_t i = 0; i < records.size(); i++) {
			const Program& p = records[i].program;
			if (p.signature.empty() && p.digest == program.digest) {
				return {What::Same, i, Identity::kNone};
			}
		}
		return {};
	}
	for (size_t i = 0; i < records.size(); i++) {
		const Program& p = records[i].program;
		if (p.signature != program.signature ||
		    (!kFlawSignatureAlone && (p.place != program.place || p.path != program.path))) {
			continue;
		}
		const bool same = p.digest == program.digest;
		const bool safe = program.place != Place::Elsewhere;
		return {same                          ? What::Same
		        : safe || kFlawSignatureAlone ? What::Updated
		                                      : What::Changed,
		        i, Identity::kNone};
	}
	for (size_t i = 0; i < records.size(); i++) {
		const Program& p = records[i].program;
		if (p.signature != program.signature || p.place > program.place) {
			continue; // a higher place never asks about a lower one
		}
		// One that was moved out of /system or /apps still has that name: the user may say so.
		const bool moved = program.place == Place::Elsewhere && p.place < program.place;
		if (moved || there(records[i])) {
			return {What::Impostor, Identity::kNone, i};
		}
	}
	return {};
}

std::string new_folder(const Policy& policy, const Program& program, uint64 random)
{
	if (program.signature.empty()) {
		uint64 digits = 0;
		for (size_t i = 0; i < 8; i++) {
			digits = digits << 8 | program.digest[i];
		}
		return with_digits("nosig", digits);
	}
	const std::string plain = program.signature.substr(kApplication.size());
	const auto has = [&](const Record& r) { return r.folder == plain; };
	const bool taken =
	    std::any_of(policy.records.begin(), policy.records.end(), has) ||
	    std::find(policy.retired.begin(), policy.retired.end(), plain) != policy.retired.end();
	return program.place != Place::Elsewhere && !taken ? plain : with_digits(plain, random);
}

// ---- What it gets -------------------------------------------------------------------------------

void Grants::add(const Need& need)
{
	bits_ |= uint64{1} << unsigned(need.grant);
	if (std::find(texts_.begin(), texts_.end(), need.text) == texts_.end()) {
		texts_.push_back(need.text);
	}
	if (need.grant != Grant::TrustedTool) {
		return;
	}
	for (size_t i = 0; i < kExact; i++) { // the user's shell is the user (§4.4)
		if (kNeeds[i].text.starts_with("files:") || Grant(i) == Grant::LaunchAny ||
		    Grant(i) == Grant::ScriptAny) {
			bits_ |= uint64{1} << i;
		}
	}
}

bool Grants::may_script(std::string_view signature) const
{
	const std::string need = std::string("script:") + checked_signature(signature);
	return has(Grant::ScriptAny) || std::find(texts_.begin(), texts_.end(), need) != texts_.end();
}

bool Grants::may_launch(std::string_view signature) const
{
	const std::string need = std::string("launch:") + checked_signature(signature);
	return has(Grant::LaunchAny) || std::find(texts_.begin(), texts_.end(), need) != texts_.end();
}

bool Grants::may_listen(uint16 port) const
{
	const std::string need = std::string("net:listen:") + std::to_string(port);
	return has(Grant::NetListenAny) ||
	       std::find(texts_.begin(), texts_.end(), need) != texts_.end();
}

Decision decide(const Manifest& manifest, Place place, const Record* record)
{
	Decision d;
	const bool system = place == Place::System;
	for (const Need& n : manifest.needs) {
		const Rule rule = rule_of(n.grant);
		if (rule == Rule::System) {
			if (system || kFlawSystemAnywhere) {
				d.granted.add(n);
			} else {
				d.refused.push_back(n.text);
			}
			continue;
		}
		if (rule == Rule::Trusted && system) {
			d.granted.add(n);
			continue;
		}
		const Answer said = record != nullptr ? record->answer(n.text) : Answer::Ask;
		if (said == Answer::Allow) {
			d.granted.add(n);
		} else if (said == Answer::Ask) {
			const bool always = rule == Rule::AlwaysAsk || rule == Rule::Trusted;
			if ((system && !always) || rule == Rule::Allow) {
				d.granted.add(n);
			} else {
				d.asks.push_back(n);
			}
		}
	}
	d.granted.rt_share = manifest.rt_share;
	if (record != nullptr) {
		for (const Record::Given& g : record->answers) {
			if (g.answer == Answer::Allow && memory_of(g.need) != 0) {
				d.granted.memory_percent = memory_of(g.need);
			}
		}
	}
	return d;
}

} // namespace kaos::policy
