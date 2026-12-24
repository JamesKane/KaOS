// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BDataIO and the two that keep their bytes in memory. No exception leaves here (R-11.3).
#include <DataIO.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <unistd.h>

namespace {

// Does `move` until all is done: how many bytes, or an error; 0 is the end.
template <class F> status_t exactly(size_t size, size_t* done, status_t partial, F&& move)
{
	size_t at = 0;
	status_t status = B_OK;
	while (at < size && status == B_OK) {
		const ssize_t n = move(at, size - at);
		if (n > 0) {
			at += size_t(n);
		} else if (n == 0) {
			status = partial;
		} else if (n != B_INTERRUPTED) {
			status = status_t(n);
		}
	}
	if (done != nullptr) {
		*done = at;
	}
	return status;
}

off_t sought(off_t position, uint32 mode, off_t now, size_t length)
{
	off_t from = 0;
	switch (mode) {
	case SEEK_SET:
		break;
	case SEEK_CUR:
		from = now;
		break;
	case SEEK_END:
		from = off_t(length);
		break;
	default:
		return B_BAD_VALUE;
	}
	off_t to = 0;
	return __builtin_add_overflow(from, position, &to) || to < 0 ? B_BAD_VALUE : to;
}

ssize_t read_from(const char* data, size_t length, off_t position, void* buffer, size_t size)
{
	if (position < 0 || (buffer == nullptr && size != 0)) {
		return B_BAD_VALUE;
	}
	if (size_t(position) >= length) {
		return 0;
	}
	const size_t n = std::min(size, length - size_t(position));
	if (n != 0) {
		std::memcpy(buffer, data + position, n);
	}
	return ssize_t(n);
}

} // namespace

BDataIO::BDataIO() = default;
BDataIO::~BDataIO() = default;

ssize_t BDataIO::Read(void*, size_t)
{
	return B_NOT_SUPPORTED;
}
ssize_t BDataIO::Write(const void*, size_t)
{
	return B_NOT_SUPPORTED;
}
status_t BDataIO::Flush()
{
	return B_OK;
}
status_t BDataIO::ReadExactly(void* buffer, size_t size, size_t* done)
{
	return exactly(size, done, B_PARTIAL_READ,
	               [&](size_t at, size_t n) { return Read(static_cast<char*>(buffer) + at, n); });
}
status_t BDataIO::WriteExactly(const void* buffer, size_t size, size_t* done)
{
	return exactly(size, done, B_PARTIAL_WRITE, [&](size_t at, size_t n) {
		return Write(static_cast<const char*>(buffer) + at, n);
	});
}

BPositionIO::BPositionIO() = default;
BPositionIO::~BPositionIO() = default;

ssize_t BPositionIO::Read(void* buffer, size_t size)
{
	const ssize_t n = ReadAt(Position(), buffer, size);
	if (n > 0) {
		Seek(n, SEEK_CUR);
	}
	return n;
}
ssize_t BPositionIO::Write(const void* buffer, size_t size)
{
	const ssize_t n = WriteAt(Position(), buffer, size);
	if (n > 0) {
		Seek(n, SEEK_CUR);
	}
	return n;
}
status_t BPositionIO::ReadAtExactly(off_t position, void* buffer, size_t size, size_t* done)
{
	return exactly(size, done, B_PARTIAL_READ, [&](size_t at, size_t n) {
		return ReadAt(position + off_t(at), static_cast<char*>(buffer) + at, n);
	});
}
status_t BPositionIO::WriteAtExactly(off_t position, const void* buffer, size_t size, size_t* done)
{
	return exactly(size, done, B_PARTIAL_WRITE, [&](size_t at, size_t n) {
		return WriteAt(position + off_t(at), static_cast<const char*>(buffer) + at, n);
	});
}
status_t BPositionIO::SetSize(off_t)
{
	return B_NOT_SUPPORTED;
}
status_t BPositionIO::GetSize(off_t* size) const
{
	if (size == nullptr) {
		return B_BAD_VALUE;
	}
	// There and back: a class that knows better has its own.
	auto* const self = const_cast<BPositionIO*>(this);
	const off_t at = Position();
	if (at < 0) {
		return status_t(at);
	}
	const off_t end = self->Seek(0, SEEK_END);
	if (end < 0) {
		return status_t(end);
	}
	*size = end;
	const off_t back = self->Seek(at, SEEK_SET);
	return back < 0 ? status_t(back) : B_OK;
}

struct BPrivate::MemoryIOData {
	char* bytes;
	size_t length; // as it is now
	size_t room;
	off_t position;
	bool read_only;
};

