/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
#ifndef _DATA_IO_H
#define _DATA_IO_H

#include <SupportDefs.h>

namespace BPrivate {
struct MallocIOData;
struct MemoryIOData;
} // namespace BPrivate

class B_PUBLIC BDataIO
{
  public:
	BDataIO();
	virtual ~BDataIO();
	BDataIO(const BDataIO&) = delete;
	BDataIO& operator=(const BDataIO&) = delete;

	/* How many bytes it was, or a status_t. */
	virtual ssize_t Read(void* buffer, size_t size);
	virtual ssize_t Write(const void* buffer, size_t size);
	virtual status_t Flush();

	/* All of them, or B_PARTIAL_READ, B_PARTIAL_WRITE or the error; *done says how many. */
	status_t ReadExactly(void* buffer, size_t size, size_t* done = nullptr);
	status_t WriteExactly(const void* buffer, size_t size, size_t* done = nullptr);
};

class B_PUBLIC BPositionIO : public BDataIO
{
  public:
	BPositionIO();
	~BPositionIO() override;

	/* At the position, which moves on. */
	ssize_t Read(void* buffer, size_t size) override;
	ssize_t Write(const void* buffer, size_t size) override;

	virtual ssize_t ReadAt(off_t position, void* buffer, size_t size) = 0;
	virtual ssize_t WriteAt(off_t position, const void* buffer, size_t size) = 0;
	status_t ReadAtExactly(off_t position, void* buffer, size_t size, size_t* done = nullptr);
	status_t WriteAtExactly(off_t position, const void* buffer, size_t size,
	                        size_t* done = nullptr);

	virtual off_t Seek(off_t position, uint32 seek_mode) = 0;
	virtual off_t Position() const = 0;
	virtual status_t SetSize(off_t size);
	virtual status_t GetSize(off_t* size) const;
};

/* Memory of the caller's, of which no more is used than he says. */
class B_PUBLIC BMemoryIO : public BPositionIO
{
  public:
	BMemoryIO(void* data, size_t length);
	BMemoryIO(const void* data, size_t length); /* to read only */
	~BMemoryIO() override;

	ssize_t ReadAt(off_t position, void* buffer, size_t size) override;
	ssize_t WriteAt(off_t position, const void* buffer, size_t size) override;
	off_t Seek(off_t position, uint32 seek_mode) override;
	off_t Position() const override;
	status_t SetSize(off_t size) override;

  private:
	BPrivate::MemoryIOData* fData;
};

/* Memory of its own, which grows. */
class B_PUBLIC BMallocIO : public BPositionIO
{
  public:
	BMallocIO();
	~BMallocIO() override;

	ssize_t ReadAt(off_t position, void* buffer, size_t size) override;
	ssize_t WriteAt(off_t position, const void* buffer, size_t size) override;
	off_t Seek(off_t position, uint32 seek_mode) override;
	off_t Position() const override;
	status_t SetSize(off_t size) override;

	void SetBlockSize(size_t block_size);
	const void* Buffer() const;
	size_t BufferLength() const;

  private:
	BPrivate::MallocIOData* fData;
};

#endif /* _DATA_IO_H */
