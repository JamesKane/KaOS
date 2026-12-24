/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
#ifndef _SYM_LINK_H
#define _SYM_LINK_H

#include <Node.h>
#include <StorageDefs.h>

class BPath;

class B_PUBLIC BSymLink : public BNode
{
  public:
	BSymLink();
	explicit BSymLink(const entry_ref* ref);
	explicit BSymLink(const BEntry* entry);
	explicit BSymLink(const char* path);
	BSymLink(const BDirectory* dir, const char* path);
	BSymLink(const BSymLink& link);
	~BSymLink() override;

	/* The link's text, with a NUL if there is room; how long it is. */
	ssize_t ReadLink(char* buffer, size_t size);
	bool IsAbsolute();

	BSymLink& operator=(const BSymLink& link);

  private:
	status_t opened() override;
	uint32 walk_flags() const override;
};

#endif /* _SYM_LINK_H */
