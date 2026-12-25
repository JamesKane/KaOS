// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BResources, in memory while it is used. The section is LLD-03.5 §3.5's, in an ELF file or alone.
#include <Resources.h>
#include <algorithm>
#include <cstring>
#include <kaos/elf/elf.hpp>
#include <kaos/policy/resources.hpp>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <vector>

namespace BPrivate {

struct ResourcesData {
	struct Item {
		type_code type = 0;
		int32 id = 0;
		std::string name;
		std::unique_ptr<uint64[]> data; // aligned as in the file
		size_t size = 0;
	};
	BFile file;
	status_t status = B_NO_INIT;
	bool changed = false, program = false;
	std::vector<Item> items; // by type and id

	auto place(type_code type, int32 id)
	{
		return std::ranges::lower_bound(items, std::pair(type, id), {},
		                                [](const Item& i) { return std::pair(i.type, i.id); });
	}
	Item* find(type_code type, int32 id)
	{
		const auto at = place(type, id);
		return at != items.end() && at->type == type && at->id == id ? &*at : nullptr;
	}
	Item* find(type_code type, const char* name)
	{
		const auto at = std::ranges::find_if(items, [&](const Item& i) {
			return i.type == type && name != nullptr && i.name == name;
		});
		return at == items.end() ? nullptr : &*at;
	}
};

} // namespace BPrivate

using BPrivate::ResourcesData;
using Item = ResourcesData::Item;

namespace {

namespace elf = kaos::elf;
namespace form = kaos::resources;

constexpr uint64 kSectionMax = uint64{256} << 20;

status_t read_part(const BFile& file, uint64 offset, std::span<std::byte> into)
{
	const ssize_t got = const_cast<BFile&>(file).ReadAt(off_t(offset), into.data(), into.size());
	return got < 0 ? status_t(got) : size_t(got) == into.size() ? B_OK : B_IO_ERROR;
}

// Where the section is. B_BAD_TYPE: this is neither a program nor a file of resources.
status_t find_section(const BFile& file, uint64 size, elf::Part& out, bool& program)
{
	std::vector<std::byte> head(std::min<uint64>(size, 64)), table, names;
	if (const status_t s = read_part(file, 0, head); s != B_OK) {
		return s;
	}
	uint32 magic = 0;
	std::memcpy(&magic, head.data(), std::min(sizeof magic, head.size()));
	program = false;
	if (magic == form::kMagic) {
		out = {.offset = 0, .size = size};
		return B_OK;
	}
	elf::Part where;
	if (elf::section_table(head, size, where) != elf::Error::Ok) {
		return B_BAD_TYPE;
	}
	program = true;
	if (where.size == 0) {
		return B_OK;
	}
	table.resize(where.size); // bounded, as the names are
	status_t s = read_part(file, where.offset, table);
	if (s == B_OK && elf::section_names(head, table, size, where) != elf::Error::Ok) {
		s = B_BAD_TYPE;
	}
	if (s == B_OK) {
		names.resize(where.size);
		s = read_part(file, where.offset, names);
	}
	return s != B_OK ? s
	       : elf::find_section(table, names, ".kaos.rsrc", size, out) == elf::Error::Ok
	           ? B_OK
			   : B_BAD_TYPE;
}

status_t put(ResourcesData& to, type_code type, int32 id, const void* data, size_t size,
             std::string_view name)
{
	Item item{.type = type, .id = id, .name = std::string(name), .data = nullptr, .size = size};
	item.data = std::make_unique<uint64[]>(size / 8 + 1);
	if (size != 0) {
		std::memcpy(item.data.get(), data, size);
	}
	if (Item* const old = to.find(type, id); old != nullptr) {
		*old = std::move(item);
	} else if (to.items.size() >= form::kCountMax) {
		return B_NO_MEMORY;
	} else {
		to.items.insert(to.place(type, id), std::move(item));
	}
	return B_OK;
}

// All of them, into `to`.
status_t load(const BFile& file, ResourcesData& to, bool& program)
{
	off_t size = 0;
	if (const status_t s = file.GetSize(&size); s != B_OK) {
		return s;
	}
	program = false;
	if (size == 0) {
		return B_OK;
	}
	elf::Part part;
	if (const status_t s = find_section(file, uint64(size), part, program); s != B_OK) {
		return s;
	}
	if (part.size == 0) {
		return B_OK;
	}
	if (part.size > kSectionMax) {
		return B_NO_MEMORY;
	}
	std::vector<std::byte> bytes(part.size);
	if (const status_t s = read_part(file, part.offset, bytes); s != B_OK) {
		return s;
	}
	form::Section section;
	if (!section.open(bytes.data(), bytes.size())) {
		return B_BAD_DATA;
	}
	for (uint32 i = 0; i < section.count(); i++) {
		const form::Item r = section.at(i);
		if (const status_t s = put(to, r.type, r.id, r.data, r.size, r.name); s != B_OK) {
			return s;
		}
	}
	return B_OK;
}

std::string flat(const std::vector<Item>& items)
{
	const auto whole = [](size_t n) { return (n + 7) & ~size_t{7}; };
	form::Header h{.magic = form::kMagic,
	               .version = form::kVersion,
	               .count = uint32(items.size()),
	               .total = 0};
	size_t names = sizeof h + items.size() * sizeof(form::Entry), data = names;
	for (const Item& i : items) {
		data += i.name.size() + 1;
	}
	data = whole(data);
	size_t total = data;
	for (const Item& i : items) {
		total += whole(i.size);
	}
	std::string out(total <= kSectionMax ? total : 0, '\0');
	if (out.empty()) {
		return out;
	}
	h.total = uint32(total);
	std::memcpy(out.data(), &h, sizeof h);
	size_t entry = sizeof h;
	for (const Item& i : items) {
		const form::Entry e{.type = i.type,
		                    .id = i.id,
		                    .name = uint32(names),
		                    .name_length = uint32(i.name.size()),
		                    .data = uint32(data),
		                    .size = uint32(i.size),
		                    .reserved = 0};
		std::memcpy(out.data() + entry, &e, sizeof e);
		std::memcpy(out.data() + names, i.name.data(), i.name.size());
		std::memcpy(out.data() + data, i.data.get(), i.size);
		entry += sizeof e;
		names += i.name.size() + 1;
		data += whole(i.size);
	}
	return out;
}

template <class T> void give(T* to, T value)
{
	if (to != nullptr) {
		*to = value;
	}
}
bool tell(const Item* item, type_code* type, int32* id, const char** name, size_t* size)
{
	if (item == nullptr) {
		return false;
	}
	give(type, item->type);
	give(id, item->id);
	give(name, item->name.empty() ? nullptr : item->name.c_str());
	give(size, item->size);
	return true;
}
const void* loaded(const Item* item, size_t* size)
{
	give(size, item == nullptr ? size_t{0} : item->size);
	return item == nullptr ? nullptr : item->data.get();
}

} // namespace

