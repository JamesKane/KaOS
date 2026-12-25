// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLVM libc's File over a descriptor (LLD-10.1 §4.2).
#ifndef KAOS_LAYER_FILE_H
#define KAOS_LAYER_FILE_H

#include "hdr/types/off_t.h"
#include "src/__support/File/file.h"
#include "src/__support/error_or.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

class DescriptorFile : public File
{
  public:
	static constexpr size_t kBufferSize = 16 * 1024;

	constexpr DescriptorFile(int fd, uint8_t* buffer, size_t size, int buffering, bool owned,
	                         ModeFlags mode)
	    : File(&write_to, &read_from, &seek_to, &close_file, buffer, size, buffering, owned, mode),
	      fDescriptor(fd)
	{
	}

	// Makes a FILE with a buffer of its own and puts it in the list of open files. The descriptor
	// stays the caller's if this fails.
	static ErrorOr<File*> make(int fd, ModeFlags mode);

	int descriptor() const { return fDescriptor; }

	// Another file, or null for another mode, in the same object and at the same descriptor. An
	// errno value, or 0; after an error it is as it was.
	int reopen(const char* path, const char* mode);

  private:
	static FileIOResult write_to(File* file, const void* data, size_t size);
	static FileIOResult read_from(File* file, void* data, size_t size);
	static ErrorOr<off_t> seek_to(File* file, off_t offset, int whence);
	static int close_file(File* file);

	int fDescriptor;
};

ErrorOr<File*> open_descriptor(int fd, const char* mode);

} // namespace LIBC_NAMESPACE_DECL

#endif // KAOS_LAYER_FILE_H