BMemoryIO::BMemoryIO(void* data, size_t length)
    : fData(new (std::nothrow)
	            BPrivate::MemoryIOData{static_cast<char*>(data), length, length, 0, false})
{
}
BMemoryIO::BMemoryIO(const void* data, size_t length) : BMemoryIO(const_cast<void*>(data), length)
{
	if (fData != nullptr) {
		fData->read_only = true;
	}
}
BMemoryIO::~BMemoryIO()
{
	delete fData;
}
ssize_t BMemoryIO::ReadAt(off_t position, void* buffer, size_t size)
{
	return fData == nullptr ? B_NO_MEMORY
	                        : read_from(fData->bytes, fData->length, position, buffer, size);
}
ssize_t BMemoryIO::WriteAt(off_t position, const void* buffer, size_t size)
{
	if (fData == nullptr) {
		return B_NO_MEMORY;
	}
	if (fData->read_only) {
		return B_NOT_ALLOWED;
	}
	if (position < 0 || (buffer == nullptr && size != 0)) {
		return B_BAD_VALUE;
	}
	if (size_t(position) >= fData->room) {
		return 0;
	}
	const size_t n = std::min(size, fData->room - size_t(position));
	if (n != 0) {
		std::memmove(fData->bytes + position, buffer, n);
	}
	fData->length = std::max(fData->length, size_t(position) + n);
	return ssize_t(n);
}
off_t BMemoryIO::Seek(off_t position, uint32 seek_mode)
{
	if (fData == nullptr) {
		return B_NO_MEMORY;
	}
	const off_t to = sought(position, seek_mode, fData->position, fData->length);
	if (to >= 0) {
		fData->position = to;
	}
	return to;
}
off_t BMemoryIO::Position() const
{
	return fData == nullptr ? off_t(B_NO_MEMORY) : fData->position;
}
status_t BMemoryIO::SetSize(off_t size)
{
	if (fData == nullptr) {
		return B_NO_MEMORY;
	}
	if (fData->read_only) {
		return B_NOT_ALLOWED;
	}
	if (size < 0) {
		return B_BAD_VALUE;
	}
	if (size_t(size) > fData->room) {
		return B_ERROR;
	}
	fData->length = size_t(size);
	return B_OK;
}

struct BPrivate::MallocIOData {
	char* bytes;
	size_t length;
	size_t room;
	size_t block;
	off_t position;
};

BMallocIO::BMallocIO() : fData(new (std::nothrow) BPrivate::MallocIOData{nullptr, 0, 0, 256, 0})
{
}
BMallocIO::~BMallocIO()
{
	if (fData != nullptr) {
		std::free(fData->bytes);
	}
	delete fData;
}
ssize_t BMallocIO::ReadAt(off_t position, void* buffer, size_t size)
{
	return fData == nullptr ? B_NO_MEMORY
	                        : read_from(fData->bytes, fData->length, position, buffer, size);
}
ssize_t BMallocIO::WriteAt(off_t position, const void* buffer, size_t size)
{
	size_t end = 0;
	if (position < 0 || (buffer == nullptr && size != 0) ||
	    size > size_t(std::numeric_limits<ssize_t>::max()) ||
	    __builtin_add_overflow(size_t(position), size, &end)) {
		return B_BAD_VALUE;
	}
	if (fData == nullptr) {
		return B_NO_MEMORY;
	}
	if (size == 0) {
		return 0;
	}
	if (end > fData->length) {
		const status_t status = SetSize(off_t(end));
		if (status != B_OK) {
			return status;
		}
	}
	std::memcpy(fData->bytes + position, buffer, size);
	return ssize_t(size);
}
off_t BMallocIO::Seek(off_t position, uint32 seek_mode)
{
	if (fData == nullptr) {
		return B_NO_MEMORY;
	}
	const off_t to = sought(position, seek_mode, fData->position, fData->length);
	if (to >= 0) {
		fData->position = to;
	}
	return to;
}
off_t BMallocIO::Position() const
{
	return fData == nullptr ? off_t(B_NO_MEMORY) : fData->position;
}
status_t BMallocIO::SetSize(off_t size)
{
	if (size < 0) {
		return B_BAD_VALUE;
	}
	if (fData == nullptr) {
		return B_NO_MEMORY;
	}
	const auto to = size_t(size);
	if (to > fData->room) {
		size_t room = std::max(to, fData->room + fData->room / 2);
		if (__builtin_add_overflow(room, fData->block - 1, &room)) {
			return B_NO_MEMORY;
		}
		room -= room % fData->block;
		auto* const bytes = static_cast<char*>(std::realloc(fData->bytes, room));
		if (bytes == nullptr) {
			return B_NO_MEMORY;
		}
		fData->bytes = bytes;
		fData->room = room;
	}
	if (to > fData->length) {
		std::memset(fData->bytes + fData->length, 0, to - fData->length);
	}
	fData->length = to;
	return B_OK;
}
void BMallocIO::SetBlockSize(size_t block_size)
{
	if (fData != nullptr) {
		fData->block = std::max<size_t>(block_size, 1);
	}
}
const void* BMallocIO::Buffer() const
{
	return fData == nullptr ? nullptr : fData->bytes;
}
size_t BMallocIO::BufferLength() const
{
	return fData == nullptr ? 0 : fData->length;
}
