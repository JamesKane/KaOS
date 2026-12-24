// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BPropertyInfo (LLD-04.5 §3.1). Its flat form is a message, since it comes from the program that
// one scripts: one check for both.
#include <Message.h>
#include <PropertyInfo.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iterator>
#include <string>
#include <vector>

namespace BPrivate {

struct PropertyInfoData {
	const property_info* properties = nullptr;
	const value_info* values = nullptr;
	bool frees = false;
	// What came out of a flat one. The strings do not move.
	std::vector<property_info> own_properties;
	std::vector<value_info> own_values;
	std::deque<std::string> strings;

	~PropertyInfoData() { let_go(); }
	void let_go()
	{
		if (frees) {
			std::free(const_cast<property_info*>(properties));
			std::free(const_cast<value_info*>(values));
		}
		properties = nullptr;
		values = nullptr;
		frees = false;
	}
	const char* keep(const char* text)
	{
		return text == nullptr ? nullptr : strings.emplace_back(text).c_str();
	}
};

namespace {

template <class T> int32 count(const T* table)
{
	int32 n = 0;
	while (table != nullptr && table[n].name != nullptr) {
		n++;
	}
	return n;
}
// The first error stays.
struct Sum {
	status_t status = B_OK;
	template <class F> Sum& then(F&& f)
	{
		if (status == B_OK) {
			status = f();
		}
		return *this;
	}
	Sum& text(BMessage& m, const char* name, const char* value)
	{
		return then([&] { return value == nullptr ? B_OK : m.AddString(name, value); });
	}
	Sum& number(BMessage& m, const char* name, uint32 value)
	{
		return then([&] { return m.AddUInt32(name, value); });
	}
	template <size_t N> Sum& list(BMessage& m, const char* name, const uint32 (&values)[N])
	{
		for (size_t i = 0; i < N && values[i] != 0; i++) {
			number(m, name, values[i]);
		}
		return *this;
	}
	Sum& message(BMessage& m, const char* name, const BMessage& value)
	{
		return then([&] { return m.AddMessage(name, &value); });
	}
};

status_t to_message(const BPropertyInfo& info, BMessage& m)
{
	m.what = B_PROPERTY_INFO_TYPE;
	Sum sum;
	for (int32 i = 0; i < info.CountProperties(); i++) {
		const property_info& p = info.Properties()[i];
		BMessage one;
		sum.text(one, "name", p.name)
		    .text(one, "usage", p.usage)
		    .number(one, "extra", p.extra_data);
		sum.list(one, "command", p.commands).list(one, "specifier", p.specifiers);
		sum.list(one, "type", p.types);
		for (const compound_type& c : p.ctypes) {
			if (c.pairs[0].name == nullptr) {
				break;
			}
			BMessage compound;
			for (const auto& pair : c.pairs) {
				if (pair.name == nullptr) {
					break;
				}
				sum.text(compound, "name", pair.name).number(compound, "type", pair.type);
			}
			sum.message(one, "compound", compound);
		}
		sum.message(m, "property", one);
	}
	for (int32 i = 0; i < info.CountValues(); i++) {
		const value_info& v = info.Values()[i];
		BMessage one;
		sum.text(one, "name", v.name).text(one, "usage", v.usage).number(one, "value", v.value);
		sum.number(one, "kind", v.kind).number(one, "extra", v.extra_data);
		sum.message(m, "value", one);
	}
	return sum.status;
}

// Longer lists than there is room for are cut.
template <size_t N> void read_list(const BMessage& m, const char* name, uint32 (&to)[N])
{
	for (size_t i = 0; i < N && m.FindUInt32(name, int32(i), &to[i]) == B_OK && to[i] != 0; i++) {
	}
}
status_t from_message(const BMessage& m, PropertyInfoData& d)
{
	BMessage one;
	status_t status = B_OK;
	for (int32 i = 0; (status = m.FindMessage("property", i, &one)) == B_OK; i++) {
		property_info p;
		p.name = d.keep(one.GetString("name"));
		if (p.name == nullptr) { // the table would end here
			return B_BAD_VALUE;
		}
		p.usage = d.keep(one.GetString("usage"));
		p.extra_data = one.GetUInt32("extra", 0);
		read_list(one, "command", p.commands);
		read_list(one, "specifier", p.specifiers);
		read_list(one, "type", p.types);
		BMessage compound;
		for (size_t c = 0; c < std::size(p.ctypes); c++) {
			status = one.FindMessage("compound", int32(c), &compound);
			if (status == B_NO_MEMORY) {
				return status;
			}
			if (status != B_OK) {
				break;
			}
			for (size_t n = 0; n < std::size(p.ctypes[c].pairs); n++) {
				auto& pair = p.ctypes[c].pairs[n];
				pair.name = d.keep(compound.GetString("name", int32(n), nullptr));
				pair.type = compound.GetUInt32("type", int32(n), 0);
			}
		}
		d.own_properties.push_back(p);
	}
	if (status == B_NO_MEMORY) {
		return status;
	}
	for (int32 i = 0; (status = m.FindMessage("value", i, &one)) == B_OK; i++) {
		value_info v;
		v.name = d.keep(one.GetString("name"));
		if (v.name == nullptr) {
			return B_BAD_VALUE;
		}
		v.usage = d.keep(one.GetString("usage"));
		v.value = one.GetUInt32("value", 0);
		v.kind = one.GetUInt32("kind", 0) == B_COMMAND_KIND ? B_COMMAND_KIND : B_TYPE_CODE_KIND;
		v.extra_data = one.GetUInt32("extra", 0);
		d.own_values.push_back(v);
	}
	if (status == B_NO_MEMORY) {
		return status;
	}
	d.own_properties.emplace_back();
	d.own_values.emplace_back();
	d.properties = d.own_properties.data();
	d.values = d.own_values.data();
	return B_OK;
}

} // namespace

} // namespace BPrivate

