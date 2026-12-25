// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "spawn.hpp"

#include "../fd/open_file.hpp"
#include "../fd/terminal.hpp"
#include "../signal/signal.hpp"
#include "../thread/priority.hpp"
#include "children.hpp"
#include "outside.hpp"
#include "plan.hpp"

#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/fs/protocol.h>
#include <kaos/launch/launch.hpp>
#include <kaos/service/protocol.h>
#include <limits.h>
#include <new>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace kaos::root {

namespace {

constexpr uint32_t kLevels = 4, kLineMax = 255; // of `#!`
constexpr size_t kArgMax = size_t{2} * 1024 * 1024 - size_t{64} * 1024;
constexpr char kShell[] = "/system/bin/sh";
constexpr uint32_t kPass = uint32_t{KAOS_RIGHT_CALL} | KAOS_RIGHT_GRANT;
constexpr uint32_t kRun = uint32_t{KAOS_FS_READ} | KAOS_FS_EXECUTE;

class Handle // closed at the end
{
  public:
	explicit Handle(kaos_handle_t h = 0) : h_(h) {}
	~Handle() { reset(); }
	Handle(const Handle&) = delete;
	Handle& operator=(const Handle&) = delete;
	kaos_handle_t get() const { return h_; }
	void reset(kaos_handle_t h = 0)
	{
		if (h_ != 0) {
			(void)call(KAOS_SYS_CAP_CLOSE, h_);
		}
		h_ = h;
	}
	kaos_handle_t take()
	{
		const kaos_handle_t h = h_;
		h_ = 0;
		return h;
	}

  private:
	kaos_handle_t h_;
};

void take_file(OpenFile& file)
{
	(void)another(file).take();
}
void give_file(OpenFile* file)
{
	(void)release(file);
}
using Plan = FdPlan<OpenFile, take_file, give_file>;

// What all launches share, made by the first one.
struct Shared {
	launch::Launcher launcher;
	kaos_handle_t parent = 0; // rings bit 0 of the control signal
	uint32_t vfs_flags = 0;   // what this team may, and so its children
	bool ready = false;
};
constinit Lock g_shared_lock;
alignas(Shared) constinit char g_shared_room[sizeof(Shared)]{};
constinit Shared* g_shared = nullptr;

int from_status(uint64_t status)
{
	return status == KAOS_LIMIT || status == KAOS_REVOKED ? EAGAIN
	       : status == KAOS_NO_MEMORY                     ? ENOMEM
	                                                      : kaos_root_status_to_errno(status);
}
int from_loader(uint32_t error)
{
	switch (error) {
	case 0:
		return 0;
	case KAOS_LOADER_NO_FILE:
	case KAOS_LOADER_NO_VOLUME:
		return ENOENT;
	case KAOS_LOADER_NO_RIGHTS:
		return EACCES;
	case KAOS_LOADER_NOT_AN_IMAGE:
	case KAOS_LOADER_NEEDS_ISA:
	case KAOS_LOADER_NEEDS_ABI:
		return ENOEXEC;
	case KAOS_LOADER_CHANGING:
		return ETXTBSY;
	case KAOS_LOADER_BUSY:
	case KAOS_LOADER_LIMIT:
		return EAGAIN;
	case KAOS_LOADER_NO_MEMORY:
		return ENOMEM;
	default:
		return EIO;
	}
}

int export_fid(fs::Fid fid, uint32_t rights, Handle& out)
{
	fs::Session* const s = session_of(fid);
	if (s == nullptr) {
		return ENXIO;
	}
	kaos_handle_t badge = 0;
	const fs::status_t st = asked([&] { return s->export_node(me(), fid.number, rights, badge); });
	out.reset(st == 0 ? badge : 0);
	return to_errno(st);
}

// The child's own session with the vfs. Its flags are never more than ours.
uint64_t vfs_session(uint32_t flags, kaos_koid_t koid, Handle& out)
{
	const kaos::Caller c = me();
	c.words[0] = flags;
	c.words[1] = koid;
	const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, g_team.startup.slot(KAOS_SLOT_VFS),
	                                         KAOS_VFS_SESSION, kaos_meta(2, 0), 0, 0);
	if (r.status != KAOS_OK) {
		return r.status;
	}
	if (r.r1 != KAOS_FS_DONE || kaos_meta_recv_caps(r.r2) != 1) {
		return r.r1 == KAOS_FS_NO_MEMORY ? KAOS_NO_MEMORY : KAOS_NO_RIGHTS;
	}
	out.reset(c.words[kaos_meta_words(r.r2) - 1]);
	return KAOS_OK;
}

