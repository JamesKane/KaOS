/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * node_ref: a node of a volume. BNode: a node that is open, with its attributes.
 */
#ifndef _NODE_H
#define _NODE_H

#include <Statable.h>
#include <fs_attr.h>

namespace BPrivate {
class Cap;
}
class BDirectory;
class BEntry;
class BString;
struct entry_ref;
namespace BPrivate {
struct NodeData;
}

struct B_PUBLIC B_ABI_PLAIN node_ref {
	constexpr node_ref() = default;
	node_ref(dev_t device, ino_t node);
	node_ref(const node_ref& other);
	~node_ref();
	node_ref& operator=(const node_ref& other);

	bool operator==(const node_ref& other) const
	{
		return device == other.device && node == other.node;
	}
	bool operator<(const node_ref& other) const
	{
		return device < other.device || (device == other.device && node < other.node);
	}

	dev_t device = -1;
	ino_t node = -1;
	/* What opens it (LLD-06.2). Null: the numbers grant nothing. */
	BPrivate::Cap* cap = nullptr;
};

class B_PUBLIC BNode : public BStatable
{
  public:
	BNode();
	explicit BNode(const entry_ref* ref);
	explicit BNode(const BEntry* entry);
	explicit BNode(const char* path);
	BNode(const BDirectory* dir, const char* path);
	/* A node_ref with what opens it. */
	explicit BNode(const node_ref* ref);
	BNode(const BNode& node);
	~BNode() override;

	status_t InitCheck() const;
	status_t GetStat(struct stat* st) const override;

	status_t SetTo(const entry_ref* ref);
	status_t SetTo(const BEntry* entry);
	status_t SetTo(const char* path);
	status_t SetTo(const BDirectory* dir, const char* path);
	status_t SetTo(const node_ref* ref);
	void Unset();

	/* The server's lock on the node: B_BUSY if another has it. */
	status_t Lock();
	status_t Unlock();
	status_t Sync();

	ssize_t WriteAttr(const char* name, type_code type, off_t offset, const void* buffer,
	                  size_t length);
	ssize_t ReadAttr(const char* name, type_code type, off_t offset, void* buffer,
	                 size_t length) const;
	status_t RemoveAttr(const char* name);
	status_t RenameAttr(const char* old_name, const char* new_name);
	status_t GetAttrInfo(const char* name, struct attr_info* info) const;
	/* B_FILE_NAME_LENGTH bytes; B_ENTRY_NOT_FOUND at the end. */
	status_t GetNextAttrName(char* buffer);
	status_t RewindAttrs();
	status_t WriteAttrString(const char* name, const BString* data);
	status_t ReadAttrString(const char* name, BString* result) const;

	BNode& operator=(const BNode& node);
	bool operator==(const BNode& node) const;
	bool operator!=(const BNode& node) const;

  private:
	friend class BDirectory;
	friend class BEntry;
	friend class BFile;
	friend class BSymLink;
	friend class BQuery;
	friend class BVolume;

	status_t node_of(uint32* volume, uint32* fid, bool* close) const override;
	/* The kind that a subclass is, and the rights that it opens with. */
	virtual status_t opened();
	virtual uint32 rights_wanted() const;
	virtual uint32 walk_flags() const; /* of the walk that opens it */
	status_t set_to(uint32 volume, uint32 fid, status_t status);

	BPrivate::NodeData* fData; /* a subclass's too */
};

#endif /* _NODE_H */