using namespace BPrivate;

BPropertyInfo::BPropertyInfo(const property_info* properties, const value_info* values,
                             bool free_on_delete)
    : fData(new PropertyInfoData)
{
	fData->properties = properties;
	fData->values = values;
	fData->frees = free_on_delete;
}
BPropertyInfo::~BPropertyInfo()
{
	delete fData;
}

int32 BPropertyInfo::FindMatch(BMessage* message, int32 index, BMessage*, int32 form,
                               const char* property, void* data) const
{
	if (message == nullptr || property == nullptr) {
		return B_ERROR;
	}
	const property_info* const table = fData->properties;
	for (int32 i = 0; table != nullptr && table[i].name != nullptr; i++) {
		if (std::strcmp(table[i].name, property) == 0 &&
		    FindCommand(message->what, index, &table[i]) &&
		    FindSpecifier(uint32(form), &table[i])) {
			if (data != nullptr) {
				*static_cast<uint32*>(data) = table[i].extra_data;
			}
			return i;
		}
	}
	return B_ERROR;
}
bool BPropertyInfo::FindCommand(uint32 what, int32 index, const property_info* property)
{
	const auto& list = property->commands;
	if (list[0] == 0) {
		return true;
	}
#ifdef KAOS_BE_FLAW_EVERY_INDEX
	(void)index;
#else
	if (index != 0) { // on the way to something else
		return true;
	}
#endif
	return std::ranges::find(list, what) != std::end(list);
}
bool BPropertyInfo::FindSpecifier(uint32 form, const property_info* property)
{
	const auto& list = property->specifiers;
	return list[0] == 0 || std::ranges::find(list, form) != std::end(list);
}

bool BPropertyInfo::IsFixedSize() const
{
	return false;
}
type_code BPropertyInfo::TypeCode() const
{
	return B_PROPERTY_INFO_TYPE;
}
ssize_t BPropertyInfo::FlattenedSize() const
{
	BMessage m;
	const status_t status = to_message(*this, m);
	return status == B_OK ? m.FlattenedSize() : status;
}
status_t BPropertyInfo::Flatten(void* buffer, ssize_t size) const
{
	BMessage m;
	const status_t status = buffer == nullptr ? B_BAD_VALUE : to_message(*this, m);
	return status == B_OK ? m.Flatten(static_cast<char*>(buffer), size) : status;
}
status_t BPropertyInfo::Unflatten(type_code code, const void* buffer, ssize_t size)
{
	if (code != B_PROPERTY_INFO_TYPE) {
		return B_BAD_TYPE;
	}
	if (buffer == nullptr || size < 0) {
		return B_BAD_VALUE;
	}
	BMessage m;
	status_t status = m.Unflatten(buffer, size_t(size));
	if (status != B_OK) {
		return status;
	}
	if (m.what != B_PROPERTY_INFO_TYPE) {
		return B_BAD_VALUE;
	}
	PropertyInfoData* fresh = nullptr;
	try {
		fresh = new PropertyInfoData;
		status = from_message(m, *fresh);
	} catch (const std::bad_alloc&) {
		status = B_NO_MEMORY;
	}
	if (status == B_OK) {
		std::swap(fData, fresh);
	}
	delete fresh;
	return status;
}

const property_info* BPropertyInfo::Properties() const
{
	return fData->properties;
}
const value_info* BPropertyInfo::Values() const
{
	return fData->values;
}
int32 BPropertyInfo::CountProperties() const
{
	return count(fData->properties);
}
int32 BPropertyInfo::CountValues() const
{
	return count(fData->values);
}

namespace {

void print_code(uint32 code)
{
	char text[5];
	for (uint32 i = 0; i < 4; i++) {
		const auto c = char(code >> (24 - 8 * i));
		text[i] = c >= ' ' && c <= '~' ? c : '.';
	}
	text[4] = '\0';
	std::printf(" '%s'", text);
}

} // namespace

void BPropertyInfo::PrintToStream() const
{
	for (int32 i = 0; i < CountProperties(); i++) {
		const property_info& p = fData->properties[i];
		std::printf("%s:", p.name);
		for (const uint32 c : p.commands) {
			if (c != 0) {
				print_code(c);
			}
		}
		std::printf(" specifiers");
		for (const uint32 s : p.specifiers) {
			if (s != 0) {
				std::printf(" %u", unsigned(s));
			}
		}
		std::printf(" types");
		for (const uint32 t : p.types) {
			if (t != 0) {
				print_code(t);
			}
		}
		std::printf("%s%s\n", p.usage == nullptr ? "" : "  # ", p.usage == nullptr ? "" : p.usage);
	}
	for (int32 i = 0; i < CountValues(); i++) {
		const value_info& v = fData->values[i];
		std::printf("%s =", v.name);
		print_code(v.value);
		std::printf("%s%s\n", v.usage == nullptr ? "" : "  # ", v.usage == nullptr ? "" : v.usage);
	}
}
