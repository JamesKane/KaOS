// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// An image file or a device of the host as the engine's disk. Requests are done at once.
#pragma once

#include <cstdio>
#include <deque>
#include <fcntl.h>
#include <kaos/kfs/device.hpp>
#include <sys/stat.h>
#include <unistd.h>

namespace kaos::tools {

class FileDisk final : public kfs::BlockDevice
{
  public:
	~FileDisk() override
	{
		if (fd_ >= 0) {
			::close(fd_);
		}
	}
	// `size` not 0: the file is made, or cut, to that size.
	bool open(const char* path, bool write, kfs::u64 size)
	{
		fd_ = ::open(path, write ? (size != 0 ? O_RDWR | O_CREAT | O_TRUNC : O_RDWR) : O_RDONLY,
		             0644);
		if (fd_ < 0) {
			return false;
		}
		if (size != 0 && ::ftruncate(fd_, off_t(size)) != 0) {
			return false;
		}
		const off_t end = ::lseek(fd_, 0, SEEK_END);
		bytes_ = end > 0 ? kfs::u64(end) : 0;
		return bytes_ != 0;
	}
	kfs::u64 bytes() const { return bytes_; }
	bool read_at(kfs::u64 offset, std::span<kfs::u8> to) const
	{
		return ::pread(fd_, to.data(), to.size(), off_t(offset)) == ssize_t(to.size());
	}
	kfs::BlockInfo info() const override
	{
		return {.units = bytes_ / 512, .unit = 512, .cache = true, .fua = false, .discard = false};
	}
	bool submit(const kfs::BlockRequest& r) override
	{
		bool ok = true;
		const std::size_t size = std::size_t{r.units} * 512;
		if (r.op == kfs::BlockRequest::Read) {
			ok = ::pread(fd_, r.data, size, off_t(r.first * 512)) == ssize_t(size);
		} else if (r.op == kfs::BlockRequest::Write) {
			ok = ::pwrite(fd_, r.data, size, off_t(r.first * 512)) == ssize_t(size);
		} else if (r.op == kfs::BlockRequest::Flush) {
			ok = ::fsync(fd_) == 0;
		}
		done_.push_back({.id = r.id, .ok = ok, .medium = false});
		return true;
	}
	bool next(kfs::BlockCompletion& out) override
	{
		if (done_.empty()) {
			return false;
		}
		out = done_.front();
		done_.pop_front();
		return true;
	}

  private:
	int fd_ = -1;
	kfs::u64 bytes_ = 0;
	std::deque<kfs::BlockCompletion> done_;
};

} // namespace kaos::tools
