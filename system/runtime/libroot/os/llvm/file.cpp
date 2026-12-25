// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors

#include "kaos_layer/file.h"

#include "hdr/errno_macros.h"
#include "hdr/fcntl_macros.h"
#include "hdr/stdio_macros.h"
#include "kaos_layer/system.h"
#include "src/__support/CPP/new.h"
#include "src/__support/alloc-checker.h"
#include "src/stdio/stderr.h"
#include "src/stdio/stdin.h"
#include "src/stdio/stdout.h"

namespace LIBC_NAMESPACE_DECL {

namespace {

constexpr bool has(File::ModeFlags mode, File::OpenMode bit)
{
	return (mode & static_cast<File::ModeFlags>(bit)) != 0;
}

int descriptor_of(File* file)
{
	return static_cast<DescriptorFile*>(file)->descriptor();
}

int open_flags(File::ModeFlags mode)
{
	int flags = O_RDONLY;
	if (has(mode, File::OpenMode::PLUS)) {
		flags = O_RDWR;
	} else if (!has(mode, File::OpenMode::READ)) {
		flags = O_WRONLY;
	}
	if (has(mode, File::OpenMode::WRITE)) {
		flags |= O_CREAT | O_TRUNC;
	} else if (has(mode, File::OpenMode::APPEND)) {
		flags |= O_CREAT | O_APPEND;
	}
	if ((mode & static_cast<File::ModeFlags>(File::CreateType::EXCLUSIVE)) != 0) {
		flags |= O_EXCL;
	}
	return flags;
}

// POSIX's `e`, which has no bit in the mode.
int open_flags(File::ModeFlags mode, const char* text)
{
	int flags = open_flags(mode);
	for (; *text != 0; text++) {
		flags |= *text == 'e' ? O_CLOEXEC : 0;
	}
	return flags;
}

} // namespace

FileIOResult DescriptorFile::write_to(File* file, const void* data, size_t size)
{
	const auto* bytes = static_cast<const uint8_t*>(data);
	size_t done = 0;
	while (done < size) {
		int64_t n = kaos_root_write(descriptor_of(file), bytes + done, size - done);
		if (n < 0) {
			return {done, static_cast<int>(n)};
		}
		if (n == 0) {
			break;
		}
		done += static_cast<size_t>(n);
	}
	return done;
}

FileIOResult DescriptorFile::read_from(File* file, void* data, size_t size)
{
	int64_t n = kaos_root_read(descriptor_of(file), data, size);
	if (n < 0) {
		return {0, static_cast<int>(n)};
	}
	return static_cast<size_t>(n);
}

ErrorOr<off_t> DescriptorFile::seek_to(File* file, off_t offset, int whence)
{
	int64_t at = kaos_root_seek(descriptor_of(file), offset, whence);
	if (at < 0) {
		return Error(static_cast<int>(at));
	}
	return at;
}

int DescriptorFile::close_file(File* file)
{
	File::remove_file(file);
	int r = kaos_root_close(descriptor_of(file));
	// The three standard streams are not from the heap.
	if (file != reinterpret_cast<File*>(stdin) && file != reinterpret_cast<File*>(stdout) &&
	    file != reinterpret_cast<File*>(stderr)) {
		delete static_cast<DescriptorFile*>(file);
	}
	return r;
}

ErrorOr<File*> DescriptorFile::make(int fd, ModeFlags mode)
{
	AllocChecker checker;
	auto* buffer = new (checker) uint8_t[kBufferSize];
	if (!checker) {
		return Error(ENOMEM);
	}
	auto* file = new (checker) DescriptorFile(fd, buffer, kBufferSize, _IOFBF, true, mode);
	if (!checker) {
		delete[] buffer;
		return Error(ENOMEM);
	}
	File::add_file(file);
	return file;
}

int DescriptorFile::reopen(const char* path, const char* mode_text)
{
	const ModeFlags mode = File::mode_flags(mode_text);
	if (mode == 0) {
		return EINVAL;
	}
	flush(); // what cannot be written is lost, as in fclose()
	int fd = fDescriptor;
	if (path != nullptr) {
		const int opened = kaos_root_open(path, open_flags(mode, mode_text), 0666);
		if (opened < 0) {
			return opened;
		}
		fd = kaos_root_replace(opened, fd);
		if (fd < 0) {
			(void)kaos_root_close(opened);
			return fd;
		}
	} else if (const int have = kaos_root_get_flags(fd); have < 0) {
		return have;
	} else if ((have & O_ACCMODE) != O_RDWR &&
	           (have & O_ACCMODE) != (open_flags(mode) & O_ACCMODE)) {
		return EBADF;
	}
	AllocChecker checker;
	auto* buffer = new (checker) uint8_t[kBufferSize];
	if (!checker) {
		return ENOMEM;
	}
	(void)set_buffer(nullptr, 0, _IONBF); // frees the old one if it was the file's own
	File::remove_file(this);
	new (this) DescriptorFile(fd, buffer, kBufferSize, _IOFBF, true, mode);
	File::add_file(this);
	return 0;
}

ErrorOr<File*> openfile(const char* path, const char* mode_text)
{
	File::ModeFlags mode = File::mode_flags(mode_text);
	if (mode == 0) {
		return Error(EINVAL);
	}
	int fd = kaos_root_open(path, open_flags(mode, mode_text), 0666);
	if (fd < 0) {
		return Error(fd);
	}
	ErrorOr<File*> file = DescriptorFile::make(fd, mode);
	if (!file) {
		kaos_root_close(fd);
	} else if (has(mode, File::OpenMode::APPEND) && !has(mode, File::OpenMode::PLUS)) {
		(void)file.value()->seek(0, SEEK_END); // ftell() says where it writes; a pipe has no place
	}
	return file;
}

ErrorOr<File*> open_descriptor(int fd, const char* mode_text)
{
	File::ModeFlags mode = File::mode_flags(mode_text);
	if (mode == 0) {
		return Error(EINVAL);
	}
	int flags = kaos_root_get_flags(fd);
	if (flags < 0) {
		return Error(flags);
	}
	int want = open_flags(mode) & O_ACCMODE;
	int have = flags & O_ACCMODE;
	if (have != O_RDWR && have != want) {
		return Error(EINVAL);
	}
	if (has(mode, File::OpenMode::APPEND) && (flags & O_APPEND) == 0) {
		int r = kaos_root_set_flags(fd, flags | O_APPEND);
		if (r < 0) {
			return Error(r);
		}
	}
	return DescriptorFile::make(fd, mode);
}

int get_fileno(File* file)
{
	return descriptor_of(file);
}

} // namespace LIBC_NAMESPACE_DECL

extern "C" int kaos_root_reopen(void* file, const char* path, const char* mode)
{
	return static_cast<LIBC_NAMESPACE::DescriptorFile*>(static_cast<LIBC_NAMESPACE::File*>(file))
	    ->reopen(path, mode);
}

extern "C" void kaos_root_flush_files(void)
{
	using LIBC_NAMESPACE::File;
	reinterpret_cast<File*>(LIBC_NAMESPACE::stdout)->flush();
	reinterpret_cast<File*>(LIBC_NAMESPACE::stderr)->flush();
	File::lock_list();
	for (File* f = File::get_first_file(); f != nullptr; f = f->get_next()) {
		f->flush();
	}
	File::unlock_list();
}