int open_shared(Shared& s)
{
	Found found;
	Handle file;
	int r = find(AT_FDCWD, "/system/runtime_loader", 0, 0, found);
	r = r == 0 ? export_fid(found->fid, kRun, file) : r;
	if (r != 0) {
		return r;
	}
	loader::Image image; // it stays loaded as long as the team lives
	loader::ErrorDetail detail;
	if (const uint32_t e = loader::load(g_team.startup.slot(KAOS_SLOT_LOADER), me(),
	                                    found->fid.volume, file.get(), 0, image, detail);
	    e != 0) {
		return from_loader(e);
	}
	for (const uint32_t flag : {KAOS_VFS_SYSTEM, KAOS_VFS_MAY_MOUNT, KAOS_VFS_BY_ID}) {
		Handle trial;
		s.vfs_flags |= vfs_session(flag, g_team.koid, trial) == KAOS_OK ? flag : 0;
	}
	// The manager's handle is left open for good: with it closed nothing would change.
	const kaos_sysret bell = call(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, control_signal(), 1);
	if (bell.status != KAOS_OK) {
		return from_status(bell.status);
	}
	s.parent = bell.r2;
	uint8_t random[32];
	(void)getentropy(random, sizeof random);
	s.launcher.open(g_team.support, g_team.domain, image, random);
	s.ready = true;
	return 0;
}

int shared(Shared*& out)
{
	const Hold hold(g_shared_lock);
	if (g_shared == nullptr) {
		g_shared = new (g_shared_room) Shared;
	}
	out = g_shared;
	return g_shared->ready ? 0 : open_shared(*g_shared);
}

// ---- The program --------------------------------------------------------------------------------

struct Level { // NOLINT(cppcoreguidelines-pro-type-member-init): a Job's room is all 0
	char line[kLineMax + 1];
	char path[PATH_MAX];
};

// All that one spawn needs: too much for a small thread's stack.
struct Job { // NOLINT(cppcoreguidelines-pro-type-member-init): its room is all 0
	launch::Request request;
	launch::Prepared program;
	Handle file, vfs, control, page, sched;
	Plan plan;
	Ref place;                   // the child's working directory
	const char** argv = nullptr; // our own list of the caller's words, and a script's
	uint32_t argc = 0;
	Level levels[kLevels + 1];
	char exe_path[PATH_MAX], cwd[PATH_MAX], tried[PATH_MAX];
	launch::MountSpec mounts[fs::kMountsMax];
	launch::Grant grants[5];
	launch::DescriptorSpec* descriptors = nullptr;
	uint32_t descriptor_count = 0;

	bool own_group = false, own_session = false;
	uint32_t vfs_flags = 0;
	kaos_koid_t koid = 0;

	~Job()
	{
		for (uint32_t i = 0; i < descriptor_count; i++) {
			for (uint32_t n = 0; n < descriptors[i].handle_count; n++) {
				(void)call(KAOS_SYS_CAP_CLOSE, descriptors[i].handles[n].handle);
			}
		}
		free(descriptors);
		free(argv);
	}
};

// `head` in the place of the first word.
int put_words(Job& j, const char* const* head, uint32_t heads)
{
	const uint32_t rest = j.argc == 0 ? 0 : j.argc - 1;
	auto** const words = static_cast<const char**>(calloc(heads + rest + 1, sizeof(char*)));
	if (words == nullptr) {
		return ENOMEM;
	}
	for (uint32_t i = 0; i < heads; i++) {
		words[i] = head[i];
	}
	for (uint32_t i = 0; i < rest; i++) {
		words[heads + i] = j.argv[1 + i];
	}
	free(j.argv);
	j.argv = words;
	j.argc = heads + rest;
	return 0;
}

