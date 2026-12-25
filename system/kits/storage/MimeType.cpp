// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BMimeType: the registrar's rules (mime.hpp) over the database's files, which every program may
// read. Only the registrar writes them.
#include "../../servers/registrar/mime.hpp"
#include "../../servers/registrar/requests.hpp"
#include "../app/roster/link.hpp"

#include <Autolock.h>
#include <Directory.h>
#include <File.h>
#include <Mime.h>
#include <Roster.h>
#include <String.h>
#include <TypeConstants.h>
#include <algorithm>
#include <cstring>
#include <fs_attr.h>
#include <kaos/sniff/sniff.hpp>
#include <memory>
#include <set>
#include <string>
#include <sys/stat.h>

namespace BPrivate {

struct MimeTypeData {
	std::string shown, type; // as it was written, and as the database has it
	status_t status = B_NO_INIT;
};

} // namespace BPrivate

using BPrivate::Link;
using BPrivate::registrar_link;
using namespace kaos::registrar;

constinit const char* const B_APP_MIME_TYPE = "application/x-vnd.be-elfexecutable";
constinit const char* const B_ELF_APP_MIME_TYPE = "application/x-vnd.be-elfexecutable";
constinit const char* const B_RESOURCE_MIME_TYPE = "application/x-be-resource";
constinit const char* const B_FILE_MIME_TYPE = "application/octet-stream";

namespace {

constexpr size_t kValueMax = size_t{1} << 20;
constexpr const char* kPlaces[] = {"/home/config/settings/mime_db", "/system/data/mime_db",
                                   "/var/lib/registrar/mime_claims"}; // as mime::Layer

std::string path_of(mime::Layer layer, const std::string& type)
{
	return std::string(kPlaces[size_t(layer)]) + '/' + type;
}

// To be read; the registrar has the one that writes.
class Files final : public mime::Store
{
  public:
	status_t read(mime::Layer layer, const std::string& type, const char* which,
	              mime::Value& out) const override
	{
		const BNode node(path_of(layer, type).c_str());
		attr_info info{};
		if (node.InitCheck() != B_OK || node.GetAttrInfo(which, &info) != B_OK) {
			return B_ENTRY_NOT_FOUND;
		}
		if (info.size < 0 || size_t(info.size) > kValueMax) {
			return B_BAD_DATA;
		}
		out.type = info.type;
		out.data.assign(size_t(info.size), '\0');
		const ssize_t got = node.ReadAttr(which, info.type, 0, out.data.data(), out.data.size());
		return got < 0 ? status_t(got) : size_t(got) == out.data.size() ? B_OK : B_IO_ERROR;
	}
	status_t write(mime::Layer, const std::string&, const char*, const mime::Value&) override
	{
		return B_NOT_ALLOWED;
	}
	status_t remove(mime::Layer, const std::string&, const char*) override { return B_NOT_ALLOWED; }
	status_t make(mime::Layer, const std::string&) override { return B_NOT_ALLOWED; }
	status_t unmake(mime::Layer, const std::string&) override { return B_NOT_ALLOWED; }
	bool has(mime::Layer layer, const std::string& type) const override
	{
		return BNode(path_of(layer, type).c_str()).InitCheck() == B_OK;
	}

