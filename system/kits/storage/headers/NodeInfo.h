/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * What a node's attributes say of its kind (HLD-06 §5.2): BEOS:TYPE, BEOS:PREF_APP and BEOS:PPATH.
 * Icons come with BBitmap.
 */
#ifndef _NODE_INFO_H
#define _NODE_INFO_H

#include <MimeType.h>
#include <StorageDefs.h>

class BNode;

class B_PUBLIC BNodeInfo
{
  public:
	BNodeInfo();
	explicit BNodeInfo(BNode* node);
	virtual ~BNodeInfo();
	BNodeInfo(const BNodeInfo&) = delete;
	BNodeInfo& operator=(const BNodeInfo&) = delete;

	/* The node is the caller's, and is to live as long as this is used. */
	status_t SetTo(BNode* node);
	status_t InitCheck() const;

	/* `type` has B_MIME_TYPE_LENGTH bytes. B_ENTRY_NOT_FOUND: it has none. B_BAD_VALUE: what is
	   there is no type. */
	virtual status_t GetType(char* type) const;
	/* A null pointer takes the type away. */
	virtual status_t SetType(const char* type);
	status_t GetPreferredApp(char* signature, app_verb verb = B_OPEN) const;
	status_t SetPreferredApp(const char* signature, app_verb verb = B_OPEN);
	/* The program that is to open this node, by its place. */
	status_t GetAppHint(entry_ref* app) const;
	status_t SetAppHint(const entry_ref* app); /* null: none */

  private:
	BNode* fNode;
};

#endif /* _NODE_INFO_H */