// §4.1: `/bin/sh` is `/system/bin/sh`, for programs that are started. `path` is then another.
int find_program(Job& j, const char*& path, char (&moved)[PATH_MAX], Found& out)
{
	int r = find(Place(*j.place), path, 0, 0, out);
	for (const char* const old : {"/bin/", "/usr/bin/"}) {
		const size_t size = strlen(old);
		if (r == ENOENT && strncmp(path, old, size) == 0) {
			static constexpr char kNew[] = "/system/bin/";
			const size_t name = strlen(path + size) + 1;
			if (sizeof kNew + name > sizeof moved) {
				return ENAMETOOLONG;
			}
			memcpy(moved, kNew, sizeof kNew);
			memcpy(moved + sizeof kNew - 1, path + size, name);
			path = moved;
			r = find(Place(*j.place), path, 0, 0, out);
			break;
		}
	}
	if (r != 0) {
		return r;
	}
	const kaos_node_info& i = out->info;
	return out->type() != KAOS_MODE_FILE || (i.mode & 0111) == 0 || (i.rights & kRun) != kRun
	           ? EACCES
			   : 0;
}

// The program at `path`, or the one that a script there names, with the words that it gets.
int load_program(Job& j, const char* path)
{
	for (uint32_t depth = 0;; depth++) {
		Level& level = j.levels[depth];
		Found found;
		if (const int r = find_program(j, path, level.path, found); r != 0) {
			return r;
		}
		if (const int r = export_fid(found->fid, kRun, j.file); r != 0) {
			return r;
		}
		size_t size = 0;
		if (const int r = to_errno(asked(
		        [&] { return Paths(*names()).path_of(me(), found.base(), j.exe_path, size); }));
		    r != 0) {
			return r;
		}
		j.request.exe_file = j.file.get();
		j.request.exe_volume = found->fid.volume;
		loader::ErrorDetail detail;
		const uint32_t e = launch::Launcher::prepare(j.request, me(), j.program, detail);
		if (e == 0) {
			return j.program.image().kind == KAOS_IMAGE_PROGRAM ? 0 : ENOEXEC;
		}
		if (e != KAOS_LOADER_NOT_AN_IMAGE) {
			return from_loader(e);
		}
		size_t got = 0;
		if (const int r = to_errno(asked([&] {
			    return session_of(found->fid)
				    ->read(me(), found->fid.number, 0,
				           {reinterpret_cast<std::byte*>(level.line), kLineMax}, got);
		    }));
		    r != 0) {
			return r;
		}
		ScriptLine script;
		if (!read_script_line(level.line, got, script)) {
			return ENOEXEC;
		}
		if (depth == kLevels) {
			return ELOOP;
		}
		const char* const head[] = {script.interpreter,
		                            script.argument != nullptr ? script.argument : path, path};
		if (const int r = put_words(j, head, script.argument != nullptr ? 3 : 2); r != 0) {
			return r;
		}
		path = script.interpreter;
	}
}

// posix_spawnp(): through the PATH of this team. A text without `#!` is the shell's.
int search_program(Job& j, const char* name)
{
	int r = ENOENT;
	const char* found = name;
	if (*name == 0) {
		return ENOENT;
	}
	if (strchr(name, '/') != nullptr) {
		r = load_program(j, name);
	} else {
		const char* at = getenv("PATH");
		at = at != nullptr ? at : "/system/bin";
		bool denied = false;
		const size_t name_size = strlen(name) + 1;
		for (bool more = true; more;) {
			const size_t size = strcspn(at, ":");
			more = at[size] == ':';
			if (size + 1 + name_size <= sizeof j.tried) {
				memcpy(j.tried, at, size);
				memcpy(j.tried + size, "/", size != 0 ? 1 : 0); // an empty one is here
				memcpy(j.tried + size + (size != 0 ? 1 : 0), name, name_size);
				r = load_program(j, j.tried);
				if (r != ENOENT && r != ENOTDIR && r != EACCES) {
					found = j.tried;
					break;
				}
				denied = denied || r == EACCES;
			}
			r = denied ? EACCES : ENOENT;
			at += size + 1;
		}
	}
	if (r != ENOEXEC) {
		return r;
	}
	const char* const head[] = {kShell, found};
	r = put_words(j, head, 2);
	return r == 0 ? load_program(j, kShell) : r;
}

// ---- Files --------------------------------------------------------------------------------------

