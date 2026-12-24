/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * What a node's attributes say of its kind (HLD-06 §5.2): BEOS:TYPE and BEOS:PREF_APP. Icons
 * come with BBitmap, and the hint of an application with the registrar.
 */
#ifndef _NODE_INFO_H
#define _NODE_INFO_H

#include <StorageDefs.h>

class BNode;

enum app_verb { B_OPEN };

class B_PUBLIC BNodeInfo
{
  public:
	BNodeInfo();
	explicit BNodeInfo(BNode* node);
	~BNodeInfo(); // NOLINT(performance-trivially-destructible): out of line, LLD-11.1 §4.2
	BNodeInfo(const BNodeInfo&) = delete;
	BNodeInfo& operator=(const BNodeInfo&) = delete;

	/* The node is the caller's, and is to live as long as this is used. */
	status_t SetTo(BNode* node);
	status_t InitCheck() const;

	/* `type` has B_MIME_TYPE_LENGTH bytes. B_ENTRY_NOT_FOUND: it has none. B_BAD_VALUE: what is
	   there is no type. */
	status_t GetType(char* type) const;
	/* A null pointer takes the type away. */
	status_t SetType(const char* type);
	status_t GetPreferredApp(char* signature, app_verb verb = B_OPEN) const;
	status_t SetPreferredApp(const char* signature, app_verb verb = B_OPEN);

  private:
	BNode* fNode;
};

#endif /* _NODE_INFO_H */
