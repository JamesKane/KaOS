/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BAppFileInfo (HLD-06 §5.2): what a program's file says of the program. Its resources, which the
 * build made, come before its attributes, which who may write the file may change: so this shows
 * what the registrar goes by.
 */
#ifndef _APP_FILE_INFO_H
#define _APP_FILE_INFO_H

#include <NodeInfo.h>

class BFile;
class BMessage;
namespace BPrivate {
struct AppFileData;
}

struct B_ABI_PLAIN version_info {
	uint32 major;
	uint32 middle;
	uint32 minor;
	uint32 variety;
	uint32 internal;
	char short_info[64];
	char long_info[256];
};

enum info_variety {
	B_DEVELOPMENT_VERSION = 0,
	B_ALPHA_VERSION,
	B_BETA_VERSION,
	B_GAMMA_VERSION,
	B_GOLDEN_MASTER_VERSION,
	B_FINAL_VERSION
};
enum info_location { B_USE_ATTRIBUTES = 0x1, B_USE_RESOURCES = 0x2, B_USE_BOTH_LOCATIONS = 0x3 };
enum version_kind { B_APP_VERSION_KIND, B_SYSTEM_VERSION_KIND };

class B_PUBLIC BAppFileInfo : public BNodeInfo
{
  public:
	BAppFileInfo();
	explicit BAppFileInfo(BFile* file);
	~BAppFileInfo() override;

	/* The file is the caller's, and is to live as long as this is used. */
	status_t SetTo(BFile* file);

	/* B_ENTRY_NOT_FOUND: it does not say. A signature takes B_MIME_TYPE_LENGTH bytes. */
	status_t GetSignature(char* signature) const;
	status_t GetAppFlags(uint32* flags) const; /* B_SINGLE_LAUNCH... */
	status_t GetSupportedTypes(BMessage* types) const;
	bool IsSupportedType(const char* type) const; /* or its supertype */
	bool Supports(BMimeType* type) const;         /* itself */
	status_t GetVersionInfo(version_info* info, version_kind kind) const;
	status_t GetIcon(uint8** data, size_t* size) const; /* HVIF; delete[] it */

	/* Null takes it away. B_NOT_ALLOWED: the program's own resources say it. */
	status_t SetSignature(const char* signature);
	status_t SetAppFlags(uint32 flags);
	status_t RemoveAppFlags();
	/* `update_mime_db`: the database's entry of the signature gets them too. */
	status_t SetSupportedTypes(const BMessage* types, bool update_mime_db = true);
	status_t SetVersionInfo(const version_info* info, version_kind kind);
	status_t SetIcon(const uint8* data, size_t size, bool update_mime_db = true);

	void SetInfoLocation(info_location location);
	bool IsUsingAttributes() const;
	bool IsUsingResources() const;

  private:
	BPrivate::AppFileData* fData;
};

#endif /* _APP_FILE_INFO_H */