	// What there is below, in all layers.
	static std::set<std::string> names(const std::string& supertype)
	{
		std::set<std::string> out;
		std::string checked;
		for (const mime::Layer layer :
		     {mime::Layer::User, mime::Layer::System, mime::Layer::Claims}) {
			BDirectory directory(path_of(layer, supertype).c_str());
			entry_ref ref;
			while (directory.InitCheck() == B_OK && directory.GetNextRef(&ref) == B_OK) {
				const std::string name =
				    supertype.empty() ? std::string(ref.name) : supertype + '/' + ref.name;
				if (mime::check_type(name, checked) && checked == name) {
					out.insert(name);
				}
			}
		}
		return out;
	}
};
const mime::Database& database()
{
	static auto* const files = new Files;
	static const auto* const all = new mime::Database(*files);
	return *all;
}

// Every type that a file's bytes or name can show, for a while: to read them all takes hundreds of
// files. What this program sets counts at once, and what others do within that time.
struct Kinds {
	static constexpr bigtime_t kFresh = 3'000'000;
	BLocker lock{"mime kinds"};
	std::shared_ptr<const std::vector<mime::Kind>> all;
	bigtime_t when = 0;
};
Kinds& known()
{
	static auto* const kinds = new Kinds;
	return *kinds;
}
std::shared_ptr<const std::vector<mime::Kind>> kinds()
{
	Kinds& k = known();
	const BAutolock hold(k.lock);
	if (k.all == nullptr || system_time() - k.when > Kinds::kFresh) {
		auto fresh = std::make_shared<std::vector<mime::Kind>>();
		for (const std::string& super : Files::names("")) {
			for (const std::string& type : Files::names(super)) {
				if (mime::Kind one = database().kind(type);
				    !one.rule.groups.empty() || !one.extensions.empty()) {
					fresh->push_back(std::move(one));
				}
			}
		}
		k.all = std::move(fresh);
		k.when = system_time();
	}
	return k.all;
}
void forget_kinds()
{
	const BAutolock hold(known().lock);
	known().all = nullptr;
}

status_t value_of(const BPrivate::MimeTypeData& d, const char* which, mime::Value& out)
{
	return d.status != B_OK ? d.status : database().get(d.type, which, out);
}
status_t text_of(const BPrivate::MimeTypeData& d, const char* which, char* text)
{
	mime::Value v;
	if (text == nullptr) {
		return B_BAD_VALUE;
	}
	if (const status_t s = value_of(d, which, v); s != B_OK) {
		return s;
	}
	(void)strlcpy(text, v.data.c_str(), B_MIME_TYPE_LENGTH);
	return B_OK;
}
status_t message_of(const BPrivate::MimeTypeData& d, const char* which, BMessage* message)
{
	mime::Value v;
	if (message == nullptr) {
		return B_BAD_VALUE;
	}
	const status_t s = value_of(d, which, v);
	return s == B_OK ? message->Unflatten(v.data.data(), ssize_t(v.data.size())) : s;
}

status_t change(const BMessage& m)
{
	const status_t s = registrar_link().ask(m);
	forget_kinds();
	return s;
}
// Null: it is taken away.
status_t set(const BPrivate::MimeTypeData& d, const char* which, const void* data, size_t size)
{
	if (d.status != B_OK) {
		return d.status;
	}
	BMessage m(data == nullptr ? kMimeUnset : kMimeSet);
	(void)m.AddString("type", d.type.c_str());
	(void)m.AddString("which", which);
	if (data != nullptr) {
		const status_t s = size > kValueMax ? status_t{B_BAD_VALUE}
		                                    : m.AddData("data", mime::find_attribute(which)->type,
		                                                data, ssize_t(size), false);
		if (s != B_OK) {
			return s;
		}
	}
	return change(m);
}
status_t set(const BPrivate::MimeTypeData& d, const char* which, const char* text)
{
	const size_t size = text == nullptr ? 0 : std::strlen(text) + 1;
	return size > B_MIME_TYPE_LENGTH ? status_t{B_BAD_VALUE}
	                                 : set(d, which, static_cast<const void*>(text), size);
}
status_t set(const BPrivate::MimeTypeData& d, const char* which, const BMessage* message)
{
	if (message == nullptr) {
		return set(d, which, nullptr, 0);
	}
	std::string flat(size_t(message->FlattenedSize()), '\0');
	const status_t s = message->Flatten(flat.data(), ssize_t(flat.size()));
	return s == B_OK ? set(d, which, flat.data(), flat.size()) : s;
}
status_t of_type(const BPrivate::MimeTypeData& d, uint32 what)
{
	if (d.status != B_OK) {
		return d.status;
	}
	BMessage m(what);
	(void)m.AddString("type", d.type.c_str());
	return change(m);
}

} // namespace

// ---- The name -----------------------------------------------------------------------------------