BResources::BResources() : fData(new ResourcesData)
{
}
BResources::BResources(const BFile* file, bool clobber) : BResources()
{
	(void)SetTo(file, clobber);
}
BResources::BResources(const char* path, bool clobber) : BResources()
{
	(void)SetTo(path, clobber);
}
BResources::BResources(const entry_ref* ref, bool clobber) : BResources()
{
	(void)SetTo(ref, clobber);
}
BResources::~BResources()
{
	try {
		Unset();
	} catch (...) { // who needs to know calls Sync()
		fData->changed = false;
	}
	delete fData;
}

void BResources::Unset()
{
	if (fData->status == B_OK && fData->changed) {
		(void)Sync();
	}
	*fData = ResourcesData{};
}
status_t BResources::InitCheck() const
{
	return fData->status;
}
const BFile& BResources::File() const
{
	return fData->file;
}

status_t BResources::SetTo(const BFile* file, bool clobber)
{
	Unset();
	ResourcesData& d = *fData;
	if (file == nullptr) {
		return B_OK; // as in BeOS: nothing, and that is no mistake
	}
	d.file = *file;
	d.status = d.file.InitCheck();
	if (d.status == B_OK && clobber) {
		d.changed = true;
	} else if (d.status == B_OK) {
		try {
			d.status = load(d.file, d, d.program);
		} catch (const std::bad_alloc&) {
			d.status = B_NO_MEMORY;
		}
	}
	if (d.status != B_OK) {
		d.items.clear();
	}
	return d.status;
}
status_t BResources::SetTo(const char* path, bool clobber)
{
	BFile file(path, B_READ_WRITE);
	if (file.InitCheck() != B_OK && !clobber) {
		(void)file.SetTo(path, B_READ_ONLY);
	}
	return SetTo(&file, clobber);
}
status_t BResources::SetTo(const entry_ref* ref, bool clobber)
{
	BFile file(ref, B_READ_WRITE);
	if (file.InitCheck() != B_OK && !clobber) {
		(void)file.SetTo(ref, B_READ_ONLY);
	}
	return SetTo(&file, clobber);
}

