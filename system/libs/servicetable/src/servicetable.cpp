// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/servicetable/servicetable.hpp>

namespace kaos::servicetable {

namespace {

using kstd::StrView;

struct Word {
	StrView name;
	uint32_t bit = 0;
};
constexpr Word kAuthorities[] = {{"log", kLog},
                                 {"hardware", kHardware},
                                 {"mint_exec", kMintExec},
                                 {"realtime", kRealtime},
                                 {"fixed_high", kFixedHigh}};
constexpr Word kGrants[kGrantCount] = {
    {"log-ring", kLogRing},      {"bootfs", kBootfs},
    {"devicetree", kDevicetree}, {"platform-report", kPlatformReport},
    {"pressure", kPressure},     {"domain-factory", kDomainFactory}};
constexpr Word kPolicies[] = {{"critical", uint32_t(Policy::Critical)},
                              {"restart", uint32_t(Policy::Restart)},
                              {"once", uint32_t(Policy::Once)}};
constexpr Word kEndpoints[] = {{"new", uint32_t(Endpoint::New)},
                               {"keep", uint32_t(Endpoint::Keep)},
                               {"none", uint32_t(Endpoint::None)}};
constexpr Word kFaults[] = {{"debug_server", uint32_t(Faults::DebugServer)},
                            {"init", uint32_t(Faults::Init)}};
constexpr Word kProfiles[] = {{"normal", uint32_t(Profile::Normal)},
                              {"safe", uint32_t(Profile::Safe)},
                              {"both", uint32_t(Profile::Both)}};

enum Key : uint32_t {
	kImage,
	kSignature,
	kPolicy,
	kNeeds,
	kUses,
	kAuthority,
	kMayGive,
	kGrant,
	kEndpoint,
	kFaultsAt,
	kReady,
	kStop,
	kReserve,
	kLimit,
	kObjects,
	kProfile,
	kArg,
};
constexpr Word kKeys[] = {
    {"image", kImage},       {"signature", kSignature},
    {"policy", kPolicy},     {"needs", kNeeds},
    {"uses", kUses},         {"authority", kAuthority},
    {"may-give", kMayGive},  {"grant", kGrant},
    {"endpoint", kEndpoint}, {"faults", kFaultsAt},
    {"ready", kReady},       {"stop", kStop},
    {"reserve", kReserve},   {"limit", kLimit},
    {"objects", kObjects},   {"profile", kProfile},
    {"arg", kArg},
};

template <uint32_t N> const Word* find(const Word (&words)[N], StrView name)
{
	for (const Word& w : words) {
		if (w.name == name) {
			return &w;
		}
	}
	return nullptr;
}

bool blank(char c)
{
	return c == ' ' || c == '\t' || c == '\r';
}

// The next word of `rest`, which loses it; empty at the end.
StrView next_word(StrView& rest)
{
	size_t from = 0;
	while (from < rest.size() && blank(rest[from])) {
		from++;
	}
	size_t to = from;
	while (to < rest.size() && !blank(rest[to])) {
		to++;
	}
	const StrView word = rest.substr(from, to - from);
	rest = rest.substr(to);
	return word;
}

// Without the comment, if one begins at a word's start, and the blanks at both ends.
StrView trimmed(StrView line)
{
	size_t end = line.size();
	for (size_t i = 0; i < line.size(); i++) {
		if (line[i] == '#' && (i == 0 || blank(line[i - 1]))) {
			end = i;
			break;
		}
	}
	size_t from = 0;
	while (from < end && blank(line[from])) {
		from++;
	}
	while (end > from && blank(line[end - 1])) {
		end--;
	}
	return line.substr(from, end - from);
}

bool number(StrView s, uint64_t most, uint64_t& out)
{
	uint64_t v = 0;
	if (s.empty()) {
		return false;
	}
	for (const char c : s) {
		if (c < '0' || c > '9' || v > (most - uint64_t(c - '0')) / 10) {
			return false;
		}
		v = v * 10 + uint64_t(c - '0');
	}
	out = v;
	return true;
}

// `12`, `12K`, `12M`, `12G` or `12%`.
bool amount(StrView s, Amount& out)
{
	if (s.empty()) {
		return false;
	}
	uint64_t unit = 1;
	const char last = s[s.size() - 1];
	out.percent = last == '%';
	switch (last) {
	case 'K':
		unit = uint64_t{1} << 10;
		break;
	case 'M':
		unit = uint64_t{1} << 20;
		break;
	case 'G':
		unit = uint64_t{1} << 30;
		break;
	default:
		break;
	}
	const bool suffix = unit != 1 || out.percent;
	const uint64_t most = out.percent ? 100 : ~uint64_t{0} / unit;
	if (!number(s.substr(0, s.size() - (suffix ? 1 : 0)), most, out.value) || out.value == 0) {
		return false;
	}
	out.value *= unit;
	return true;
}

bool printable(StrView s)
{
	for (const char c : s) {
		if (c < 0x20 || c > 0x7E) {
			return false;
		}
	}
	return true;
}

class Parser
{
  public:
	Parser(StrView text, Origin origin, Entry (&out)[kServicesMax], uint32_t count, Error& error)
	    : text_(text), out_(out), error_(error), first_(count), count_(count), origin_(origin)
	{
	}