int do_action(Job& j, const FileAction& a)
{
	Ref file;
	int r = 0;
	switch (a.what) {
	case FileAction::What::Open:
		r = open_file(Place(*j.place), a.path, a.flags, a.mode, file);
		return r != 0 ? r : j.plan.put(a.fd, file.take(), (a.flags & O_CLOEXEC) != 0) ? 0 : ENOMEM;
	case FileAction::What::Duplicate: {
		bool memory = true;
		return j.plan.dup(a.fd, a.to, memory) ? 0 : memory ? EBADF : ENOMEM;
	}
	case FileAction::What::Close: // one that is not open is no error (POSIX.1-2024)
		(void)j.plan.remove(a.fd);
		return 0;
	case FileAction::What::ChangeDirectory:
		r = open_file(Place(*j.place), a.path, O_SEARCH | O_DIRECTORY, 0, file);
		break;
	case FileAction::What::ToDirectoryOf: {
		OpenFile* const f = j.plan.find(a.fd);
		if (f == nullptr) {
			return EBADF;
		}
		file = another(*f);
		r = f->kind == Kind::Directory || f->kind == Kind::Names ? 0 : ENOTDIR;
		break;
	}
	}
	if (r == 0) {
		j.place = static_cast<Ref&&>(file);
	}
	return r;
}

int plan_files(Job& j, const FileAction* actions)
{
	Ref file;
	uint32_t flags = 0;
	for (int fd = -1; (fd = next_fd(fd + 1, file, flags)) >= 0;) {
		if (!j.plan.put(fd, file.take(), (flags & FD_CLOEXEC) != 0)) {
			return ENOMEM;
		}
	}
	if (const int r = base_of(AT_FDCWD, ".", j.place); r != 0) {
		return r;
	}
	for (const FileAction* a = actions; a != nullptr; a = a->next) {
		if (const int r = do_action(j, *a); r != 0) {
			return r;
		}
	}
	j.plan.drop_closing();
	size_t size = 0;
	return to_errno(
	    asked([&] { return Paths(*names()).path_of(me(), j.place->base(), j.cwd, size); }));
}

// Four handles of a pipe's end (LLD-10.4 §3.3), ten of a terminal (§3.5).
int export_ends(const OpenFile& file, launch::DescriptorSpec& d)
{
	constexpr uint8_t kKinds[] = {KAOS_KIND_MEMORY, KAOS_KIND_SIGNAL, KAOS_KIND_DOORBELL,
	                              KAOS_KIND_DOORBELL};
	kaos_handle_t handles[pty::kHandles]{};
	uint64_t status = KAOS_OK;
	if (file.terminal != nullptr) {
		status = file.terminal->copy_handles(handles);
	} else {
		PipeHandles four;
		status = file.pipe->copy_handles(four);
		memcpy(handles, four.at, sizeof four.at);
	}
	for (uint32_t i = 0; i < pty::kHandles; i++) {
		if (handles[i] != 0) {
			d.handles[d.handle_count++] = {
			    .name = nullptr,
			    .handle = handles[i],
			    .rights = file.terminal != nullptr ? terminal_rights(i)
				                                   : pty::pipe_rights(file.pipe->is_writer(), i),
			    .kind = i < pty::kPageAt    ? kKinds[i % pty::kPipeHandles]
				        : i == pty::kPageAt ? uint8_t{KAOS_KIND_MEMORY}
				                            : uint8_t{KAOS_KIND_BADGE}};
		}
	}
	return status == KAOS_OK ? 0 : from_status(status);
}

// §4.3: what a descriptor may do goes along, and no more.
int export_file(OpenFile& file, launch::DescriptorSpec& d)
{
	fs::Session* const s = session_of(file.fid);
	kaos_node_info info{};
	if (const int r = s == nullptr
	                      ? ENXIO
	                      : to_errno(asked([&] { return s->stat(me(), file.fid.number, info); }));
	    r != 0) {
		return r;
	}
	uint32_t rights = info.rights;
	if (file.kind != Kind::Directory) {
		rights &= ~(file.readable ? 0 : uint32_t{KAOS_FS_READ});
		rights &= ~(file.writable ? 0 : uint32_t{KAOS_FS_WRITE});
	}
	Handle badge;
	if (const int r = export_fid(file.fid, rights, badge); r != 0) {
		return r;
	}
	d.handles[0] = {.name = nullptr,
	                .handle = badge.take(),
	                .rights = kPass,
	                .kind = KAOS_KIND_BADGE,
	                .aux = file.fid.volume};
	d.handle_count = 1;
	return 0;
}

