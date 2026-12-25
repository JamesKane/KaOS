// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// libroot's files (LLD-10.1 §4.3 to §4.5) as a program sees them, on a KFS volume at /work:
// descriptors, reading and writing against a model, paths, directories, metadata, stdio and
// temporary files.
#include <algorithm>
#include <cerrno>
#include <climits>
#include <csetjmp>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <pthread.h>
#include <set>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <unistd.h>
#include <vector>

namespace {

int g_bad;

void check_at(bool ok, const char* what, int line)
{
	if (!ok) {
		const int e = errno;
		__atomic_fetch_add(&g_bad, 1, __ATOMIC_RELAXED);
		char text[300];
		const int n = std::snprintf(text, sizeof text, "files: wrong: %s (line %d, %s)\n", what,
		                            line, std::strerror(e));
		(void)write(2, text, size_t(n));
	}
}
#define CHECK(x) check_at((x), #x, __LINE__)
// It fails, and with this error.
#define FAILS(call, error) check_at((errno = 0, (call) == -1) && errno == (error), #call, __LINE__)

const std::string kTop = "/work/files-test";

void put(const std::string& path, const std::string& text)
{
	const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
	CHECK(fd >= 0 && write(fd, text.data(), text.size()) == ssize_t(text.size()) && close(fd) == 0);
}
std::string get(const std::string& path)
{
	const int fd = open(path.c_str(), O_RDONLY);
	if (fd < 0) {
		return "(no file)";
	}
	std::string text;
	char piece[700];
	for (ssize_t n = 0; (n = read(fd, piece, sizeof piece)) > 0;) {
		text.append(piece, size_t(n));
	}
	CHECK(close(fd) == 0);
	return text;
}
std::string here()
{
	char path[PATH_MAX];
	return getcwd(path, sizeof path) != nullptr ? path : "(none)";
}
std::string real(const char* path)
{
	char* const p = realpath(path, nullptr);
	std::string text = p != nullptr ? p : std::strerror(errno);
	std::free(p);
	return text;
}
std::set<std::string> names_in(const char* path)
{
	std::set<std::string> names;
	DIR* const dir = opendir(path);
	CHECK(dir != nullptr);
	while (const dirent* e = dir != nullptr ? readdir(dir) : nullptr) {
		CHECK(names.insert(e->d_name).second);
	}
	CHECK(dir == nullptr || closedir(dir) == 0);
	return names;
}

void wait_work()
{
	struct stat st{};
	for (int i = 0; i < 600 && stat("/work", &st) != 0; i++) {
		usleep(100'000);
	}
	CHECK(stat("/work", &st) == 0 && S_ISDIR(st.st_mode));
}

// ---- Descriptors --------------------------------------------------------------------------------

void descriptors()
{
	put("a", "0123456789");
	const int a = open("a", O_RDWR);
	const int b = dup(a);
	CHECK(a == 3 && b == 4);
	char c[4] = {};
	// One record, one offset.
	CHECK(read(a, c, 3) == 3 && read(b, c, 1) == 1 && c[0] == '3' && lseek(a, 0, SEEK_CUR) == 4);
	CHECK(fcntl(a, F_GETFD) == 0 && fcntl(a, F_SETFD, FD_CLOEXEC) == 0 &&
	      fcntl(a, F_GETFD) == FD_CLOEXEC && fcntl(b, F_GETFD) == 0);
	CHECK(fcntl(b, F_DUPFD, 100) == 100 && fcntl(b, F_DUPFD_CLOEXEC, 100) == 101 &&
	      fcntl(101, F_GETFD) == FD_CLOEXEC);
	CHECK(fcntl(a, F_GETFL) == O_RDWR && fcntl(a, F_SETFL, O_APPEND) == 0 &&
	      fcntl(b, F_GETFL) == (O_RDWR | O_APPEND));
	CHECK(write(b, "x", 1) == 1 && lseek(a, 0, SEEK_CUR) == 11);
	CHECK(dup2(a, 100) == 100 && dup2(a, a) == a);
	CHECK(close(a) == 0 && close(b) == 0 && close(101) == 0);
	CHECK(lseek(100, 0, SEEK_CUR) == 11 && close(100) == 0);
	FAILS(close(100), EBADF);
	FAILS(dup2(77, 5), EBADF);
	FAILS(dup2(1, -1), EBADF);
	FAILS(fcntl(1, F_DUPFD, 5000), EINVAL);
	FAILS(read(1, c, 1), EBADF);
	FAILS(lseek(1, 0, SEEK_SET), ESPIPE);
	// All that there are, and no more.
	const int first = open("a", O_RDONLY);
	CHECK(first == 3);
	int last = first;
	for (int n = 0; (n = dup(first)) >= 0;) {
		last = n;
	}
	CHECK(errno == EMFILE && last == 4095);
	FAILS(open("a", O_RDONLY), EMFILE);
	for (int n = first; n <= last; n++) {
		CHECK(close(n) == 0);
	}
	CHECK(open("a", O_WRONLY) == 3 && isatty(3) == 0 && errno == ENOTTY);
	FAILS(read(3, c, 1), EBADF);
	CHECK(close(3) == 0);
	const int null = open("/dev/null", O_RDWR);
	struct stat st{};
	CHECK(null >= 0 && write(null, c, 4) == 4 && read(null, c, 4) == 0 && close(null) == 0);
	CHECK(stat("/dev/null", &st) == 0 && S_ISCHR(st.st_mode));
	CHECK(unlink("a") == 0);
}

// ---- Reading and writing, against a model -------------------------------------------------------

uint32_t random_below(uint32_t n)
{
	static uint32_t state = 12345;
	state = state * 1664525 + 1013904223;
	return (state >> 8) % n;
}

void transfers()
{
	const int fd = open("model", O_RDWR | O_CREAT | O_EXCL, 0600);
	const int append = open("model", O_WRONLY | O_APPEND);
	CHECK(fd >= 0 && append >= 0);
	FAILS(open("model", O_RDWR | O_CREAT | O_EXCL, 0600), EEXIST);
	std::vector<char> model, piece(300'000), got(300'000);
	size_t at = 0;
	for (int i = 0; i < 600 && g_bad == 0; i++) {
		const size_t size = random_below(20) == 0 ? random_below(300'000) : random_below(6000);
		const size_t where = random_below(uint32_t(model.size()) + 5000);
		for (size_t k = 0; k < size; k++) {
			piece[k] = char(random_below(256));
		}
		const auto write_model = [&](size_t to) {
			model.resize(std::max(model.size(), size != 0 ? to + size : 0));
			std::copy_n(piece.begin(), size, model.begin() + ptrdiff_t(size != 0 ? to : 0));
		};
		const auto same = [&](size_t from, ssize_t n) {
			const size_t want = from < model.size() ? std::min(size, model.size() - from) : 0;
			return n == ssize_t(want) && (n == 0 || std::equal(got.begin(), got.begin() + n,
			                                                   model.begin() + ptrdiff_t(from)));
		};
		switch (random_below(8)) {
		case 0:
			CHECK(write(fd, piece.data(), size) == ssize_t(size));
			write_model(at);
			at += size;
			break;
		case 1:
			CHECK(pwrite(fd, piece.data(), size, off_t(where)) == ssize_t(size));
			write_model(where);
			break;
		case 2:
			CHECK(write(append, piece.data(), size) == ssize_t(size));
			write_model(model.size());
			break;
		case 3: {
			const ssize_t n = read(fd, got.data(), size);
			CHECK(same(at, n));
			at += size_t(std::max(n, ssize_t{0}));
			break;
		}
		case 4:
		case 5:
			CHECK(same(where, pread(fd, got.data(), size, off_t(where))));
			break;
		case 6:
			CHECK(lseek(fd, off_t(where), SEEK_SET) == off_t(where));
			at = where;
			break;
		default:
			if (random_below(4) == 0) {
				CHECK(ftruncate(fd, off_t(where)) == 0);
				model.resize(where);
			}
			CHECK(lseek(append, 0, SEEK_END) == off_t(model.size()));
		}
	}
	// In parts.
	char x[3], y[5];
	const iovec out[] = {{.iov_base = const_cast<char*>("abc"), .iov_len = 3},
	                     {.iov_base = nullptr, .iov_len = 0},
	                     {.iov_base = const_cast<char*>("defgh"), .iov_len = 5}};
	const iovec in[] = {{.iov_base = x, .iov_len = 3}, {.iov_base = y, .iov_len = 5}};
	CHECK(ftruncate(fd, 0) == 0 && lseek(fd, 0, SEEK_SET) == 0 && writev(fd, out, 3) == 8 &&
	      lseek(fd, 1, SEEK_SET) == 1 && readv(fd, in, 2) == 7 && std::memcmp(y, "efgh", 4) == 0);
	FAILS(writev(fd, out, -1), EINVAL);
	FAILS(lseek(fd, -1, SEEK_SET), EINVAL);
	FAILS(pread(fd, x, 1, -1), EINVAL);
	CHECK(fsync(fd) == 0 && fdatasync(fd) == 0);
	CHECK(posix_fallocate(fd, 0, 100'000) == 0 && lseek(fd, 0, SEEK_END) == 100'000);
	// It has no name any more, and lives until it is closed.
	CHECK(unlink("model") == 0 && pread(fd, x, 3, 0) == 3 && std::memcmp(x, "abc", 3) == 0);
	CHECK(close(fd) == 0 && close(append) == 0);
}

// ---- Paths --------------------------------------------------------------------------------------

void paths()
{
	CHECK(mkdir("d", 0755) == 0 && mkdir("d/e", 0755) == 0 && mkdir("d/f/", 0755) == 0);
	put("d/e/file", "text");
	CHECK(symlink("d/e", "short") == 0 && symlink(kTop.c_str(), "d/f/top") == 0 &&
	      symlink("nowhere", "broken") == 0 && symlink("loop2", "loop1") == 0 &&
	      symlink("loop1", "loop2") == 0);
	CHECK(get("short/file") == "text" && get("d/f/top/short/../e/file") == "text");
	CHECK(get(kTop + "//d/./e///file") == "text");
	CHECK(get("/system/../work/files-test/d/e/file") == "text");
	FAILS(open("loop1", O_RDONLY), ELOOP);
	FAILS(open("short", O_RDONLY | O_NOFOLLOW), ELOOP);
	FAILS(open("broken", O_RDONLY), ENOENT);
	FAILS(open("", O_RDONLY), ENOENT);
	FAILS(open("d/e/file/", O_RDONLY), ENOTDIR);
	FAILS(open("d/e/file/x", O_RDONLY), ENOTDIR);
	FAILS(open("d/e/file", O_RDONLY | O_DIRECTORY), ENOTDIR);
	FAILS(open("d", O_RDWR), EISDIR);
	FAILS(open("nothing/", O_WRONLY | O_CREAT, 0644), EISDIR);
	FAILS(open(std::string(300, 'n').c_str(), O_RDONLY), ENAMETOOLONG);
	FAILS(open(std::string(5000, '/').c_str(), O_RDONLY), ENAMETOOLONG);
	// Through a link that leads nowhere a file is made, but not with O_EXCL.
	FAILS(open("broken", O_WRONLY | O_CREAT | O_EXCL, 0644), EEXIST);
	put("broken", "made");
	CHECK(get("nowhere") == "made" && unlink("nowhere") == 0);

	// The working directory, by path and by descriptor.
	const int top = open(".", O_RDONLY | O_DIRECTORY);
	CHECK(here() == kTop && chdir("short") == 0 && here() == kTop + "/d/e" &&
	      get("file") == "text" && get("../e/file") == "text");
	const int e = open("file", O_RDONLY);
	FAILS(fchdir(e), ENOTDIR);
	FAILS(chdir("file"), ENOTDIR);
	CHECK(close(e) == 0 && fchdir(top) == 0 && here() == kTop);
	char little[4];
	CHECK(getcwd(little, sizeof little) == nullptr && errno == ERANGE);
	CHECK(rename("d/e", "d/g") == 0 && chdir("d/g") == 0 && rename("../g", "../e") == 0 &&
	      here() == kTop + "/d/e" && fchdir(top) == 0);
	CHECK(chdir("/") == 0 && here() == "/" && chdir("..") == 0 && here() == "/" &&
	      fchdir(top) == 0);
	// From a descriptor.
	const int d = open("d", O_RDONLY);
	const int file = openat(d, "e/file", O_RDONLY);
	CHECK(file >= 0 && close(file) == 0);
	FAILS(openat(99, "x", O_RDONLY), EBADF);
	CHECK(mkdirat(d, "h", 0700) == 0 && unlinkat(d, "h", AT_REMOVEDIR) == 0);
	FAILS(unlinkat(d, "e", 0), EISDIR);
	CHECK(close(d) == 0 && close(top) == 0);

	CHECK(real("short/file") == kTop + "/d/e/file" && real("d/f/top/d/..") == kTop &&
	      real("/work/../work") == "/work" && real("/") == "/" &&
	      real("nothing") == strerror(ENOENT) && real("loop1") == strerror(ELOOP) &&
	      real("short/file/") == strerror(ENOTDIR));
	char target[PATH_MAX];
	CHECK(readlink("short", target, sizeof target) == 3 && std::memcmp(target, "d/e", 3) == 0 &&
	      readlink("short", target, 2) == 2);
	FAILS(readlink("d", target, sizeof target), EINVAL);

	// Names.
	put("one", "1");
	put("two", "2");
	CHECK(link("one", "again") == 0 && rename("one", "two") == 0 && get("two") == "1");
	struct stat st{}, other{};
	CHECK(stat("two", &st) == 0 && stat("again", &other) == 0 && st.st_ino == other.st_ino &&
	      st.st_nlink == 2);
	CHECK(real("again") == kTop + "/again" && real("two") == kTop + "/two");
	FAILS(link("d", "d2"), EPERM);
	FAILS(link("two", "again"), EEXIST);
	FAILS(rename("two", "d"), EISDIR);
	FAILS(rename("d", "two"), ENOTDIR);
	FAILS(rename("two", "none/two"), ENOENT);
	FAILS(rename("two/", "three"), ENOTDIR);
	FAILS(rename("d/.", "three"), EINVAL);
	FAILS(rename("d", "d/e/d"), EINVAL);
	FAILS(rename("two", "/system/two"), EXDEV);
	FAILS(rmdir("d"), ENOTEMPTY);
	FAILS(rmdir("two"), ENOTDIR);
	FAILS(rmdir("."), EINVAL);
	FAILS(rmdir("/"), EBUSY);
	FAILS(rmdir("/work"), EBUSY);
	FAILS(unlink("d"), EISDIR);
	FAILS(unlink("two/"), ENOTDIR);
	FAILS(mkdir("d", 0755), EEXIST);
	FAILS(mkdir("broken", 0755), EEXIST);
	CHECK(mkdir("empty", 0755) == 0 && rename("d/f/", "empty/") == 0);
	FAILS(open("/system/new", O_WRONLY | O_CREAT, 0644), EROFS);
	FAILS(access("/system/boot", W_OK), EROFS);
	CHECK(unlink("two") == 0 && unlink("again") == 0 && remove("empty/top") == 0 &&
	      remove("empty") == 0);
}

// ---- What a node is -----------------------------------------------------------------------------

void metadata()
{
	CHECK(umask(027) == 022);
	int fd = open("m", O_RDWR | O_CREAT, 0666);
	CHECK(umask(022) == 027);
	struct stat st{}, by_path{};
	CHECK(fstat(fd, &st) == 0 && st.st_mode == (S_IFREG | 0640) && st.st_uid == getuid() &&
	      st.st_size == 0);
	timespec now{};
	CHECK(clock_gettime(CLOCK_REALTIME, &now) == 0);
	CHECK(write(fd, "12345", 5) == 5 && fstat(fd, &st) == 0 && st.st_size == 5 &&
	      std::abs(st.st_mtim.tv_sec - now.tv_sec) < 60);
	CHECK(fchmod(fd, 0444) == 0 && stat("m", &by_path) == 0 &&
	      by_path.st_mode == (S_IFREG | 0444) && by_path.st_ino == st.st_ino &&
	      by_path.st_dev == st.st_dev);
	CHECK(chmod("m", 0755) == 0 && access("m", R_OK | W_OK | X_OK) == 0 && chmod("m", 0644) == 0);
	FAILS(access("m", X_OK), EACCES);
	FAILS(access("none", F_OK), ENOENT);
	CHECK(chown("m", getuid(), gid_t(-1)) == 0);
	FAILS(chown("m", 0, 0), EPERM);
	const timespec times[2] = {{.tv_sec = 1000, .tv_nsec = 7},
	                           {.tv_sec = -5, .tv_nsec = 500'000'000}};
	CHECK(futimens(fd, times) == 0 && fstat(fd, &st) == 0 && st.st_atim.tv_sec == 1000 &&
	      st.st_mtim.tv_sec == -5 && st.st_mtim.tv_nsec == 500'000'000);
	const timespec some[2] = {{.tv_sec = 0, .tv_nsec = UTIME_OMIT},
	                          {.tv_sec = 0, .tv_nsec = UTIME_NOW}};
	CHECK(utimensat(AT_FDCWD, "m", some, 0) == 0 && fstat(fd, &st) == 0 &&
	      st.st_atim.tv_sec == 1000 && st.st_mtim.tv_sec >= now.tv_sec);
	const timeval old[2] = {{.tv_sec = 50, .tv_usec = 3}, {.tv_sec = 60, .tv_usec = 4}};
	CHECK(utimes("m", old) == 0 && stat("m", &st) == 0 && st.st_mtim.tv_sec == 60 &&
	      st.st_mtim.tv_nsec == 4000);
	CHECK(truncate("m", 2) == 0 && get("m") == "12");
	FAILS(truncate("d", 0), EISDIR);
	CHECK(symlink("m", "l") == 0 && lstat("l", &st) == 0 && S_ISLNK(st.st_mode) &&
	      fstatat(AT_FDCWD, "l", &st, 0) == 0 && S_ISREG(st.st_mode) && unlink("l") == 0);
	CHECK(close(fd) == 0);
	fd = open("m", O_RDONLY);
	FAILS(ftruncate(fd, 0), EINVAL);
	FAILS(write(fd, "x", 1), EBADF);
	CHECK(close(fd) == 0 && unlink("m") == 0);
	struct statvfs v{}, boot{};
	CHECK(statvfs(".", &v) == 0 && v.f_bsize == 4096 && v.f_blocks > v.f_bfree && v.f_bfree != 0 &&
	      v.f_namemax == NAME_MAX && (v.f_flag & 1) == 0);
	CHECK(statvfs("/system/boot", &boot) == 0 && (boot.f_flag & 1) != 0);
}

// ---- Directories --------------------------------------------------------------------------------

void directories()
{
	CHECK(mkdir("many", 0755) == 0);
	std::set<std::string> want{".", ".."};
	for (int i = 0; i < 700; i++) { // more than one piece
		const std::string name = "entry-with-a-name-of-some-length-" + std::to_string(i);
		put("many/" + name, "");
		want.insert(name);
	}
	CHECK(names_in("many") == want);
	DIR* const dir = opendir("many");
	std::vector<std::pair<long, std::string>> places;
	for (;;) {
		const long place = telldir(dir);
		const dirent* const e = readdir(dir);
		if (e == nullptr) {
			break;
		}
		CHECK(e->d_type == (e->d_name[0] == '.' ? DT_DIR : DT_REG));
		places.emplace_back(place, e->d_name);
	}
	CHECK(places.size() == want.size());
	for (int i = 0; i < 60; i++) { // back to anywhere
		const auto& [place, name] = places[random_below(uint32_t(places.size()))];
		seekdir(dir, place);
		const dirent* const e = readdir(dir);
		CHECK(e != nullptr && name == e->d_name);
	}
	rewinddir(dir);
	CHECK(std::strcmp(readdir(dir)->d_name, ".") == 0 && dirfd(dir) >= 3 && closedir(dir) == 0);
	dirent** list = nullptr;
	const int n = scandir(
	    "many", &list,
	    [](const dirent* e) { return int(std::strstr(e->d_name, "-69") != nullptr); }, alphasort);
	CHECK(n == 11 && std::strcmp(list[0]->d_name, "entry-with-a-name-of-some-length-69") == 0);
	for (int i = 0; i < n; i++) {
		CHECK(i == 0 || std::strcmp(list[i - 1]->d_name, list[i]->d_name) < 0);
		std::free(list[i]);
	}
	std::free(static_cast<void*>(list));
	// Emptied while it is read.
	DIR* const all = opendir("many");
	while (const dirent* e = readdir(all)) {
		if (e->d_name[0] != '.') {
			CHECK(unlinkat(dirfd(all), e->d_name, 0) == 0);
		}
	}
	CHECK(closedir(all) == 0 && rmdir("many") == 0);
	CHECK(opendir("nothing") == nullptr && errno == ENOENT);
	const std::set<std::string> root = names_in("/");
	CHECK(root.contains("system") && root.contains("dev") && root.contains("work"));
}

// ---- stdio, and C++'s ---------------------------------------------------------------------------

void streams()
{
	FILE* f = std::fopen("s", "w");
	CHECK(f != nullptr && std::fprintf(f, "line %d\nmore\n", 1) == 12 && std::fclose(f) == 0);
	f = std::fopen("s", "a+");
	CHECK(f != nullptr && std::fputs("end", f) >= 0 && std::fseek(f, 5, SEEK_SET) == 0 &&
	      std::fgetc(f) == '1' && std::fseek(f, -3, SEEK_END) == 0 && std::fgetc(f) == 'e' &&
	      std::ftell(f) == 13);
	f = std::freopen("s2", "w", f);
	CHECK(f != nullptr && std::fputs("second", f) >= 0 && std::fclose(f) == 0);
	CHECK(get("s") == "line 1\nmore\nend" && get("s2") == "second");
	CHECK(std::fopen("nothing", "r") == nullptr && errno == ENOENT);
	CHECK(std::fopen("s", "wx") == nullptr && errno == EEXIST);
	{
		std::ofstream out("cxx");
		for (int i = 0; i < 20'000; i++) {
			out << i << '\n';
		}
		CHECK(bool(out));
	}
	std::ifstream in("cxx");
	int count = 0;
	for (int v = 0; in >> v; count++) {
		CHECK(v == count);
	}
	CHECK(count == 20'000);
	in.close();
	CHECK(unlink("s") == 0 && unlink("s2") == 0 && unlink("cxx") == 0);

	char name[] = "tmp.XXXXXX", other[] = "tmp.XXXXXX", bad[] = "tmp.XXX", dir[] = "tmp.XXXXXXXX";
	const int a = mkstemp(name), b = mkostemp(other, O_CLOEXEC);
	struct stat st{};
	CHECK(a >= 0 && b >= 0 && std::strcmp(name, other) != 0 && fcntl(b, F_GETFD) == FD_CLOEXEC &&
	      fstat(a, &st) == 0 && st.st_mode == (S_IFREG | 0600));
	CHECK(mkstemp(bad) == -1 && errno == EINVAL);
	CHECK(mkdtemp(dir) == dir && stat(dir, &st) == 0 && st.st_mode == (S_IFDIR | 0700));
	CHECK(close(a) == 0 && close(b) == 0 && unlink(name) == 0 && unlink(other) == 0 &&
	      rmdir(dir) == 0);
	CHECK(setenv("TMPDIR", kTop.c_str(), 1) == 0);
	const size_t before = names_in(".").size();
	FILE* const t = std::tmpfile();
	CHECK(t != nullptr && names_in(".").size() == before && std::fputs("gone", t) >= 0);
	CHECK(std::fseek(t, 0, SEEK_SET) == 0 && std::fgetc(t) == 'g' && std::fclose(t) == 0);

	// 1 is a file for a while, as a shell does it.
	const int keep = dup(1);
	const int to = open("out", O_WRONLY | O_CREAT, 0644);
	CHECK(dup2(to, 1) == 1 && close(to) == 0 && std::printf("into the file\n") == 14 &&
	      std::fflush(stdout) == 0 && dup2(keep, 1) == 1 && close(keep) == 0);
	CHECK(get("out") == "into the file\n" && unlink("out") == 0);
}

// ---- mmap ---------------------------------------------------------------------------------------

constexpr size_t kPage = 4096;

char* map_file(int fd, off_t at, size_t size, int prot, int flags)
{
	return static_cast<char*>(mmap(nullptr, size, prot, flags, fd, at));
}

void mappings()
{
	constexpr size_t kBorder = 2 << 20; // a file's first and second segment (LLD-06.8 §4.1)
	std::string text(kBorder + 5 * kPage + 100, 0);
	for (size_t i = 0; i < text.size(); i++) {
		text[i] = char(i / kPage * 7 + i);
	}
	put("m", text);
	const int fd = open("m", O_RDWR), reader = open("m", O_RDONLY), writer = open("m", O_WRONLY);
	const int full = PROT_READ | PROT_WRITE;

	// All of it, over the border.
	char* a = map_file(reader, 0, text.size(), PROT_READ, MAP_SHARED);
	CHECK(a != MAP_FAILED && std::memcmp(a, text.data(), text.size()) == 0);
	CHECK(a[text.size()] == 0); // the rest of the last page
	CHECK(munmap(a, text.size()) == 0);
	CHECK(close(reader) == 0);

	// What is stored is in the file, and what is written to the file is in the memory; a mapping
	// outlives its descriptor.
	const off_t from = off_t(kBorder - 2 * kPage);
	char* const s = map_file(fd, from, 4 * kPage, full, MAP_SHARED);
	char* const p = map_file(fd, from, 4 * kPage, full, MAP_PRIVATE);
	CHECK(s != MAP_FAILED && p != MAP_FAILED);
	CHECK(std::memcmp(s, text.data() + from, 4 * kPage) == 0 &&
	      std::memcmp(p, text.data() + from, 4 * kPage) == 0);
	for (const size_t at : {size_t{1}, 2 * kPage - 1, 2 * kPage, 3 * kPage + 77}) {
		char c = 0;
		s[at] = char(~text[size_t(from) + at]);
		CHECK(pread(fd, &c, 1, from + off_t(at)) == 1 && c == s[at]);
		CHECK(p[at] == text[size_t(from) + at]); // the copy is older
		p[at] = 'P';
		CHECK(pread(fd, &c, 1, from + off_t(at)) == 1 && c == s[at]);
		text[size_t(from) + at] = c;
	}
	CHECK(pwrite(fd, "seen", 4, from + 500) == 4 && std::memcmp(s + 500, "seen", 4) == 0);
	text.replace(size_t(from) + 500, 4, "seen");
	CHECK(msync(s, 4 * kPage, MS_SYNC) == 0 && msync(s, kPage, MS_ASYNC) == 0);
	FAILS(msync(s, kPage, 0x100), EINVAL);
	CHECK(close(fd) == 0);
	s[9] = 'X';
	text[size_t(from) + 9] = 'X';
	CHECK(munmap(s + kPage, kPage) == 0 && s[9] == 'X' && s[2 * kPage] == text[kBorder]);
	FAILS(msync(s, 4 * kPage, MS_SYNC), ENOMEM); // it has a gap now
	CHECK(munmap(s, 4 * kPage) == 0 && munmap(p, 4 * kPage) == 0 && get("m") == text);

	// Protection: a private mapping becomes a copy when it is to be written, a shared one asks
	// for the right, which its descriptor must have.
	const int again = open("m", O_RDWR), only = open("m", O_RDONLY);
	char* r = map_file(only, from, 4 * kPage, PROT_READ, MAP_PRIVATE);
	CHECK(r != MAP_FAILED && mprotect(r + kPage, 2 * kPage, full) == 0);
	r[kPage] = r[2 * kPage] = 'Q';
	CHECK(r[0] == text[size_t(from)] && r[kPage + 1] == text[size_t(from) + kPage + 1] &&
	      r[3 * kPage] == text[size_t(from) + 3 * kPage] && get("m") == text);
	CHECK(mprotect(r, 4 * kPage, PROT_NONE) == 0 && mprotect(r, 4 * kPage, PROT_READ) == 0 &&
	      r[kPage] == 'Q' && r[0] == text[size_t(from)]);
	CHECK(munmap(r, 4 * kPage) == 0);
	r = map_file(only, 0, kPage, PROT_READ, MAP_SHARED);
	FAILS(mprotect(r, kPage, full), EACCES);
	CHECK(munmap(r, kPage) == 0);
	r = map_file(again, from, 4 * kPage, PROT_NONE, MAP_SHARED);
	CHECK(r != MAP_FAILED && mprotect(r, 4 * kPage, full) == 0);
	r[2 * kPage + 5] = 'Z';
	text[kBorder + 5] = 'Z';
	CHECK(get("m") == text && munmap(r, 4 * kPage) == 0);

	// MAP_FIXED puts a file into a range that is there.
	char* const room = map_file(-1, 0, 6 * kPage, full, MAP_PRIVATE | MAP_ANON);
	room[0] = room[5 * kPage] = 'r';
	CHECK(mmap(room + kPage, 4 * kPage, PROT_READ, MAP_SHARED | MAP_FIXED, again, from) ==
	      room + kPage);
	CHECK(room[0] == 'r' && room[5 * kPage] == 'r' &&
	      std::memcmp(room + kPage, text.data() + from, 4 * kPage) == 0);
	CHECK(munmap(room, 6 * kPage) == 0);

	// Behind the end: a page that is not there yet comes with the file's bytes.
	put("small", "abc");
	const int small = open("small", O_RDWR);
	r = map_file(small, 0, kBorder + 2 * kPage, full, MAP_SHARED);
	CHECK(r != MAP_FAILED && std::strcmp(r, "abc") == 0 && r[kPage - 1] == 0);
	CHECK(ftruncate(small, off_t(kBorder + kPage)) == 0 && r[kPage] == 0 && r[kBorder] == 0);
	r[kBorder + 1] = 'e';
	CHECK(get("small").substr(kBorder, 3) == std::string("\0e\0", 3));
	// Behind the last page there is nothing.
	static siginfo_t info;
	static sigjmp_buf back;
	struct sigaction bus{};
	bus.sa_flags = SA_SIGINFO;
	bus.sa_sigaction = [](int, siginfo_t* i, void*) {
		info = *i;
		siglongjmp(back, 1);
	};
	CHECK(sigaction(SIGBUS, &bus, nullptr) == 0);
	if (sigsetjmp(back, 1) == 0) {
		(void)static_cast<volatile char*>(r)[kBorder + kPage];
	}
	CHECK(info.si_signo == SIGBUS && info.si_code == BUS_ADRERR &&
	      info.si_addr == r + kBorder + kPage && signal(SIGBUS, SIG_DFL) != SIG_ERR);
	CHECK(munmap(r, kBorder + 2 * kPage) == 0 && close(small) == 0);
	// The bootfs gives memory that ends with its file.
	const int boot = open("/system/test/files", O_RDONLY);
	struct stat st{};
	CHECK(boot >= 0 && fstat(boot, &st) == 0);
	const size_t whole = (size_t(st.st_size) + kPage - 1) / kPage * kPage;
	r = map_file(boot, 0, whole + 3 * kPage, PROT_READ, MAP_PRIVATE);
	CHECK(r != MAP_FAILED && std::memcmp(r, "\177ELF", 4) == 0);
	CHECK(mprotect(r, whole + 3 * kPage, full) == 0);
	r[whole - 1] = r[whole + kPage] = 'b';
	CHECK(std::memcmp(r, "\177ELF", 4) == 0 && r[whole + 2 * kPage] == 0);
	CHECK(munmap(r, whole + 3 * kPage) == 0 && close(boot) == 0);
	// And a file that has no name any more.
	put("gone", "still here");
	const int gone = open("gone", O_RDONLY);
	r = map_file(gone, 0, 10, PROT_READ, MAP_SHARED);
	CHECK(unlink("gone") == 0 && close(gone) == 0 && std::memcmp(r, "still here", 10) == 0 &&
	      munmap(r, 10) == 0);

	const auto refused = [](int f, off_t at, size_t size, int prot, int flags, int error) {
		errno = 0;
		return map_file(f, at, size, prot, flags) == MAP_FAILED && errno == error;
	};
	const int dir = open(".", O_RDONLY), null = open("/dev/null", O_RDWR);
	CHECK(refused(-1, 0, 1, PROT_READ, MAP_SHARED, EBADF));
	CHECK(refused(again, 1, 1, PROT_READ, MAP_SHARED, EINVAL));
	CHECK(refused(again, -off_t(kPage), 1, PROT_READ, MAP_SHARED, EINVAL));
	CHECK(refused(again, 0, 0, PROT_READ, MAP_SHARED, EINVAL));
	CHECK(refused(again, INT64_MAX / off_t(kPage) * off_t(kPage), 2 * kPage, PROT_READ, MAP_SHARED,
	              EOVERFLOW));
	CHECK(refused(writer, 0, 1, PROT_READ, MAP_SHARED, EACCES));
	CHECK(refused(only, 0, 1, full, MAP_SHARED, EACCES));
	CHECK(refused(again, 0, 1, PROT_READ | PROT_EXEC, MAP_PRIVATE, EACCES));
	CHECK(refused(dir, 0, 1, PROT_READ, MAP_SHARED, ENODEV));
	CHECK(refused(null, 0, 1, PROT_READ, MAP_SHARED, ENODEV));
	for (const int each : {dir, null, writer, only, again}) {
		CHECK(close(each) == 0);
	}
	CHECK(unlink("m") == 0 && unlink("small") == 0);
}

// ---- Several threads ----------------------------------------------------------------------------

void* busy(void* number)
{
	const std::string own = "thread-" + std::to_string(reinterpret_cast<uintptr_t>(number));
	const int log = open("log", O_WRONLY | O_CREAT | O_APPEND, 0644);
	CHECK(log >= 0);
	for (int i = 0; i < 40; i++) {
		put(own, own + std::to_string(i));
		CHECK(get(own) == own + std::to_string(i));
		CHECK(write(log, (own + "\n").c_str(), own.size() + 1) == ssize_t(own.size() + 1));
	}
	CHECK(close(log) == 0 && unlink(own.c_str()) == 0);
	return nullptr;
}

void threads()
{
	pthread_t t[4];
	for (uintptr_t i = 0; i < 4; i++) {
		CHECK(pthread_create(&t[i], nullptr, busy, reinterpret_cast<void*>(i)) == 0);
	}
	for (const pthread_t each : t) {
		CHECK(pthread_join(each, nullptr) == 0);
	}
	const std::string log = get("log");
	CHECK(std::ranges::count(log, '\n') == 160 && log.size() == size_t{160} * 9);
	CHECK(unlink("log") == 0);
}

// ---- A server that ends (LLD-06.2 §4.12) --------------------------------------------------------

void restart()
{
	const std::string text(3 * kPage, 'k');
	put("kept", text);
	put("mapped", text);
	const int kept = open("kept", O_RDWR), lost = open("lost", O_RDWR | O_CREAT, 0644);
	const int closed = open("lost", O_WRONLY), mapped = open("mapped", O_RDWR);
	CHECK(kept >= 0 && lost >= 0 && closed >= 0 && mapped >= 0);
	CHECK(fsync(kept) == 0 && fsync(lost) == 0 && fsync(mapped) == 0);
	const int full = PROT_READ | PROT_WRITE;
	char* const m = map_file(mapped, 0, 3 * kPage, full, MAP_SHARED);
	char* const p = map_file(kept, 0, 3 * kPage, full, MAP_PRIVATE);
	CHECK(m != MAP_FAILED && p != MAP_FAILED);
	m[0] = p[0] = '1';
	CHECK(msync(m, 3 * kPage, MS_SYNC) == 0);
	CHECK(write(lost, "never safe", 10) == 10 && write(closed, "nor this", 8) == 8);
	m[1] = '2';

	// It is not known whether this was done, so it is not asked for again.
	FAILS(mkdir("/work/die!", 0755), EIO);
	// What only reads waits for the next server, and descriptors go on.
	char c = 0;
	struct stat st{};
	CHECK(pread(kept, &c, 1, 2 * kPage) == 1 && c == 'k');
	CHECK(stat("kept", &st) == 0 && st.st_size == off_t(3 * kPage) && get("kept") == text);
	CHECK(fsync(kept) == 0 && pwrite(kept, "w", 1, 5) == 1 && fsync(kept) == 0);
	// Writes that no sync had made safe are gone, and each descriptor hears of it once.
	CHECK(get("lost").empty());
	FAILS(fsync(lost), EIO);
	CHECK(fsync(lost) == 0 && close(lost) == 0);
	FAILS(close(closed), EIO);
	FAILS(close(closed), EBADF);
	// A mapping's memory is nobody's file any more: that stays so. A new one is the file's.
	CHECK(m[0] == '1' && p[0] == '1' && p[kPage] == 'k');
	FAILS(msync(m, 3 * kPage, MS_SYNC), EIO);
	FAILS(msync(m, 3 * kPage, MS_SYNC), EIO);
	CHECK(munmap(m, 3 * kPage) == 0 && munmap(p, 3 * kPage) == 0);
	char* const n = map_file(mapped, 0, 3 * kPage, full, MAP_SHARED);
	CHECK(n != MAP_FAILED && n[0] == '1');
	n[1] = '3';
	CHECK(msync(n, 3 * kPage, MS_SYNC) == 0 && get("mapped").substr(0, 3) == "13k");
	CHECK(munmap(n, 3 * kPage) == 0 && close(mapped) == 0 && close(kept) == 0);
	CHECK(unlink("kept") == 0 && unlink("lost") == 0 && unlink("mapped") == 0);
}

} // namespace

int main()
{
	struct Part {
		const char* name;
		void (*run)();
	};
	wait_work();
	CHECK(mkdir(kTop.c_str(), 0755) == 0 && chdir(kTop.c_str()) == 0);
	for (const Part& part : {Part{"descriptors", descriptors},
	                         {"transfers", transfers},
	                         {"paths", paths},
	                         {"metadata", metadata},
	                         {"directories", directories},
	                         {"streams", streams},
	                         {"mappings", mappings},
	                         {"threads", threads},
	                         {"restart", restart}}) {
		const int before = g_bad;
		part.run();
		std::printf("files: %s=%s\n", part.name, g_bad == before ? "ok" : "FAIL");
		std::fflush(stdout);
	}
	std::printf("files: selftest=%s\n", g_bad == 0 ? "ok" : "FAIL");
	return g_bad == 0 ? 0 : 1;
}