	bool run(uint32_t& count)
	{
		if (text_.size() > kTableMax) {
			return bad("the table is too large");
		}
		size_t at = 0;
		while (at < text_.size()) {
			const size_t found = text_.find('\n', at);
			const size_t end = found == StrView::npos ? text_.size() : found;
			line_++;
			if (!line(trimmed(text_.substr(at, end - at)))) {
				return false;
			}
			at = end + 1;
		}
		if (!close_entry() || !names() || !no_cycle()) {
			return false;
		}
		count = count_;
		return true;
	}

  private:
	bool bad(const char* text) { return bad_at(line_, text); }
	bool bad_at(uint32_t line, const char* text)
	{
		error_ = {.line = line, .text = text};
		return false;
	}

	Entry& now() { return out_[count_ - 1]; }
	// The words that name other services, looked up when all are known.
	struct Later {
		StrView needs, uses;
		uint32_t needs_line = 0, uses_line = 0;
	};

	bool line(StrView s)
	{
		if (s.empty()) {
			return true;
		}
		if (!printable_or_tabs(s)) {
			return bad("a character that is not printable ASCII");
		}
		StrView rest = s;
		const StrView word = next_word(rest);
		if (word == "service") {
			return close_entry() && open_entry(rest);
		}
		if (!open_) {
			return bad("a key before the first `service`");
		}
		const Word* const key = find(kKeys, word);
		if (key == nullptr) {
			return bad("an unknown key");
		}
		if (key->bit != kArg && (seen_ >> key->bit & 1) != 0) {
			return bad("the key is there twice");
		}
		seen_ |= uint32_t{1} << key->bit;
		const StrView value = trimmed(rest);
		if (value.empty()) {
			return bad("a key without a value");
		}
		return set(Key(key->bit), value);
	}
	static bool printable_or_tabs(StrView s)
	{
		for (const char c : s) {
			if (c != '\t' && (c < 0x20 || c > 0x7E)) {
				return false;
			}
		}
		return true;
	}

	bool open_entry(StrView rest)
	{
		const StrView name = next_word(rest);
		if (name.empty() || !next_word(rest).empty() || name.size() > kNameMax) {
			return bad("`service` takes one name of at most 31 characters");
		}
		for (uint32_t i = 0; i < count_; i++) {
			if (out_[i].name == name) {
				return bad("a service of that name is there already");
			}
		}
		if (count_ == kServicesMax) {
			return bad("too many services");
		}
		later_[count_] = {};
		out_[count_++] = {};
		Entry& e = now();
		e.name = name;
		e.line = line_;
		e.origin = origin_;
		e.profile = origin_ == Origin::Boot ? Profile::Both : Profile::Normal;
		seen_ = 0;
		open_ = true;
		return true;
	}
	bool close_entry()
	{
		if (!open_) {
			return true;
		}
		const Entry& e = now();
		if (e.image.empty()) {
			return bad_at(e.line, "a service without an `image`");
		}
		if (e.signature.empty()) {
			return bad_at(e.line, "a service without a `signature`");
		}
		for (uint32_t i = 0; i + 1 < count_; i++) {
			if (out_[i].signature == e.signature) {
				return bad_at(e.line, "another service has that signature");
			}
		}
		open_ = false;
		return true;
	}

	bool one(StrView value, StrView& out)
	{
		StrView rest = value;
		out = next_word(rest);
		return next_word(rest).empty() && out.size() <= kStringMax;
	}
	template <uint32_t N> bool choice(const Word (&words)[N], StrView value, uint32_t& out)
	{
		const Word* const w = find(words, value);
		if (w == nullptr) {
			return bad("the key has no such value");
		}
		out = w->bit;
		return true;
	}
	template <uint32_t N> bool bits(const Word (&words)[N], StrView value, uint32_t& out)
	{
		StrView rest = value;
		for (StrView w = next_word(rest); !w.empty(); w = next_word(rest)) {
			uint32_t bit = 0;
			if (!choice(words, w, bit)) {
				return false;
			}
			out |= bit;
		}
		return true;
	}
	bool seconds(StrView value, uint32_t& out)
	{
		uint64_t v = 0;
		if (!number(value, kSecondsMax, v) || v == 0) {
			return bad("not a number of seconds from 1 to 3600");
		}
		out = uint32_t(v);
		return true;
	}

