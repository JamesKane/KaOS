// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/fs/folder.hpp>
#include <kaos/service/service.hpp>

namespace kaos::fs {

namespace {

constexpr uint32_t kDirRights = uint32_t{KAOS_FS_READ} | KAOS_FS_WRITE | KAOS_FS_CREATE |
                                KAOS_FS_DELETE | KAOS_FS_RENAME | KAOS_FS_READ_ATTR |
                                KAOS_FS_WRITE_ATTR;

} // namespace

void Folder::close()
{
	// The server closes the fids when the session's badge has gone.
	dir_ = {};
	session_ = nullptr;
	ns_.reset();
	service::close(vfs_);
}

status_t Folder::open(const Caller& me)
{
	close();
	const uint64_t until = service::now(*me.support) + patience_;
	switch (service::lookup(me, "application/x-vnd.kaos-vfs", until, vfs_)) {
	case KAOS_INIT_DONE:
		break;
	case KAOS_INIT_NOT_FOUND:
	case KAOS_INIT_NOT_ALLOWED:
		return kNotSupported;
	default:
		return kEntryNotFound; // it is not ready
	}
	ns_.emplace(vfs_);
	ns_->patience = patience_;
	status_t s = ns_->load(me);
	const std::string_view path(path_);
	// The first part is the volume's, or `/` has it not: only what is below it is made.
	for (size_t end = path.find('/', 1); s == 0; end = path.find('/', end + 1)) {
		const bool first = !dir_, last = end == std::string_view::npos;
		if (dir_) {
			(void)ns_->close(me, dir_);
			dir_ = {};
		}
		const std::string_view part = path.substr(0, end);
		s = ns_->open(me, part, KAOS_FS_WALK_DIRECTORY, kDirRights, 0, dir_);
		if (s == kEntryNotFound && !first) {
			s = ns_->open(me, part, uint32_t{KAOS_FS_WALK_CREATE} | KAOS_FS_WALK_MAKE_DIR,
			              kDirRights, last ? mode_ : 0755, dir_);
		}
		if (last) {
			break;
		}
	}
	session_ = s == 0 ? ns_->session(me, dir_.volume) : nullptr;
	if (session_ == nullptr) {
		close();
		return s != 0 ? s : kIoError;
	}
	return 0;
}

status_t Folder::open_file(const Caller& me, std::string_view name, uint32_t flags, uint32_t rights,
                           uint32_t mode, Fid& out, kaos_node_info* info)
{
	return ns_ ? ns_->open_at(me, dir_, name, flags | KAOS_FS_WALK_NO_FOLLOW, rights, mode, out,
	                          info)
	           : kIoError;
}

status_t Folder::write(const Caller& me, Fid f, uint64_t offset, std::span<const std::byte> all)
{
	while (!all.empty()) {
		size_t done = 0;
		const status_t s = session().write(me, f.number, offset, all, done);
		if (s != 0 || done == 0) {
			return s != 0 ? s : kIoError;
		}
		offset += done;
		all = all.subspan(done);
	}
	return 0;
}

status_t Folder::rename(const Caller& me, std::string_view from, std::string_view to)
{
	return session().rename(me, dir_.number, from, dir_.number, to, 0);
}

status_t Folder::remove(const Caller& me, std::string_view name)
{
	return session().remove(me, dir_.number, name, KAOS_FS_REMOVE_NO_DIR, 0);
}

} // namespace kaos::fs
