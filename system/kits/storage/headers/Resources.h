/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BResources (HLD-06 §5.2, LLD-03.5 §3.5): what a program has beside its code, by a type and an id
 * or a name. It is in an executable or library, which only the build writes, or in a file of its
 * own (application/x-be-resource), which anybody may write.
 */
#ifndef _RESOURCES_H
#define _RESOURCES_H

#include <Entry.h>
#include <File.h>

namespace BPrivate {
struct ResourcesData;
}

class B_PUBLIC BResources
{
  public:
	BResources();
	explicit BResources(const BFile* file, bool clobber = false);
	explicit BResources(const char* path, bool clobber = false);
	explicit BResources(const entry_ref* ref, bool clobber = false);
	virtual ~BResources();
	BResources(const BResources&) = delete;
	BResources& operator=(const BResources&) = delete;

	/* `clobber`: forget what is in the file, whatever it is. B_BAD_TYPE: it has no resources and is
	   no place for some. */
	status_t SetTo(const BFile* file, bool clobber = false);
	status_t SetTo(const char* path, bool clobber = false);
	status_t SetTo(const entry_ref* ref, bool clobber = false);
	void Unset();
	status_t InitCheck() const;
	const BFile& File() const;

	/* Valid until the resource is removed or replaced, or this is set to another file. */
	const void* LoadResource(type_code type, int32 id, size_t* size);
	const void* LoadResource(type_code type, const char* name, size_t* size);
	status_t PreloadResourceType(type_code type = 0); /* they always are */

	bool HasResource(type_code type, int32 id);
	bool HasResource(type_code type, const char* name);
	bool GetResourceInfo(int32 index, type_code* type, int32* id, const char** name, size_t* size);
	bool GetResourceInfo(type_code type, int32 index, int32* id, const char** name, size_t* size);
	bool GetResourceInfo(type_code type, int32 id, const char** name, size_t* size);
	bool GetResourceInfo(type_code type, const char* name, int32* id, size_t* size);
	bool GetResourceInfo(const void* resource, type_code* type, int32* id, size_t* size,
	                     const char** name);

	/* In memory, until Sync(). One with the same type and id is replaced. */
	status_t AddResource(type_code type, int32 id, const void* data, size_t size,
	                     const char* name = nullptr);
	status_t RemoveResource(const void* resource);
	status_t RemoveResource(type_code type, int32 id);
	status_t MergeFrom(BFile* file);

	/* B_NOT_ALLOWED: the file is a program, or is open for reading only. */
	status_t Sync();
	/* A file of its own with all of them; this is set to it then. */
	status_t WriteTo(BFile* file);

  private:
	BPrivate::ResourcesData* fData;
};

#endif /* _RESOURCES_H */