	bool set(Key key, StrView value)
	{
		Entry& e = now();
		const bool volume = origin_ == Origin::Volume;
		uint32_t v = 0;
		uint64_t n = 0;
		switch (key) {
		case kImage:
			if (!one(value, e.image)) {
				return bad("`image` takes one name of at most 224 characters");
			}
			if ((value[0] == '/') != volume) {
				return bad(volume ? "an image of the volume is a path"
				                  : "a boot file has no `/` first");
			}
			return true;
		case kSignature:
			return one(value, e.signature) ||
			       bad("`signature` takes one name of at most 224 characters");
		case kPolicy:
			if (!choice(kPolicies, value, v)) {
				return false;
			}
			e.policy = Policy(v);
			return !volume || e.policy != Policy::Critical ||
			       bad("no service of the volume is `critical`");
		case kNeeds:
			later_[count_ - 1].needs = value;
			later_[count_ - 1].needs_line = line_;
			return true;
		case kUses:
			later_[count_ - 1].uses = value;
			later_[count_ - 1].uses_line = line_;
			return true;
		case kAuthority:
			return bits(kAuthorities, value, e.authority) &&
			       (!volume || (e.authority & ~uint32_t{kRealtime}) == 0 ||
			        bad("a service of the volume may have `realtime` alone"));
		case kMayGive:
			return !volume ? bits(kAuthorities, value, e.may_give) : not_there();
		case kGrant:
			return !volume ? bits(kGrants, value, e.grants) : not_there();
		case kEndpoint:
			if (!choice(kEndpoints, value, v)) {
				return false;
			}
			e.endpoint = Endpoint(v);
			return !volume || e.endpoint != Endpoint::Keep || not_there();
		case kFaultsAt:
			if (volume) {
				return not_there();
			}
			if (!choice(kFaults, value, v)) {
				return false;
			}
			e.faults = Faults(v);
			return true;
		case kReady:
			return seconds(value, e.ready);
		case kStop:
			return seconds(value, e.stop);
		case kReserve:
			return amount(value, e.reserve) || bad("not an amount of memory");
		case kLimit:
			return amount(value, e.limit) || bad("not an amount of memory");
		case kObjects:
			if (!number(value, ~uint32_t{0}, n) || n == 0) {
				return bad("not a count");
			}
			e.objects = uint32_t(n);
			return true;
		case kProfile:
			if (!choice(kProfiles, value, v)) {
				return false;
			}
			e.profile = Profile(v);
			return true;
		case kArg:
			if (e.arg_count == kArgsMax) {
				return bad("too many arguments");
			}
			if (!printable(value)) {
				return bad("an argument with a tab");
			}
			e.args[e.arg_count++] = value;
			return true;
		}
		return false;
	}
	bool not_there() { return bad("a service of the volume may not have that"); }

	bool find_all(uint32_t me, StrView words, uint32_t line, bool needs, uint64_t& out)
	{
		StrView rest = words;
		for (StrView w = next_word(rest); !w.empty(); w = next_word(rest)) {
			uint32_t i = 0;
			while (i < count_ && !(out_[i].name == w)) {
				i++;
			}
			if (i == count_) {
				return bad_at(line, "no service has that name");
			}
			if (i == me) {
				return bad_at(line, "a service that names itself");
			}
			if (needs && (uint32_t(out_[me].profile) & ~uint32_t(out_[i].profile)) != 0) {
				return bad_at(line, "it needs a service that its profile does not have");
			}
			if (needs && out_[i].endpoint == Endpoint::None && out_[i].policy != Policy::Once) {
				return bad_at(line, "it needs a service that has no endpoint");
			}
			out |= uint64_t{1} << i;
		}
		return true;
	}
	bool names()
	{
		for (uint32_t i = first_; i < count_; i++) {
			const Later& l = later_[i];
			if (!find_all(i, l.needs, l.needs_line, true, out_[i].needs) ||
			    !find_all(i, l.uses, l.uses_line, false, out_[i].uses)) {
				return false;
			}
		}
		return true;
	}
	// Takes away what needs nothing that is left, until nothing is left or nothing goes.
	bool no_cycle()
	{
#ifdef KAOS_SERVICETABLE_FLAW_CYCLE
		return true;
#endif
		uint64_t left = 0;
		for (uint32_t i = 0; i < count_; i++) {
			left |= uint64_t{1} << i;
		}
		for (bool went = true; went && left != 0;) {
			went = false;
			for (uint32_t i = 0; i < count_; i++) {
				if ((left >> i & 1) != 0 && (out_[i].needs & left) == 0) {
					left &= ~(uint64_t{1} << i);
					went = true;
				}
			}
		}
		for (uint32_t i = 0; i < count_; i++) {
			if ((left >> i & 1) != 0) {
				return bad_at(out_[i].line, "services that need each other in a circle");
			}
		}
		return true;
	}

	StrView text_;
	Entry (&out_)[kServicesMax];
	Error& error_;
	Later later_[kServicesMax]{};
	uint32_t first_, count_, line_ = 0, seen_ = 0;
	bool open_ = false;
	Origin origin_;
};

} // namespace

const char* grant_name(uint32_t bit)
{
	return kGrants[bit].name.data();
}

bool parse(kstd::StrView text, Origin origin, Entry (&out)[kServicesMax], uint32_t& count,
           Error& error)
{
	return Parser(text, origin, out, count, error).run(count);
}

} // namespace kaos::servicetable