BMimeType::BMimeType() : fData(new BPrivate::MimeTypeData)
{
}
BMimeType::BMimeType(const char* type) : BMimeType()
{
	(void)SetTo(type);
}
BMimeType::~BMimeType()
{
	delete fData;
}
status_t BMimeType::SetTo(const char* type)
{
	Unset();
	fData->status = B_BAD_VALUE;
	if (IsValid(type)) {
		fData->shown = type;
		(void)mime::check_type(type, fData->type);
		fData->status = B_OK;
	}
	return fData->status;
}
void BMimeType::Unset()
{
	*fData = {};
}
status_t BMimeType::InitCheck() const
{
	return fData->status;
}
const char* BMimeType::Type() const
{
	return fData->status == B_OK ? fData->shown.c_str() : nullptr;
}
bool BMimeType::IsValid() const
{
	return fData->status == B_OK;
}
bool BMimeType::IsValid(const char* type)
{
	std::string checked;
	return type != nullptr && std::strlen(type) < B_MIME_TYPE_LENGTH &&
	       mime::check_type(type, checked);
}
bool BMimeType::IsSupertypeOnly() const
{
	return IsValid() && fData->type.find('/') == std::string::npos;
}
status_t BMimeType::GetSupertype(BMimeType* supertype) const
{
	if (supertype == nullptr || !IsValid() || IsSupertypeOnly()) {
		return B_BAD_VALUE;
	}
	return supertype->SetTo(fData->shown.substr(0, fData->shown.find('/')).c_str());
}
bool BMimeType::operator==(const BMimeType& type) const
{
	return fData->type == type.fData->type;
}
bool BMimeType::operator==(const char* type) const
{
	return *this == BMimeType(type);
}
bool BMimeType::Contains(const BMimeType* type) const
{
	return type != nullptr && IsValid() && type->IsValid() &&
	       (*this == *type || fData->type == mime::supertype(type->fData->type));
}

// ---- What is known of it ------------------------------------------------------------------------

bool BMimeType::IsInstalled() const
{
	const Files files;
	return IsValid() && (files.has(mime::Layer::User, fData->type) ||
	                     files.has(mime::Layer::System, fData->type) ||
	                     files.has(mime::Layer::Claims, fData->type));
}
status_t BMimeType::GetPreferredApp(char* signature, app_verb) const
{
	return text_of(*fData, "META:PREF_APP", signature);
}
status_t BMimeType::GetShortDescription(char* description) const
{
	return text_of(*fData, "META:S:DESC", description);
}
status_t BMimeType::GetLongDescription(char* description) const
{
	return text_of(*fData, "META:L:DESC", description);
}
status_t BMimeType::GetFileExtensions(BMessage* extensions) const
{
	return message_of(*fData, "META:EXTENS", extensions);
}
status_t BMimeType::GetAttrInfo(BMessage* info) const
{
	return message_of(*fData, "META:ATTR_INFO", info);
}
status_t BMimeType::GetSupportedTypes(BMessage* types) const
{
	return message_of(*fData, "META:FILE_TYPES", types);
}
status_t BMimeType::GetSnifferRule(BString* rule) const
{
	mime::Value v;
	if (rule == nullptr) {
		return B_BAD_VALUE;
	}
	const status_t s = value_of(*fData, "META:SNIFF_RULE", v);
	if (s == B_OK) {
		rule->SetTo(v.data.c_str());
	}
	return s;
}
status_t BMimeType::GetIcon(uint8** data, size_t* size) const
{
	mime::Value v;
	if (data == nullptr || size == nullptr) {
		return B_BAD_VALUE;
	}
	if (const status_t s = value_of(*fData, "META:ICON", v); s != B_OK) {
		return s;
	}
	auto copy = std::make_unique<uint8[]>(v.data.size());
	std::ranges::copy(v.data, copy.get());
	*data = copy.release();
	*size = v.data.size();
	return B_OK;
}
status_t BMimeType::GetSupportingApps(BMessage* signatures) const
{
	if (signatures == nullptr || !IsValid()) {
		return B_BAD_VALUE;
	}
	const std::string super = IsSupertypeOnly() ? fData->type : mime::supertype(fData->type);
	std::vector<std::string> sub, all;
	for (const std::string& each : Files::names("application")) {
		BMessage types;
		if (BMimeType(each.c_str()).GetSupportedTypes(&types) != B_OK) {
			continue;
		}
		bool exact = false, wide = false;
		const char* text = nullptr;
		for (int32 i = 0; types.FindString("types", i, &text) == B_OK; i++) {
			const BMimeType opens(text);
			exact = exact || (!IsSupertypeOnly() && opens == *this);
			wide = wide || opens.fData->type == super;
		}
		if (exact || wide) {
			(exact ? sub : all).push_back(each);
		}
	}
	signatures->MakeEmpty();
	(void)signatures->AddInt32("be:sub", int32(sub.size()));
	(void)signatures->AddInt32("be:super", int32(all.size()));
	for (const std::vector<std::string>& list : {sub, all}) {
		for (const std::string& each : list) {
			(void)signatures->AddString("applications", each.c_str());
		}
	}
	return B_OK;
}
status_t BMimeType::GetAppHint(entry_ref* ref) const
{
	return IsValid() ? be_roster->FindApp(fData->type.c_str(), ref) : status_t{B_BAD_VALUE};
}

