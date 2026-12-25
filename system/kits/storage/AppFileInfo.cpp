// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BAppFileInfo: BeOS's attributes, and resources of the same types and names (tools/mkmanifest).
#include <AppFileInfo.h>
#include <File.h>
#include <Message.h>
#include <Resources.h>
#include <TypeConstants.h>
#include <algorithm>
#include <cstring>
#include <fs_attr.h>
#include <memory>
#include <string>

namespace BPrivate {

struct AppFileData {
	BFile* file = nullptr;
	BResources resources;
	bool has_resources = false; // it is a file that can have some
	uint32 where = B_USE_BOTH_LOCATIONS;
};

} // namespace BPrivate

namespace {

struct What {
	const char* name;
	type_code type;
};
constexpr What kSignature{"BEOS:APP_SIG", B_MIME_STRING_TYPE}, kFlags{"BEOS:APP_FLAGS", 'APPF'},
    kTypes{"BEOS:FILE_TYPES", B_MESSAGE_TYPE}, kVersion{"BEOS:APP_VERSION", 'APPV'},
    kIcon{"BEOS:ICON", B_VECTOR_ICON_TYPE};
constexpr int32 kId = 1; // of each resource
constexpr size_t kMost = size_t{1} << 20;

status_t get(BPrivate::AppFileData& d, const What& what, std::string& out)
{
	if (d.file == nullptr) {
		return B_NO_INIT;
	}
	if (size_t size = 0; (d.where & B_USE_RESOURCES) != 0 && d.has_resources) {
		if (const void* const data = d.resources.LoadResource(what.type, kId, &size)) {
			out.assign(static_cast<const char*>(data), size);
			return B_OK;
		}
	}
	attr_info info{};
	if ((d.where & B_USE_ATTRIBUTES) == 0 || d.file->GetAttrInfo(what.name, &info) != B_OK) {
		return B_ENTRY_NOT_FOUND;
	}
	if (info.type != what.type || info.size < 0 || size_t(info.size) > kMost) {
		return B_BAD_DATA;
	}
	out.assign(size_t(info.size), '\0');
	const ssize_t got = d.file->ReadAttr(what.name, what.type, 0, out.data(), out.size());
	return got < 0 ? status_t(got) : size_t(got) == out.size() ? B_OK : B_IO_ERROR;
}

// Null: it is taken away.
status_t set(BPrivate::AppFileData& d, const What& what, const void* data, size_t size)
{
	if (d.file == nullptr) {
		return B_NO_INIT;
	}
	if ((d.where & B_USE_RESOURCES) != 0 && d.has_resources) {
		const bool there = d.resources.HasResource(what.type, kId);
		if (data != nullptr) {
			(void)d.resources.AddResource(what.type, kId, data, size, what.name);
		} else if (there) {
			(void)d.resources.RemoveResource(what.type, kId);
		}
		const status_t s = data != nullptr || there ? d.resources.Sync() : B_OK;
		if (s != B_OK) { // a program: its own word stays
			(void)d.resources.SetTo(d.file);
			if (s != B_NOT_ALLOWED || there || (d.where & B_USE_ATTRIBUTES) == 0) {
				return s;
			}
		}
	} else if ((d.where & B_USE_ATTRIBUTES) == 0) {
		return B_NOT_ALLOWED;
	}
	if ((d.where & B_USE_ATTRIBUTES) == 0) {
		return B_OK;
	}
	if (data == nullptr) {
		const status_t s = d.file->RemoveAttr(what.name);
		return s == B_ENTRY_NOT_FOUND ? B_OK : s;
	}
	const ssize_t put = d.file->WriteAttr(what.name, what.type, 0, data, size);
	return put < 0 ? status_t(put) : size_t(put) == size ? B_OK : B_IO_ERROR;
}

} // namespace

BAppFileInfo::BAppFileInfo() : fData(new BPrivate::AppFileData)
{
}
BAppFileInfo::BAppFileInfo(BFile* file) : BAppFileInfo()
{
	(void)SetTo(file);
}
BAppFileInfo::~BAppFileInfo()
{
	delete fData;
}
status_t BAppFileInfo::SetTo(BFile* file)
{
	const status_t s = BNodeInfo::SetTo(file);
	fData->file = s == B_OK ? file : nullptr;
	fData->has_resources = s == B_OK && fData->resources.SetTo(file) == B_OK;
	off_t size = 0; // an empty file gets attributes, and does not become one of resources
	if (fData->has_resources && file->GetSize(&size) == B_OK && size == 0) {
		fData->has_resources = false;
	}
	return s;
}

status_t BAppFileInfo::GetSignature(char* signature) const
{
	std::string text;
	if (signature == nullptr) {
		return B_BAD_VALUE;
	}
	if (const status_t s = get(*fData, kSignature, text); s != B_OK) {
		return s;
	}
	if (!BMimeType::IsValid(text.c_str())) {
		return B_BAD_DATA;
	}
	(void)strlcpy(signature, text.c_str(), B_MIME_TYPE_LENGTH);
	return B_OK;
}
status_t BAppFileInfo::SetSignature(const char* signature)
{
	if (signature != nullptr && !BMimeType::IsValid(signature)) {
		return B_BAD_VALUE;
	}
	return set(*fData, kSignature, signature,
	           signature == nullptr ? 0 : std::strlen(signature) + 1);
}