const void* BResources::LoadResource(type_code type, int32 id, size_t* size)
{
	return loaded(fData->find(type, id), size);
}
const void* BResources::LoadResource(type_code type, const char* name, size_t* size)
{
	return loaded(fData->find(type, name), size);
}
status_t BResources::PreloadResourceType(type_code)
{
	return InitCheck();
}

bool BResources::HasResource(type_code type, int32 id)
{
	return fData->find(type, id) != nullptr;
}
bool BResources::HasResource(type_code type, const char* name)
{
	return fData->find(type, name) != nullptr;
}
bool BResources::GetResourceInfo(int32 index, type_code* type, int32* id, const char** name,
                                 size_t* size)
{
	const bool there = index >= 0 && size_t(index) < fData->items.size();
	return tell(there ? &fData->items[size_t(index)] : nullptr, type, id, name, size);
}
bool BResources::GetResourceInfo(type_code type, int32 index, int32* id, const char** name,
                                 size_t* size)
{
	const auto first = fData->place(type, INT32_MIN);
	const bool there =
	    index >= 0 && index < fData->items.end() - first && (first + index)->type == type;
	return tell(there ? &*(first + index) : nullptr, nullptr, id, name, size);
}
bool BResources::GetResourceInfo(type_code type, int32 id, const char** name, size_t* size)
{
	return tell(fData->find(type, id), nullptr, nullptr, name, size);
}
bool BResources::GetResourceInfo(type_code type, const char* name, int32* id, size_t* size)
{
	return tell(fData->find(type, name), nullptr, id, nullptr, size);
}
bool BResources::GetResourceInfo(const void* resource, type_code* type, int32* id, size_t* size,
                                 const char** name)
{
	const auto at =
	    std::ranges::find_if(fData->items, [&](const Item& i) { return i.data.get() == resource; });
	return tell(at == fData->items.end() ? nullptr : &*at, type, id, name, size);
}

status_t BResources::AddResource(type_code type, int32 id, const void* data, size_t size,
                                 const char* name)
{
	if (data == nullptr && size != 0) {
		return B_BAD_VALUE;
	}
	if (size > kSectionMax) {
		return B_NO_MEMORY;
	}
	const status_t s = put(*fData, type, id, data, size, name == nullptr ? "" : name);
	fData->changed = fData->changed || s == B_OK;
	return s;
}
status_t BResources::RemoveResource(const void* resource)
{
	if (resource == nullptr ||
	    std::erase_if(fData->items, [&](const Item& i) { return i.data.get() == resource; }) == 0) {
		return B_BAD_VALUE;
	}
	fData->changed = true;
	return B_OK;
}
status_t BResources::RemoveResource(type_code type, int32 id)
{
	const Item* const item = fData->find(type, id);
	return item == nullptr ? status_t{B_BAD_VALUE} : RemoveResource(item->data.get());
}
status_t BResources::MergeFrom(BFile* file)
{
	if (file == nullptr) {
		return B_BAD_VALUE;
	}
	ResourcesData theirs;
	bool program = false;
	status_t s = load(*file, theirs, program);
	for (size_t i = 0; s == B_OK && i < theirs.items.size(); i++) {
		const Item& each = theirs.items[i];
		s = put(*fData, each.type, each.id, each.data.get(), each.size, each.name);
		fData->changed = true;
	}
	return s;
}

status_t BResources::Sync()
{
	ResourcesData& d = *fData;
	if (d.status != B_OK || !d.changed) {
		return d.status;
	}
	if (d.program || !d.file.IsWritable()) {
		return B_NOT_ALLOWED;
	}
	const std::string bytes = flat(d.items);
	if (bytes.empty()) {
		return B_NO_MEMORY;
	}
	const ssize_t put = d.file.WriteAt(0, bytes.data(), bytes.size());
	if (put != ssize_t(bytes.size())) {
		return put < 0 ? status_t(put) : B_IO_ERROR;
	}
	const status_t s = d.file.SetSize(off_t(bytes.size()));
	d.changed = s != B_OK;
	return s;
}
status_t BResources::WriteTo(BFile* file)
{
	if (file == nullptr) {
		return B_BAD_VALUE;
	}
	off_t size = 0;
	elf::Part part;
	bool program = false;
	if (const status_t s = file->GetSize(&size); s != B_OK) {
		return s;
	}
	if (size != 0 && find_section(*file, uint64(size), part, program) == B_OK && program) {
		return B_NOT_ALLOWED;
	}
	fData->file = *file;
	fData->status = fData->file.InitCheck();
	fData->program = false;
	fData->changed = true;
	return Sync();
}