// ---- Changes ------------------------------------------------------------------------------------

status_t BMimeType::Install()
{
	return of_type(*fData, kMimeInstall);
}
status_t BMimeType::Delete()
{
	return of_type(*fData, kMimeDelete);
}
status_t BMimeType::SetPreferredApp(const char* signature, app_verb)
{
	return set(*fData, "META:PREF_APP", signature);
}
status_t BMimeType::SetShortDescription(const char* description)
{
	return set(*fData, "META:S:DESC", description);
}
status_t BMimeType::SetLongDescription(const char* description)
{
	return set(*fData, "META:L:DESC", description);
}
status_t BMimeType::SetFileExtensions(const BMessage* extensions)
{
	return set(*fData, "META:EXTENS", extensions);
}
status_t BMimeType::SetAttrInfo(const BMessage* info)
{
	return set(*fData, "META:ATTR_INFO", info);
}
status_t BMimeType::SetSupportedTypes(const BMessage* types)
{
	return set(*fData, "META:FILE_TYPES", types);
}
status_t BMimeType::SetIcon(const uint8* data, size_t size)
{
	return set(*fData, "META:ICON", data, size);
}
status_t BMimeType::SetSnifferRule(const char* rule)
{
	if (rule == nullptr) {
		return set(*fData, "META:SNIFF_RULE", nullptr, 0);
	}
	const status_t s = CheckSnifferRule(rule, nullptr);
	return s == B_OK ? set(*fData, "META:SNIFF_RULE", rule, std::strlen(rule) + 1) : s;
}
status_t BMimeType::CheckSnifferRule(const char* rule, BString* error)
{
	if (rule == nullptr) {
		return B_BAD_VALUE;
	}
	kaos::sniff::Rule parsed;
	kaos::sniff::Error wrong;
	if (kaos::sniff::parse(rule, parsed, wrong)) {
		return B_OK;
	}
	if (error != nullptr) {
		error->SetTo(
		    (std::string(rule) + '\n' + std::string(wrong.place, ' ') + "^ " + wrong.text).c_str());
	}
	return B_BAD_MIME_SNIFFER_RULE;
}

// ---- All of them --------------------------------------------------------------------------------

status_t BMimeType::GetInstalledSupertypes(BMessage* supertypes)
{
	if (supertypes == nullptr) {
		return B_BAD_VALUE;
	}
	supertypes->MakeEmpty();
	for (const std::string& each : Files::names("")) {
		(void)supertypes->AddString("super_types", each.c_str());
	}
	return B_OK;
}
status_t BMimeType::GetInstalledTypes(BMessage* types)
{
	return GetInstalledTypes(nullptr, types);
}
status_t BMimeType::GetInstalledTypes(const char* supertype, BMessage* types)
{
	if (types == nullptr) {
		return B_BAD_VALUE;
	}
	std::set<std::string> supers;
	if (supertype == nullptr) {
		supers = Files::names("");
	} else if (const BMimeType super(supertype); super.IsSupertypeOnly()) {
		supers.insert(super.fData->type);
	} else {
		return B_BAD_VALUE;
	}
	types->MakeEmpty();
	for (const std::string& super : supers) {
		if (supertype == nullptr) {
			(void)types->AddString("types", super.c_str());
		}
		for (const std::string& each : Files::names(super)) {
			(void)types->AddString("types", each.c_str());
		}
	}
	return B_OK;
}