int describe_files(Job& j)
{
	const uint32_t count = j.plan.count();
	j.descriptors =
	    static_cast<launch::DescriptorSpec*>(calloc(count + 1, sizeof(launch::DescriptorSpec)));
	if (j.descriptors == nullptr) {
		return ENOMEM;
	}
	for (uint32_t i = 0; i < count; i++) {
		OpenFile& file = *j.plan[i].file;
		if (file.kind == Kind::Names) {
			continue; // no server has it, and the block no kind for it
		}
		uint32_t same = 0;
		while (j.plan[same].file != &file) {
			same++;
		}
		launch::DescriptorSpec& d =
		    *new (&j.descriptors[j.descriptor_count++]) launch::DescriptorSpec;
		d.fd = static_cast<uint32_t>(j.plan[i].fd);
		d.kind = static_cast<uint16_t>(file.kind == Kind::Device ? Kind::File : file.kind);
		d.record = same;
		if (same != i) {
			continue;
		}
		{
			const Hold hold(file.offset_lock);
			d.offset = file.offset;
		}
		const int access = file.writable   ? (file.readable ? O_RDWR : O_WRONLY)
		                   : file.readable ? O_RDONLY
		                                   : O_EXEC;
		d.status_flags =
		    __atomic_load_n(&file.status_flags, __ATOMIC_RELAXED) | static_cast<uint32_t>(access);
		if (const int r = file.pipe != nullptr || file.terminal != nullptr ? export_ends(file, d)
		                  : file.has_node()                                ? export_file(file, d)
		                                                                   : 0;
		    r != 0) {
			return r;
		}
	}
	return 0;
}

// §4.2: this team's namespace, right for right.
void give_mounts(Job& j)
{
	fs::Namespace::Export m{};
	uint32_t n = 0;
	while (n < fs::kMountsMax && names()->mount_export(n, m)) {
		j.mounts[n++] = {.path = m.path,
		                 .directory = m.directory,
		                 .rights = m.rights,
		                 .flags = 0,
		                 .volume = m.volume};
	}
	j.request.mounts = j.mounts;
	j.request.mount_count = n;
}

// ---- The team -----------------------------------------------------------------------------------

// Step 3 of the launch. What has to know the new team's number is done here.
uint64_t make_domain(void* context, uint32_t authorities, kaos_handle_t& domain, kaos_koid_t& koid)
{
	Job& j = *static_cast<Job*>(context);
	Handle made;
#ifdef KAOS_ROOT_FLAW_OWN_DOMAIN
	const bool factory = false;
#else
	const bool factory = j.own_session;
#endif
	if (factory) { // `init`'s: it lives on when this team ends (§4.5)
		const kaos::Caller c = me();
		memset(c.words, 0, 7 * sizeof(uint64_t));
		c.words[1] = KAOS_CLASS_TOOL;
		const kaos_sysret r =
		    kaos_syscall_short(KAOS_SYS_IPC_CALL, g_team.startup.find("domain-factory")->handle,
			                   KAOS_INIT_CREATE_DOMAIN, kaos_meta(7, 0), 0, 0);
		if (r.status != KAOS_OK) {
			return r.status;
		}
		if (r.r1 != KAOS_INIT_DONE || kaos_meta_recv_caps(r.r2) != 1) {
			return r.r1 == KAOS_INIT_NO_MEMORY ? KAOS_LIMIT : KAOS_NO_RIGHTS;
		}
		koid = c.words[0];
		made.reset(c.words[kaos_meta_words(r.r2) - 1]);
	} else {
		const kaos_sysret r = call(KAOS_SYS_DOMAIN_CREATE, authorities);
		if (r.status != KAOS_OK) {
			return r.status;
		}
		made.reset(r.r1);
		koid = r.r2;
	}
	if (const uint64_t s = vfs_session(j.vfs_flags, koid, j.vfs); s != KAOS_OK) {
		(void)call(KAOS_SYS_DOMAIN_KILL, made.get(), KAOS_EXIT_NOT_STARTED);
		return s;
	}
	j.request.vfs = {.badge = j.vfs.get(), .ready = true};
	const auto number = static_cast<int64_t>(koid);
	if (j.own_group || j.own_session) {
		j.request.process_group = number;
	}
	if (j.own_session) {
		j.grants[0].aux = koid;
	}
	j.koid = koid;
	domain = made.take();
	return KAOS_OK;
}

