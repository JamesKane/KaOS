// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "mime.hpp"

#include <TypeConstants.h>
#include <algorithm>
#include <cstring>

namespace kaos::registrar::mime {

namespace {

constexpr Attribute kAttributes[] = {
    {"META:TYPE", B_STRING_TYPE},
    {"META:S:DESC", 'MSDC'},
    {"META:L:DESC", 'MLDC'},
    {"META:PREF_APP", 'MSIG'},
    {"META:PPATH", 'MPTH'},
    {"META:EXTENS", B_MESSAGE_TYPE},
    {"META:SNIFF_RULE", B_STRING_TYPE},
    {"META:ATTR_INFO", B_MESSAGE_TYPE},
    {"META:FILE_TYPES", B_MESSAGE_TYPE},
    {"META:ICON", B_VECTOR_ICON_TYPE},
};
constexpr size_t kPartMax = 127, kClaimsMax = 16'384;

bool good_part(std::string_view part)
{
	constexpr std::string_view kOthers = "!#$&-^_.+";
	if (part.empty() || part.size() > kPartMax) {
		return false;
	}
#ifndef KAOS_REGISTRAR_FLAW_DOTS
	if (part.front() == '.') {
		return false;
	}
#endif
	return std::ranges::all_of(part, [&](char c) {
		return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
		       kOthers.find(c) != std::string_view::npos;
	});
}

} // namespace

Store::~Store() = default;

bool check_type(std::string_view type, std::string& out)
{
	out.assign(type);
	for (char& c : out) {
		c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
	}
	const size_t slash = out.find('/');
	const std::string_view all = out;
	if (slash == std::string::npos
	        ? good_part(all)
			: good_part(all.substr(0, slash)) && good_part(all.substr(slash + 1))) {
		return true;
	}
	out.clear();
	return false;
}

std::string supertype(std::string_view type)
{
	const size_t slash = type.find('/');
	return slash == std::string_view::npos ? std::string() : std::string(type.substr(0, slash));
}

const Attribute* find_attribute(std::string_view name)
{
	for (const Attribute& a : kAttributes) {
		if (name == a.name) {
			return &a;
		}
	}
	return nullptr;
}

std::string guess(std::span<const Kind> kinds, std::string_view name,
                  std::span<const std::byte> start)
{
	constexpr std::string_view kElf = "\x7f"
	                                  "ELF";
	if (start.size() >= kElf.size() && std::memcmp(start.data(), kElf.data(), kElf.size()) == 0) {
		return "application/x-vnd.be-elfexecutable";
	}
	const size_t dot = name.rfind('.');
	std::string extension(dot == std::string_view::npos ? std::string_view()
	                                                    : name.substr(dot + 1));
	for (char& c : extension) {
		c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
	}
	const auto by_rule = [&](bool claimed) {
		const Kind* best = nullptr;
		for (const Kind& k : kinds) {
			if (k.rule_claimed == claimed &&
			    (best == nullptr || k.rule.priority > best->rule.priority) &&
			    sniff::matches(k.rule, start)) {
				best = &k;
			}
		}
		return best;
	};
	const auto by_name = [&](bool claimed) -> const Kind* {
		const auto k = std::ranges::find_if(kinds, [&](const Kind& each) {
			return each.extensions_claimed == claimed && !extension.empty() &&
			       std::ranges::find(each.extensions, extension) != each.extensions.end();
		});
		return k == kinds.end() ? nullptr : &*k;
	};
#ifdef KAOS_REGISTRAR_FLAW_CLAIMED_RULES
	if (const Kind* const k = by_rule(true); k != nullptr) {
		return k->type;
	}
#endif
	const Kind* k = by_rule(false);
	k = k != nullptr ? k : by_name(false);
	k = k != nullptr ? k : by_name(true);
	if (k == nullptr && start.data() != nullptr && sniff::is_text(start)) {
		return "text/plain";
	}
	k = k != nullptr ? k : by_rule(true);
	return k != nullptr ? k->type : "application/octet-stream";
}

Kind Database::kind(const std::string& type) const
{
	Kind k;
	k.type = type;
	Value v;
	const auto here = [&](const char* which, bool& claimed) {
		Value other;
		if (get(type, which, v) != B_OK) {
			return false;
		}
		claimed = store_.read(Layer::User, type, which, other) != B_OK &&
		          store_.read(Layer::System, type, which, other) != B_OK;
		return true;
	};
	if (here("META:SNIFF_RULE", k.rule_claimed)) {
		sniff::Error error;
		(void)sniff::parse(std::string_view(v.data).substr(0, v.data.find('\0')), k.rule, error);
	}
	BMessage m;
	if (here("META:EXTENS", k.extensions_claimed) &&
	    m.Unflatten(v.data.data(), ssize_t(v.data.size())) == B_OK) {
		const char* text = nullptr;
		for (int32 i = 0; m.FindString("extensions", i, &text) == B_OK; i++) {
			std::string e(text[0] == '.' ? text + 1 : text);
			for (char& c : e) {
				c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
			}
			k.extensions.push_back(std::move(e));
		}
	}
	return k;
}

status_t Database::get(const std::string& type, const char* which, Value& out) const
{
	for (const Layer layer : {Layer::User, Layer::System, Layer::Claims}) {
		const status_t status = store_.read(layer, type, which, out);
		if (status == B_OK) {
			return out.type == kRemoved ? B_ENTRY_NOT_FOUND : B_OK;
		}
		if (status != B_ENTRY_NOT_FOUND) {
			return status;
		}
	}
	return B_ENTRY_NOT_FOUND;
}

status_t Database::set(const std::string& type, const char* which, const Value& value)
{
	const Attribute* const a = find_attribute(which);
	if (a == nullptr || value.type != a->type || std::string_view(which) == "META:PPATH") {
		return B_BAD_VALUE;
	}
	return store_.write(Layer::User, type, a->name, value);
}

status_t Database::unset(const std::string& type, const char* which)
{
	const Attribute* const a = find_attribute(which);
	if (a == nullptr) {
		return B_BAD_VALUE;
	}
	Value v;
	const bool below = store_.read(Layer::System, type, a->name, v) == B_OK ||
	                   store_.read(Layer::Claims, type, a->name, v) == B_OK;
	if (below) {
		return store_.write(Layer::User, type, a->name, {kRemoved, {}});
	}
	return store_.remove(Layer::User, type, a->name);
}

status_t Database::install(const std::string& type)
{
	Value v;
	if (store_.read(Layer::User, type, "META:TYPE", v) == B_OK && v.type == kRemoved) {
		return store_.remove(Layer::User, type, "META:TYPE");
	}
	return store_.make(Layer::User, type);
}

// A type of the system's that the user does not want keeps its file, and has nothing.
status_t Database::uninstall(const std::string& type)
{
	const bool mine = store_.has(Layer::User, type);
	const bool below = store_.has(Layer::System, type) || store_.has(Layer::Claims, type);
	if (!mine && !below) {
		return B_ENTRY_NOT_FOUND;
	}
	const status_t status = mine ? store_.unmake(Layer::User, type) : B_OK;
	if (status != B_OK || !below) {
		return status;
	}
	for (const Attribute& a : kAttributes) {
		if (const status_t s = store_.write(Layer::User, type, a.name, {kRemoved, {}}); s != B_OK) {
			return s;
		}
	}
	return B_OK;
}

bool Database::may(const Claimant& who, const std::string& type)
{
	return type == who.signature || std::ranges::find(who.file_types, type) != who.file_types.end();
}

status_t Database::claim(const Claimant& who, const std::string& type, const char* which,
                         const Value& value)
{
	const Attribute* const a = find_attribute(which);
	if (a == nullptr || value.type != a->type || std::string_view(which) == "META:PPATH") {
		return B_BAD_VALUE;
	}
	if (!may(who, type)) {
		return B_NOT_ALLOWED;
	}
	for (Claim& c : claims_) {
		if (c.folder == who.folder && c.type == type && c.which == a) {
			c.value = value; // its turn stays
			c.place = who.place;
			c.path = who.path;
			show(type, *a);
			return B_OK;
		}
	}
	if (claims_.size() >= kClaimsMax) {
		return B_NO_MEMORY;
	}
	claims_.push_back({who.folder, who.path, type, a, who.place, value});
	show(type, *a);
	return B_OK;
}

status_t Database::withdraw(const Claimant& who, const std::string& type, const char* which)
{
	const Attribute* const a = find_attribute(which);
	if (a == nullptr) {
		return B_BAD_VALUE;
	}
	if (!may(who, type)) {
		return B_NOT_ALLOWED;
	}
	std::erase_if(claims_, [&](const Claim& c) {
		return c.folder == who.folder && c.type == type && c.which == a;
	});
	show(type, *a);
	return B_OK;
}

void Database::sweep(const std::function<bool(const std::string& path)>& there)
{
	std::vector<Claim> gone;
	for (size_t i = 0; i < claims_.size();) {
		if (there(claims_[i].path)) {
			i++;
			continue;
		}
		gone.push_back(std::move(claims_[i]));
		claims_.erase(claims_.begin() + static_cast<std::ptrdiff_t>(i));
	}
	for (const Claim& c : gone) {
		show(c.type, *c.which);
	}
}

void Database::show(const std::string& type, const Attribute& which)
{
	const Claim* best = nullptr;
	for (const Claim& c : claims_) {
#ifdef KAOS_REGISTRAR_FLAW_PLACE
		const bool better = best == nullptr;
#else
		const bool better = best == nullptr || c.place < best->place;
#endif
		if (c.type == type && c.which == &which && better) {
			best = &c;
		}
	}
	if (best != nullptr) {
		(void)store_.write(Layer::Claims, type, which.name, best->value);
	} else {
		(void)store_.remove(Layer::Claims, type, which.name);
	}
}

std::string Database::preferred(const std::string& type) const
{
	for (const std::string& t : {type, supertype(type)}) {
		Value v;
		if (!t.empty() && get(t, "META:PREF_APP", v) == B_OK) {
			const std::string_view text = v.data;
			std::string out(text.substr(0, text.find('\0')));
			if (!out.empty()) {
				return out;
			}
		}
	}
	return {};
}

status_t Database::to(BMessage& claims) const
{
	for (const Claim& c : claims_) {
		BMessage m('KCLM');
		if (m.AddString("folder", c.folder.c_str()) != B_OK ||
		    m.AddString("path", c.path.c_str()) != B_OK ||
		    m.AddString("type", c.type.c_str()) != B_OK ||
		    m.AddString("which", c.which->name) != B_OK ||
		    m.AddInt32("place", int32(c.place)) != B_OK ||
		    m.AddData("data", B_RAW_TYPE, c.value.data.data(), ssize_t(c.value.data.size()),
		              false) != B_OK ||
		    claims.AddMessage("claim", &m) != B_OK) {
			return B_NO_MEMORY;
		}
	}
	return B_OK;
}

void Database::from(const BMessage& claims)
{
	claims_.clear();
	BMessage m;
	for (int32 i = 0; claims.FindMessage("claim", i, &m) == B_OK; i++) {
		Claim c;
		const void* data = nullptr;
		ssize_t size = 0;
		int32 place = 0;
		c.which = find_attribute(m.GetString("which", ""));
		if (c.which == nullptr || !check_type(m.GetString("type", ""), c.type) ||
		    m.FindInt32("place", &place) != B_OK || place < 1 || place > 3 ||
		    m.FindData("data", B_RAW_TYPE, &data, &size) != B_OK) {
			continue;
		}
		c.folder = m.GetString("folder", "");
		c.path = m.GetString("path", "");
		c.place = policy::Place(place);
		c.value = {c.which->type, std::string(static_cast<const char*>(data), size_t(size))};
		claims_.push_back(std::move(c));
	}
}

} // namespace kaos::registrar::mime