status_t BAppFileInfo::GetAppFlags(uint32* flags) const
{
	std::string bytes;
	if (flags == nullptr) {
		return B_BAD_VALUE;
	}
	const status_t s = get(*fData, kFlags, bytes);
	if (s != B_OK || bytes.size() != sizeof *flags) {
		return s != B_OK ? s : status_t{B_BAD_DATA};
	}
	std::memcpy(flags, bytes.data(), sizeof *flags);
	return B_OK;
}
status_t BAppFileInfo::SetAppFlags(uint32 flags)
{
	return set(*fData, kFlags, &flags, sizeof flags);
}
status_t BAppFileInfo::RemoveAppFlags()
{
	return set(*fData, kFlags, nullptr, 0);
}

status_t BAppFileInfo::GetSupportedTypes(BMessage* types) const
{
	std::string flat;
	if (types == nullptr) {
		return B_BAD_VALUE;
	}
	const status_t s = get(*fData, kTypes, flat);
	return s == B_OK ? types->Unflatten(flat.data(), ssize_t(flat.size())) : s;
}
status_t BAppFileInfo::SetSupportedTypes(const BMessage* types, bool update_mime_db)
{
	std::string flat;
	const char* each = nullptr;
	for (int32 i = 0; types != nullptr && types->FindString("types", i, &each) == B_OK; i++) {
		if (!BMimeType::IsValid(each)) {
			return B_BAD_VALUE;
		}
	}
	if (types != nullptr) {
		flat.resize(size_t(types->FlattenedSize()));
		if (const status_t s = types->Flatten(flat.data(), ssize_t(flat.size())); s != B_OK) {
			return s;
		}
	}
	status_t s = set(*fData, kTypes, types == nullptr ? nullptr : flat.data(), flat.size());
	char signature[B_MIME_TYPE_LENGTH];
	if (s == B_OK && update_mime_db && GetSignature(signature) == B_OK) {
		s = BMimeType(signature).SetSupportedTypes(types);
	}
	return s;
}
bool BAppFileInfo::IsSupportedType(const char* type) const
{
	BMessage types;
	const BMimeType asked(type);
	const char* each = nullptr;
	if (GetSupportedTypes(&types) == B_OK) {
		for (int32 i = 0; types.FindString("types", i, &each) == B_OK; i++) {
			if (BMimeType(each).Contains(&asked)) {
				return true;
			}
		}
	}
	return false;
}
bool BAppFileInfo::Supports(BMimeType* type) const
{
	BMessage types;
	const char* each = nullptr;
	if (type != nullptr && GetSupportedTypes(&types) == B_OK) {
		for (int32 i = 0; types.FindString("types", i, &each) == B_OK; i++) {
			if (*type == each) {
				return true;
			}
		}
	}
	return false;
}

// Both kinds are in one value, the application's first.
status_t BAppFileInfo::GetVersionInfo(version_info* info, version_kind kind) const
{
	std::string bytes;
	if (info == nullptr || (kind != B_APP_VERSION_KIND && kind != B_SYSTEM_VERSION_KIND)) {
		return B_BAD_VALUE;
	}
	if (const status_t s = get(*fData, kVersion, bytes); s != B_OK) {
		return s;
	}
	const size_t at = size_t(kind) * sizeof *info;
	if (bytes.size() < at + sizeof *info) {
		return kind == B_SYSTEM_VERSION_KIND ? B_ENTRY_NOT_FOUND : B_BAD_DATA;
	}
	std::memcpy(info, bytes.data() + at, sizeof *info);
	info->short_info[sizeof info->short_info - 1] = '\0';
	info->long_info[sizeof info->long_info - 1] = '\0';
	return B_OK;
}
status_t BAppFileInfo::SetVersionInfo(const version_info* info, version_kind kind)
{
	if (kind != B_APP_VERSION_KIND && kind != B_SYSTEM_VERSION_KIND) {
		return B_BAD_VALUE;
	}
	if (info == nullptr) {
		return set(*fData, kVersion, nullptr, 0);
	}
	version_info both[2]{};
	(void)GetVersionInfo(&both[0], B_APP_VERSION_KIND);
	(void)GetVersionInfo(&both[1], B_SYSTEM_VERSION_KIND);
	both[kind] = *info;
	return set(*fData, kVersion, both, sizeof both);
}

status_t BAppFileInfo::GetIcon(uint8** data, size_t* size) const
{
	std::string bytes;
	if (data == nullptr || size == nullptr) {
		return B_BAD_VALUE;
	}
	if (const status_t s = get(*fData, kIcon, bytes); s != B_OK) {
		return s;
	}
	auto copy = std::make_unique<uint8[]>(bytes.size());
	std::ranges::copy(bytes, copy.get());
	*data = copy.release();
	*size = bytes.size();
	return B_OK;
}
status_t BAppFileInfo::SetIcon(const uint8* data, size_t size, bool update_mime_db)
{
	status_t s = set(*fData, kIcon, data, size);
	char signature[B_MIME_TYPE_LENGTH];
	if (s == B_OK && update_mime_db && GetSignature(signature) == B_OK) {
		s = BMimeType(signature).SetIcon(data, size);
	}
	return s;
}

void BAppFileInfo::SetInfoLocation(info_location location)
{
	fData->where = location;
}
bool BAppFileInfo::IsUsingAttributes() const
{
	return (fData->where & B_USE_ATTRIBUTES) != 0;
}
bool BAppFileInfo::IsUsingResources() const
{
	return (fData->where & B_USE_RESOURCES) != 0 && fData->has_resources;
}
