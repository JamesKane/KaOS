// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BMessage's specifiers (LLD-04.5 §4.1): the last one added is looked at first.
#include "message_data.hpp"

#include <Message.h>

using namespace BPrivate;

namespace {

constexpr const char* kField = "specifiers";

status_t with_property(uint32 form, const char* property, BMessage& specifier)
{
	specifier.what = form;
	return property == nullptr ? B_BAD_VALUE : specifier.AddString("property", property);
}

} // namespace

status_t BMessage::AddSpecifier(const BMessage* specifier)
{
	status_t status = AddMessage(kField, specifier);
	int32 count = 0;
	if (status == B_OK) {
		type_code type = 0;
		status = GetInfo(kField, &type, &count);
	}
	if (status == B_OK) {
		fData->specifier = count - 1;
	}
	return status;
}
status_t BMessage::AddSpecifier(const char* property)
{
	BMessage specifier;
	const status_t status = with_property(B_DIRECT_SPECIFIER, property, specifier);
	return status == B_OK ? AddSpecifier(&specifier) : status;
}
status_t BMessage::AddSpecifier(const char* property, int32 index)
{
	BMessage specifier;
	status_t status = with_property(B_INDEX_SPECIFIER, property, specifier);
	if (status == B_OK) {
		status = specifier.AddInt32("index", index);
	}
	return status == B_OK ? AddSpecifier(&specifier) : status;
}
status_t BMessage::AddSpecifier(const char* property, int32 index, int32 range)
{
	if (range < 0) {
		return B_BAD_VALUE;
	}
	BMessage specifier;
	status_t status = with_property(B_RANGE_SPECIFIER, property, specifier);
	if (status == B_OK) {
		status = specifier.AddInt32("index", index);
	}
	if (status == B_OK) {
		status = specifier.AddInt32("range", range);
	}
	return status == B_OK ? AddSpecifier(&specifier) : status;
}
status_t BMessage::AddSpecifier(const char* property, const char* name)
{
	BMessage specifier;
	status_t status = with_property(B_NAME_SPECIFIER, property, specifier);
	if (status == B_OK) {
		status = specifier.AddString("name", name);
	}
	return status == B_OK ? AddSpecifier(&specifier) : status;
}

status_t BMessage::SetCurrentSpecifier(int32 index)
{
	int32 count = 0;
	type_code type = 0;
	if (GetInfo(kField, &type, &count) != B_OK || type != B_MESSAGE_TYPE || index < 0 ||
	    index >= count) {
		return B_BAD_INDEX;
	}
	fData->specifier = index;
	return B_OK;
}
status_t BMessage::GetCurrentSpecifier(int32* index, BMessage* specifier, int32* form,
                                       const char** property) const
{
	if (fData == nullptr || fData->delivery == nullptr || fData->specifier < 0) {
		return B_BAD_SCRIPT_SYNTAX;
	}
	if (index != nullptr) {
		*index = fData->specifier;
	}
	if (specifier == nullptr) {
		return form == nullptr && property == nullptr ? B_OK : B_BAD_VALUE;
	}
	const status_t status = FindMessage(kField, fData->specifier, specifier);
	if (status != B_OK) {
		return status == B_NO_MEMORY ? status : B_BAD_SCRIPT_SYNTAX;
	}
	if (form != nullptr) {
		*form = int32(specifier->what);
	}
	if (property != nullptr && specifier->FindString("property", property) != B_OK) {
		return B_BAD_SCRIPT_SYNTAX;
	}
	return B_OK;
}
bool BMessage::HasSpecifiers() const
{
	return HasMessage(kField);
}
status_t BMessage::PopSpecifier()
{
	if (fData == nullptr || fData->delivery == nullptr || fData->specifier < 0) {
		return B_BAD_VALUE;
	}
	fData->specifier--;
	return B_OK;
}