// ---- What a file is -----------------------------------------------------------------------------

status_t BMimeType::GuessMimeType(const entry_ref* file, BMimeType* type)
{
	if (file == nullptr || file->name == nullptr || type == nullptr) {
		return B_BAD_VALUE;
	}
	const BEntry entry(file);
	struct stat st{};
	status_t s = entry.InitCheck();
	s = s == B_OK ? entry.GetStat(&st) : s;
	if (s != B_OK) {
		return s;
	}
	if (S_ISDIR(st.st_mode)) {
		return type->SetTo("application/x-vnd.be-directory");
	}
	if (S_ISLNK(st.st_mode)) {
		return type->SetTo("application/x-vnd.be-symlink");
	}
	BFile open(file, B_READ_ONLY);
	std::byte start[kaos::sniff::kReach];
	const ssize_t got =
	    open.InitCheck() == B_OK ? open.ReadAt(0, start, sizeof start) : ssize_t(open.InitCheck());
	if (got < 0) {
		return status_t(got);
	}
	return type->SetTo(
	    mime::guess(*kinds(), file->name, std::span<const std::byte>(start, size_t(got))).c_str());
}
status_t BMimeType::GuessMimeType(const void* bytes, int32 size, BMimeType* type)
{
	if (bytes == nullptr || size < 0 || type == nullptr) {
		return B_BAD_VALUE;
	}
	const std::span start(static_cast<const std::byte*>(bytes),
	                      std::min(size_t(size), kaos::sniff::kReach));
	return type->SetTo(mime::guess(*kinds(), "", start).c_str());
}
status_t BMimeType::GuessMimeType(const char* name, BMimeType* type)
{
	return name == nullptr || type == nullptr
	           ? status_t{B_BAD_VALUE}
			   : type->SetTo(mime::guess(*kinds(), name, {}).c_str());
}

status_t BMimeType::StartWatching(const BMessenger& target)
{
	BMessage m(kMimeStartWatching);
	const status_t s = m.AddMessenger("target", target);
	return s == B_OK ? registrar_link().watch(m) : s;
}
status_t BMimeType::StopWatching(const BMessenger& target)
{
	BMessage m(kMimeStopWatching);
	const status_t s = m.AddMessenger("target", target);
	return s == B_OK ? registrar_link().unwatch(m, kMimeStartWatching) : s;
}

// ---- <Mime.h> -----------------------------------------------------------------------------------

namespace {

int32 update_later(void* message)
{
	const std::unique_ptr<BMessage> m(static_cast<BMessage*>(message));
	BMessage reply;
	(void)registrar_link().ask(*m, reply, Link::Mode::once);
	return 0;
}

} // namespace

int update_mime_info(const char* path, int recursive, int synchronous, int force)
{
	if (path == nullptr) {
		return B_BAD_VALUE;
	}
	const BEntry entry(path);
	entry_ref ref;
	status_t s = entry.InitCheck();
	s = s == B_OK ? entry.GetRef(&ref) : s;
	if (s != B_OK) {
		return s;
	}
	auto m = std::make_unique<BMessage>(kMimeUpdate);
	(void)m->AddRef("ref", &ref);
	(void)m->AddBool("recursive", recursive != 0);
	(void)m->AddInt32("force", force);
	BMessage reply;
	if (synchronous != 0) {
		return registrar_link().ask(*m, reply, Link::Mode::once);
	}
	const thread_id t = spawn_thread(update_later, "mime update", B_LOW_PRIORITY, m.get());
	s = t < 0 ? status_t(t) : resume_thread(t);
	if (s == B_OK) {
		[[maybe_unused]] const BMessage* const the_threads = m.release();
	}
	return s;
}
