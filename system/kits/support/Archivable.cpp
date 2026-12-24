// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BArchivable and the search for a class by its name (LLD-04.1 §4.7). A message is data: it can
// name a class that this program has, and nothing else happens because of it.
#include <Archivable.h>
#include <cerrno>
#include <cstdlib>
#include <dlfcn.h>
#include <typeinfo>

namespace {

bool is_digit(char c)
{
	return c >= '0' && c <= '9';
}
bool is_letter(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || is_digit(c);
}

// "4View" or "N3app4ViewE", as typeid says it, to "View" or "app::View". Empty: a template, or
// something else that has no plain name.
BString plain_name(const char* mangled)
{
	BString name;
	const bool nested = *mangled == 'N';
	mangled += nested ? 1 : 0;
	do {
		char* rest = nullptr;
		const unsigned long length = is_digit(*mangled) ? std::strtoul(mangled, &rest, 10) : 0;
		if (length == 0 || strnlen(rest, length) != length) {
			return BString();
		}
		name << (name.IsEmpty() ? "" : "::") << std::string_view(rest, length);
		mangled = rest + length;
	} while (nested && *mangled != 'E');
	return mangled[nested ? 1 : 0] == 0 ? name : BString();
}

// The symbol of Class::Instantiate(BMessage*); empty: that is no name of a class.
BString symbol_of(std::string_view name)
{
	BString symbol("_ZN");
	for (;;) {
		const size_t end = name.find("::");
		const std::string_view part = name.substr(0, end);
		if (part.empty() || part.size() > 512 || is_digit(part[0])) {
			return BString();
		}
		for (const char c : part) {
			if (!is_letter(c)) {
				return BString();
			}
		}
		symbol << uint64(part.size()) << part;
		if (end == std::string_view::npos) {
			break;
		}
		name = name.substr(end + 2);
	}
	return symbol << "11InstantiateEP8BMessage";
}

instantiation_func find(const char* class_name, status_t& status)
{
	const BString symbol = class_name == nullptr ? BString() : symbol_of(class_name);
	if (symbol.IsEmpty()) {
		status = B_BAD_VALUE;
		return nullptr;
	}
	auto* const function =
	    reinterpret_cast<instantiation_func>(dlsym(RTLD_DEFAULT, symbol.String()));
	status = function == nullptr ? B_NAME_NOT_FOUND : B_OK;
	return function;
}

} // namespace

BArchivable::BArchivable() = default;
BArchivable::BArchivable(BMessage*)
{
}
BArchivable::~BArchivable() = default;
BArchivable::BArchivable(const BArchivable&) = default;
BArchivable& BArchivable::operator=(const BArchivable&) = default;

status_t BArchivable::Archive(BMessage* into, bool) const
{
	if (into == nullptr) {
		return B_BAD_VALUE;
	}
	const BString name = plain_name(typeid(*this).name());
	return name.IsEmpty() ? B_BAD_TYPE : into->AddString("class", name);
}
BArchivable* BArchivable::Instantiate(BMessage*)
{
	return nullptr;
}
status_t BArchivable::Perform(perform_code, void*)
{
	return B_NAME_NOT_FOUND;
}

BArchivable* instantiate_object(BMessage* archive, image_id* id)
{
	status_t status = B_BAD_VALUE;
	const char* name = nullptr;
	instantiation_func function = nullptr;
	if (archive != nullptr && archive->FindString("class", &name) == B_OK) {
		function = find(name, status);
		if (status == B_NAME_NOT_FOUND && id != nullptr && archive->HasString("add_on")) {
			// The roster finds an installed add-on by its signature (P2.registrar). Until it does,
			// none is installed.
			status = B_LAUNCH_FAILED_APP_NOT_FOUND;
		}
	}
	if (id != nullptr) {
		*id = status;
	}
	if (function == nullptr) {
		errno = status;
		return nullptr;
	}
	return function(archive);
}
BArchivable* instantiate_object(BMessage* archive)
{
	return instantiate_object(archive, nullptr);
}
bool validate_instantiation(const BMessage* archive, const char* class_name)
{
	const char* name = nullptr;
	for (int32 i = 0; archive != nullptr && class_name != nullptr &&
	                  archive->FindString("class", i, &name) == B_OK;
	     i++) {
		if (std::string_view(name) == class_name) {
			return true;
		}
	}
	errno = B_MISMATCHED_VALUES;
	return false;
}
instantiation_func find_instantiation_func(const char* class_name)
{
	status_t status = B_OK;
	instantiation_func const function = find(class_name, status);
	if (function == nullptr) {
		errno = status;
	}
	return function;
}
instantiation_func find_instantiation_func(BMessage* archive)
{
	return find_instantiation_func(archive == nullptr ? nullptr : archive->GetString("class"));
}