// The record of a child that does not run yet, with its page; null: no memory.
Child* make_record(Job& j, const SpawnOptions& o)
{
	auto* const c = static_cast<Child*>(calloc(1, sizeof(Child)));
	const kaos_sysret m = call(KAOS_SYS_MEM_CREATE, 1);
	j.page.reset(m.status == KAOS_OK ? m.r1 : 0);
	const kaos_sysret at = call(KAOS_SYS_VM_MAP, g_team.domain, j.page.get(), 0, 1, 0,
	                            uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE);
	if (c == nullptr || at.status != KAOS_OK) {
		if (at.status == KAOS_OK) {
			(void)call(KAOS_SYS_VM_UNMAP, g_team.domain, at.r1, 1);
		}
		free(c);
		return nullptr;
	}
	auto& page = *reinterpret_cast<TeamPage*>(at.r1);
	page.magic = kTeamPageMagic;
	page.version = 1;
	page.ignored = (j.request.signal_ignore & kAllSignals) | (o.mask & kAllSignals)
	                                                             << kBlockedShift;
	(void)call(KAOS_SYS_VM_PROTECT, g_team.domain, at.r1, 1, KAOS_PROT_READ);
	return new (c) Child{.page = &page};
}

size_t count_words(char* const* words, uint32_t& count)
{
	size_t size = 0;
	for (count = 0; words != nullptr && words[count] != nullptr; count++) {
		size += strlen(words[count]) + 1 + sizeof(uint64_t);
	}
	return size;
}

