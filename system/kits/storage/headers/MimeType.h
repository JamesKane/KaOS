/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BMimeType (HLD-03 §4.5.3, LLD-03.4 §3.4): a type of files, and what the system knows of it. What
 * one asks is read from the database's files; what one sets goes to the registrar. A program sets
 * it for the types that it opens, and B_OK does not say that its word counts: the user's and the
 * system's are above it. Icons as bitmaps come with BBitmap.
 */
#ifndef _MIME_TYPE_H
#define _MIME_TYPE_H

#include <Messenger.h>
#include <StorageDefs.h>

struct entry_ref;
class BMessage;
class BString;
namespace BPrivate {
struct MimeTypeData;
}

enum app_verb { B_OPEN };

B_PUBLIC extern const char* const B_APP_MIME_TYPE;     /* this system's executables */
B_PUBLIC extern const char* const B_ELF_APP_MIME_TYPE; /* the same */
B_PUBLIC extern const char* const B_RESOURCE_MIME_TYPE;
B_PUBLIC extern const char* const B_FILE_MIME_TYPE; /* what is not known */

/* What a watcher gets: "be:type", and "be:which" with the bits below. */
enum { B_META_MIME_CHANGED = 'MMCH' };
enum {
	B_ICON_CHANGED = 0x1,
	B_PREFERRED_APP_CHANGED = 0x2,
	B_ATTR_INFO_CHANGED = 0x4,
	B_FILE_EXTENSIONS_CHANGED = 0x8,
	B_SHORT_DESCRIPTION_CHANGED = 0x10,
	B_LONG_DESCRIPTION_CHANGED = 0x20,
	B_ICON_FOR_TYPE_CHANGED = 0x40,
	B_APP_HINT_CHANGED = 0x80,
	B_MIME_TYPE_CREATED = 0x100,
	B_MIME_TYPE_DELETED = 0x200,
	B_SNIFFER_RULE_CHANGED = 0x400,
	B_SUPPORTED_TYPES_CHANGED = 0x800,
	B_EVERYTHING_CHANGED = -1
};

class B_PUBLIC BMimeType
{
  public:
	BMimeType();
	explicit BMimeType(const char* type);
	virtual ~BMimeType();
	BMimeType(const BMimeType&) = delete;
	BMimeType& operator=(const BMimeType&) = delete;

	status_t SetTo(const char* type);
	void Unset();
	status_t InitCheck() const;

	/* What the name alone says. */
	const char* Type() const; /* as it was written; null: none */
	bool IsValid() const;
	static bool IsValid(const char* type);
	bool IsSupertypeOnly() const;
	status_t GetSupertype(BMimeType* supertype) const;
	bool operator==(const BMimeType& type) const; /* the case of letters does not count */
	bool operator==(const char* type) const;
	bool Contains(const BMimeType* type) const;

	/* B_ENTRY_NOT_FOUND: nobody has said it. A string takes B_MIME_TYPE_LENGTH bytes. */
	bool IsInstalled() const;
	status_t GetPreferredApp(char* signature, app_verb verb = B_OPEN) const;
	status_t GetShortDescription(char* description) const;
	status_t GetLongDescription(char* description) const;
	status_t GetFileExtensions(BMessage* extensions) const; /* "extensions" */
	status_t GetAttrInfo(BMessage* info) const;
	status_t GetSnifferRule(BString* rule) const;
	status_t GetSupportedTypes(BMessage* types) const;  /* "types", that this program opens */
	status_t GetIcon(uint8** data, size_t* size) const; /* HVIF; delete[] it */
	/* "applications": first the "be:sub" that open this type, then the "be:super" that open its
	   supertype. */
	status_t GetSupportingApps(BMessage* signatures) const;
	status_t GetAppHint(entry_ref* ref) const; /* of a signature: the program, which it names */

	/* Null takes away what was set, and the system's shows no longer either. */
	status_t Install();
	status_t Delete();
	status_t SetPreferredApp(const char* signature, app_verb verb = B_OPEN);
	status_t SetShortDescription(const char* description);
	status_t SetLongDescription(const char* description);
	status_t SetFileExtensions(const BMessage* extensions);
	status_t SetAttrInfo(const BMessage* info);
	status_t SetSnifferRule(const char* rule);
	status_t SetSupportedTypes(const BMessage* types);
	status_t SetIcon(const uint8* data, size_t size);

	/* B_BAD_MIME_SNIFFER_RULE, with the place and the reason in `error`. */
	static status_t CheckSnifferRule(const char* rule, BString* error);

	static status_t GetInstalledSupertypes(BMessage* supertypes); /* "super_types" */
	static status_t GetInstalledTypes(BMessage* types);           /* "types" */
	static status_t GetInstalledTypes(const char* supertype, BMessage* types);

	/* What a file is: by its first bytes and its name, by the bytes alone, or the name alone. */
	static status_t GuessMimeType(const entry_ref* file, BMimeType* type);
	static status_t GuessMimeType(const void* bytes, int32 size, BMimeType* type);
	static status_t GuessMimeType(const char* name, BMimeType* type);

	static status_t StartWatching(const BMessenger& target);
	static status_t StopWatching(const BMessenger& target);

  private:
	BPrivate::MimeTypeData* fData;
};

#endif /* _MIME_TYPE_H */
