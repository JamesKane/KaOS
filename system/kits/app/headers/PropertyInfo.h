/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BPropertyInfo (LLD-04.5 §3.1): what a handler lets scripts do, as tables. The structures are a
 * form of source code, and stay as they are.
 */
#ifndef _PROPERTY_INFO_H
#define _PROPERTY_INFO_H

#include <Flattenable.h>
#include <SupportDefs.h>
#include <TypeConstants.h>

class BMessage;

struct B_ABI_PLAIN compound_type {
	struct B_ABI_PLAIN field_pair {
		const char* name = nullptr;
		type_code type = 0;
	};
	field_pair pairs[5] = {};
};

/* A table of them ends with one that has no name. A list ends with 0; an empty one means "any". */
struct B_ABI_PLAIN property_info {
	const char* name = nullptr;
	uint32 commands[10] = {}; /* for the property itself, not for what is on the way to another */
	uint32 specifiers[10] = {};
	const char* usage = nullptr;
	uint32 extra_data = 0;
	uint32 types[10] = {};
	compound_type ctypes[3] = {};
	uint32 _reserved[10] = {};
};

enum value_kind { B_COMMAND_KIND = 0, B_TYPE_CODE_KIND = 1 };

struct B_ABI_PLAIN value_info {
	const char* name = nullptr;
	uint32 value = 0;
	value_kind kind = B_COMMAND_KIND;
	const char* usage = nullptr;
	uint32 extra_data = 0;
	uint32 _reserved[10] = {};
};

namespace BPrivate {
struct PropertyInfoData;
}

class B_PUBLIC BPropertyInfo : public BFlattenable
{
  public:
	/* The tables are not copied. `free_on_delete`: the two are given to free(). */
	explicit BPropertyInfo(const property_info* properties = nullptr,
	                       const value_info* values = nullptr, bool free_on_delete = false);
	~BPropertyInfo() override;
	BPropertyInfo(const BPropertyInfo&) = delete;
	BPropertyInfo& operator=(const BPropertyInfo&) = delete;

	/*
	 * The number of the first property that fits, or B_ERROR. The four are what
	 * ResolveSpecifier() got. `data`: a uint32 for its extra_data.
	 */
	virtual int32 FindMatch(BMessage* message, int32 index, BMessage* specifier, int32 form,
	                        const char* property, void* data = nullptr) const;

	bool IsFixedSize() const override;
	type_code TypeCode() const override;
	ssize_t FlattenedSize() const override;
	status_t Flatten(void* buffer, ssize_t size) const override;
	status_t Unflatten(type_code code, const void* buffer, ssize_t size) override;

	const property_info* Properties() const;
	const value_info* Values() const;
	int32 CountProperties() const;
	int32 CountValues() const;
	void PrintToStream() const;

  protected:
	static bool FindCommand(uint32 what, int32 index, const property_info* property);
	static bool FindSpecifier(uint32 form, const property_info* property);

  private:
	BPrivate::PropertyInfoData* fData;
};

#endif /* _PROPERTY_INFO_H */