int start(Job& j, const SpawnOptions& o, const char* path, char* const argv[], char* const envp[],
          pid_t* out)
{
	Shared* common = nullptr;
	if (names() == nullptr) {
		return ENOENT; // a team without files has no programs to start
	}
	if (const int r = shared(common); r != 0) {
		return r;
	}
	launch::Request& q = j.request;
	uint32_t argc = 0;
	const size_t size = count_words(argv, argc) + count_words(envp, q.envc);
	if (size > kArgMax) {
		return E2BIG;
	}
	j.argc = argc;
	j.argv = static_cast<const char**>(calloc(argc + 1, sizeof(char*)));
	if (j.argv == nullptr) {
		return ENOMEM;
	}
	for (uint32_t i = 0; i < argc; i++) {
		j.argv[i] = argv[i];
	}

	const Startup& own = g_team.startup;
	q.loader.badge = own.slot(KAOS_SLOT_LOADER);
	if (const int r = plan_files(j, o.actions); r != 0) {
		return r;
	}
	if (const int r = o.search ? search_program(j, path) : load_program(j, path); r != 0) {
		return r;
	}
	if (const int r = describe_files(j); r != 0) {
		return r;
	}
	give_mounts(j);

	const kaos_startup_slot* const factory = own.find("domain-factory");
	if (o.own_session && factory == nullptr) {
		return EPERM;
	}
	if (o.own_group && o.group != 0 && (o.group < 0 || o.own_session || !group_exists(o.group))) {
		return o.group < 0 ? EINVAL : EPERM;
	}
	j.own_session = o.own_session;
	j.own_group = o.own_group && o.group == 0;
	j.vfs_flags = common->vfs_flags;

	q.path = j.exe_path;
	q.cwd = j.cwd;
	q.argv = j.argv;
	q.argc = j.argc;
	q.envp = envp;
	q.flags = own.header().flags & KAOS_STARTUP_TRUSTED_TOOL;
	q.umask = umask_now();
	q.process_group = o.own_group ? o.group : my_group();
	q.signal_mask = o.mask & kAllSignals & ~(bit_of(SIGKILL) | bit_of(SIGSTOP));
	for (int n = 1; n < kSignals; n++) {
		q.signal_ignore |= action_of(n)->is_ignored() ? bit_of(n) & ~o.defaults : 0;
	}
	q.syslog.badge = own.slot(KAOS_SLOT_SYSLOG);
	q.debug.badge = own.slot(KAOS_SLOT_DEBUG);
	q.lookup = own.slot(KAOS_SLOT_LOOKUP);
	// Never this team's own: a shared one would tie the budgets of two together.
	const int32_t mine = self()->priority;
	j.sched.reset(make_context(o.priority >= 0                ? o.priority
	                           : mine > priority::kSharedMost ? priority::kSharedMost
	                                                          : mine));
	q.sched = j.sched.get();
	q.domains = {.make = make_domain, .context = &j};
	q.descriptors = j.descriptors;
	q.descriptor_count = j.descriptor_count;

	j.control.reset(call(KAOS_SYS_SIGNAL_CREATE).r1);
	Child* const c = make_record(j, o);
	if (c == nullptr || j.control.get() == 0 || q.sched == 0) {
		if (c != nullptr) {
			(void)call(KAOS_SYS_VM_UNMAP, g_team.domain, to_word(c->page), 1);
			free(c);
		}
		return ENOMEM;
	}
	// MANAGE: the child makes a doorbell of it for its own children.
	const uint32_t signal_rights =
	    uint32_t{KAOS_RIGHT_RAISE} | KAOS_RIGHT_WAIT | KAOS_RIGHT_INSPECT | KAOS_RIGHT_MANAGE;
	j.grants[0] = {.name = "signal",
	               .handle = j.control.get(),
	               .rights = signal_rights,
	               .kind = KAOS_KIND_SIGNAL,
	               .aux = static_cast<uint64_t>(my_session())};
	j.grants[1] = {.name = "team-page",
	               .handle = j.page.get(),
	               .rights = uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_MAP_WRITE,
	               .kind = KAOS_KIND_MEMORY};
	j.grants[2] = {.name = "parent",
	               .handle = common->parent,
	               .rights = KAOS_RIGHT_SIGNAL,
	               .kind = KAOS_KIND_DOORBELL};
#ifdef KAOS_ROOT_FLAW_SIGNAL_GIVEN
	j.grants[2] = {.name = "parent",
	               .handle = control_signal(),
	               .rights = KAOS_RIGHT_RAISE,
	               .kind = KAOS_KIND_SIGNAL};
#endif
	if (factory != nullptr) {
		j.grants[3] = {.name = "domain-factory",
		               .handle = factory->handle,
		               .rights = kPass,
		               .kind = KAOS_KIND_BADGE};
	}
	q.grants = j.grants;
	q.grant_count = factory != nullptr ? 4 : 3;
	if (o.controller) { // LLD-10.4 §4.8: that the slot is there says it all
		j.grants[q.grant_count++] = {.name = pty::kControllerSlot,
		                             .handle = j.page.get(),
		                             .rights = KAOS_RIGHT_MAP_READ,
		                             .kind = KAOS_KIND_MEMORY};
	}

	launch::Team team;
	if (const uint64_t s = common->launcher.start(q, me(), j.program, team); s != KAOS_OK) {
#ifndef KAOS_ROOT_FLAW_PAGE_KEPT
		(void)call(KAOS_SYS_VM_UNMAP, g_team.domain, to_word(c->page), 1);
#endif
		free(c);
		return from_status(s);
	}
	c->pid = static_cast<int64_t>(j.koid);
	c->group = q.process_group;
	c->session = o.own_session ? c->pid : my_session();
	c->domain = team.domain;
	c->control = j.control.take();
	team.domain = 0;
	launch::Launcher::close(team);
	if (out != nullptr) { // before the child can end and SIGCHLD's handler looks for it
		*out = static_cast<pid_t>(c->pid);
	}
	child_add(c, signal_set());
	return 0;
}

} // namespace

int spawn(const SpawnOptions& options, const char* path, char* const argv[], char* const envp[],
          pid_t* out)
{
	if (!signal_thread_ensure()) { // it alone sees a child's end
		return EAGAIN;
	}
	void* const room = calloc(1, sizeof(Job));
	if (room == nullptr) {
		return ENOMEM;
	}
	const Critical whole;
	auto* const j = new (room) Job;
	const int r = start(*j, options, path, argv, envp, out);
	j->~Job();
	free(room);
	return r;
}

} // namespace kaos::root
