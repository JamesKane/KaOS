/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
#ifndef _FILE_H
#define _FILE_H

#include <DataIO.h>
#include <Node.h>
#include <StorageDefs.h>

class B_PUBLIC BFile : public BNode, public BPositionIO
{
  public:
	BFile();
	BFile(const entry_ref* ref, uint32 open_mode);
	BFile(const BEntry* entry, uint32 open_mode);
	BFile(const char* path, uint32 open_mode);
	BFile(const BDirectory* dir, const char* path, uint32 open_mode);
	BFile(const BFile& file);
	~BFile() override;

	status_t SetTo(const entry_ref* ref, uint32 open_mode);
	status_t SetTo(const BEntry* entry, uint32 open_mode);
	status_t SetTo(const char* path, uint32 open_mode);
	status_t SetTo(const BDirectory* dir, const char* path, uint32 open_mode);

	bool IsReadable() const;
	bool IsWritable() const;

	ssize_t Read(void* buffer, size_t size) override;
	ssize_t ReadAt(off_t position, void* buffer, size_t size) override;
	ssize_t Write(const void* buffer, size_t size) override;
	ssize_t WriteAt(off_t position, const void* buffer, size_t size) override;
	off_t Seek(off_t position, uint32 seek_mode) override;
	off_t Position() const override;
	status_t SetSize(off_t size) override;
	status_t GetSize(off_t* size) const override;

	BFile& operator=(const BFile& file);

  private:
	uint32 rights_wanted() const override;
	status_t opened() override;
	status_t open_from(uint32 volume, uint32 from, const char* path, uint32 open_mode);
};

#endif /* _FILE_H */
