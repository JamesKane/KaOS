// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The Storage Kit's classes (HLD-06 §5.2) in a team that `init` started, against the vfs and
// KFS's server. On the host: libbe's own sources, over the small Kernel Kit of these tests, in a
// service; `run=<scenario>` says in the kernel's log how it went. On KaOS: a program with libbe
// and libroot (qemu.storagekit).
#if !defined(__KAOS__)
#include "../../../system/kits/storage/private/storage.hpp"
#include "kernel_kit.hpp"

#include <kaos/abi/calls.h>
#include <kaos/service/service.hpp>
#endif

#include "../../../system/kits/storage/private/copy_check.hpp"
#include "../../../system/tools/hey/hey.hpp"

#include <AppDefs.h>
#include <Directory.h>
#include <Entry.h>
#include <File.h>
#include <Locker.h>
#include <Looper.h>
#include <Message.h>
#include <MessageQueue.h>
#include <Node.h>
#include <NodeInfo.h>
#include <NodeMonitor.h>
#include <OS.h>
#include <Path.h>
#include <Query.h>
#include <String.h>
#include <SymLink.h>
#include <TypeConstants.h>
#include <Volume.h>
#include <VolumeRoster.h>
#include <cstdio>
#include <cstring>
#include <fs_attr.h>
#include <fs_index.h>
#include <fs_info.h>
#include <memory>
#include <set>
#include <string>
#include <unistd.h>
#include <vector>

#if !defined(__KAOS__)
namespace BPrivate {

kaos::fs::Namespace* storage_names()
{
	struct Team {
		kaos::fs::Namespace ns{kaos::service::self().startup.slot(KAOS_SLOT_VFS)};
		status_t loaded = ns.load(Storage::me());
	};
	static Team team;
	return team.loaded == B_OK ? &team.ns : nullptr;
}
const kaos_support_page* storage_support()
{
	return kaos::service::self().support;
}
const char* g_working = "/"; // no libroot here, which has it
status_t storage_working_directory(char* path, size_t size)
{
	const size_t length = std::strlen(g_working) + 1;
	if (length > size) {
		return B_NAME_TOO_LONG;
	}
	std::memcpy(path, g_working, length);
	return B_OK;
}

} // namespace BPrivate
#endif

namespace {

void say(const std::string& text)
{
#if defined(__KAOS__)
	(void)std::printf("storage-kit: %s\n", text.c_str());
	(void)std::fflush(stdout);
#else
	write_log(("storage-kit: " + text).c_str());
#endif
}

[[noreturn]] void wrong(const char* what, int line, long long value)
{
	say("FAIL line " + std::to_string(line) + ": " + what + ", " + std::to_string(value));
	__builtin_trap();
}

#define NEED(what, value)                                                                          \
	do {                                                                                           \
		if (!(what)) {                                                                             \
			wrong(#what, __LINE__, static_cast<long long>(value));                                 \
		}                                                                                          \
	} while (false)
#define OK(call)                                                                                   \
	do {                                                                                           \
		const long long status_ = (call);                                                          \
		if (status_ != B_OK) {                                                                     \
			wrong(#call, __LINE__, status_);                                                       \
		}                                                                                          \
	} while (false)

// The working directory.
void work_in(const char* path)
{
#if defined(__KAOS__)
	NEED(::chdir(path) == 0, 0);
#else
	BPrivate::g_working = path;
#endif
}

std::string read_all(BFile& file)
{
	std::string text;
	char piece[1000];
	OK(file.Seek(0, SEEK_SET) < 0 ? file.Seek(0, SEEK_SET) : 0);
	for (;;) {
		const ssize_t n = file.Read(piece, sizeof piece);
		NEED(n >= 0, n);
		if (n == 0) {
			return text;
		}
		text.append(piece, size_t(n));
	}
}
std::string text_of(const char* path)
{
	BFile file(path, B_READ_ONLY);
	OK(file.InitCheck());
	return read_all(file);
}
std::string path_of(const BEntry& entry, int line = __builtin_LINE())
{
	BPath path;
	if (const status_t s = entry.GetPath(&path); s != B_OK) {
		wrong("GetPath()", line, s);
	}
	return path.Path();
}
std::set<std::string> names_in(BDirectory& dir)
{
	std::set<std::string> names;
	BEntry entry;
	OK(dir.Rewind());
	for (;;) {
		const status_t s = dir.GetNextEntry(&entry);
		if (s == B_ENTRY_NOT_FOUND) {
			return names;
		}
		OK(s);
		char name[B_FILE_NAME_LENGTH];
		OK(entry.GetName(name));
		NEED(names.insert(name).second, names.size());
	}
}

// The volume of the tests' disk is mounted at `/work` when its driver and KFS's server are up.
void wait_work()
{
	for (const bigtime_t until = system_time() + 100'000'000;; snooze(20'000)) {
		if (BEntry("/work/hello").Exists()) {
			return;
		}
		NEED(system_time() < until, 0);
	}
}

// ---- Paths: text alone ----

void paths()
{
	BPath p("/work/./kit/../kit//x/");
	OK(p.InitCheck());
	NEED(p == "/work/kit/x", 0);
	NEED(std::strcmp(p.Leaf(), "x") == 0, 0);
	NEED(p.IsAbsolute(), 0);
	BPath parent;
	OK(p.GetParent(&parent));
	NEED(parent == "/work/kit", 0);
	OK(p.Append("y/../z"));
	NEED(p == "/work/kit/x/z", 0);
	NEED(BPath("/..", "..") == "/", 0);
	NEED(std::strcmp(BPath("/").Leaf(), "/") == 0, 0);
	NEED(BPath("/").GetParent(&parent) == B_ENTRY_NOT_FOUND, 0);
	NEED(BPath("/a", "b/c") == "/a/b/c", 0);
	// A relative path begins at the working directory.
	NEED(BPath("").InitCheck() == B_BAD_VALUE, 0);
	work_in("/work");
	NEED(BPath("kit/../x") == "/work/x" && BPath("kit", "y") == "/work/kit/y", 0);
	work_in("/");
	NEED(BPath("./work") == "/work", 0);
	NEED(BPath("/a", "/b").InitCheck() == B_BAD_VALUE, 0);
	NEED(BPath(static_cast<const char*>(nullptr)).InitCheck() == B_BAD_VALUE, 0);
	const std::string longer = "/" + std::string(B_PATH_NAME_LENGTH, 'a');
	NEED(BPath(longer.c_str()).InitCheck() == B_NAME_TOO_LONG, 0);
	BPath copy(p);
	NEED(copy == p && !(copy != p), 0);
	copy.Unset();
	NEED(copy.InitCheck() == B_NO_INIT && copy.Path() == nullptr, 0);
	// With `normalize` what it names is to be there, but for its last part.
	NEED(BPath("/work/hello", nullptr, true).InitCheck() == B_OK, 0);
	NEED(BPath("/work/not-there", nullptr, true).InitCheck() == B_OK, 0);
	NEED(BPath("/work/not-there/x", nullptr, true).InitCheck() == B_ENTRY_NOT_FOUND, 0);
}

// ---- Files and directories ----

void files()
{
	NEED(text_of("/work/hello") == "hello from the test", 0);
	BDirectory work("/work");
	OK(work.InitCheck());
	NEED(work.IsRootDirectory() && work.IsDirectory() && !work.IsFile(), 0);
	std::set<std::string> top = names_in(work);
	NEED(top.contains("hello") && top.contains("docs") && !top.contains(".") && !top.contains(".."),
	     top.size());
	NEED(work.CountEntries() == int32(top.size()), work.CountEntries());
	NEED(work.Contains("hello") && work.Contains("docs", B_DIRECTORY_NODE), 0);
	NEED(!work.Contains("hello", B_DIRECTORY_NODE) && !work.Contains("nothing"), 0);
	NEED(BDirectory("/work/hello").InitCheck() == B_NOT_A_DIRECTORY, 0);
	NEED(BDirectory("/work/nothing").InitCheck() == B_ENTRY_NOT_FOUND, 0);

	BDirectory kit;
	OK(work.CreateDirectory("kit", &kit));
	NEED(work.CreateDirectory("kit", nullptr) == B_FILE_EXISTS, 0);
	NEED(!kit.IsRootDirectory() && kit.CountEntries() == 0, kit.CountEntries());
	BFile a;
	OK(kit.CreateFile("a.txt", &a, true));
	NEED(kit.CreateFile("a.txt", nullptr, true) == B_FILE_EXISTS, 0);
	OK(kit.CreateFile("a.txt", nullptr, false));
	NEED(a.IsReadable() && a.IsWritable() && a.IsFile(), 0);
	NEED(a.Write("0123456789", 10) == 10 && a.Position() == 10, a.Position());
	NEED(a.Seek(-4, SEEK_END) == 6 && a.Seek(2, SEEK_CUR) == 8, a.Position());
	NEED(a.Write("XYZ", 3) == 3, 0);
	NEED(read_all(a) == "01234567XYZ", 0);
	NEED(a.WriteAt(1, "ab", 2) == 2 && a.Position() == 11, a.Position());
	char two[3] = {};
	NEED(a.ReadAt(9, two, 2) == 2 && std::strcmp(two, "YZ") == 0, 0);
	NEED(a.ReadAt(11, two, 2) == 0 && a.ReadAt(100, two, 2) == 0, 0);
	off_t size = 0;
	OK(a.GetSize(&size));
	NEED(size == 11, size);
	OK(a.SetSize(4));
	NEED(read_all(a) == "0ab3", 0);
	NEED(a.Seek(-5, SEEK_SET) == B_BAD_VALUE && a.Seek(0, 77) == B_BAD_VALUE, 0);
	OK(a.Sync());

	// The ways to open: for reading alone, at the end, emptied, and only if it is new.
	BFile reader(&kit, "a.txt", B_READ_ONLY);
	OK(reader.InitCheck());
	NEED(reader.IsReadable() && !reader.IsWritable(), 0);
	NEED(reader.Write("no", 2) < 0 && reader.SetSize(0) != B_OK, 0);
	NEED(reader.WriteAttr("no", B_STRING_TYPE, 0, "x", 1) < 0, 0);
	NEED(read_all(reader) == "0ab3", 0);
	BFile at_end("/work/kit/a.txt", B_WRITE_ONLY | B_OPEN_AT_END);
	OK(at_end.InitCheck());
	NEED(at_end.Position() == 4 && at_end.Write("!", 1) == 1, at_end.Position());
	NEED(!at_end.IsReadable() && at_end.Read(two, 1) < 0, 0);
	NEED(text_of("/work/kit/a.txt") == "0ab3!", 0);
	NEED(BFile("/work/kit/a.txt", B_READ_WRITE | B_CREATE_FILE | B_FAIL_IF_EXISTS).InitCheck() ==
	         B_FILE_EXISTS,
	     0);
	NEED(BFile("/work/kit/none", B_READ_WRITE).InitCheck() == B_ENTRY_NOT_FOUND, 0);
	NEED(BFile("/work/kit", B_READ_WRITE).InitCheck() == B_IS_A_DIRECTORY, 0);
	OK(BFile("/work/kit", B_READ_ONLY).InitCheck());
	NEED(BFile("kit/a.txt", B_READ_ONLY).InitCheck() == B_ENTRY_NOT_FOUND, 0);
	{
		BFile erased("/work/kit/a.txt", B_READ_WRITE | B_ERASE_FILE);
		OK(erased.InitCheck());
		OK(erased.GetSize(&size));
		NEED(size == 0, size);
		NEED(erased.Write("fresh", 5) == 5, 0);
	}
	// A copy has its own place in the file, and is the same node.
	BFile copy(a);
	OK(copy.InitCheck());
	NEED(copy == a && copy.Position() == a.Position(), 0);
	NEED(copy.Seek(0, SEEK_SET) == 0 && a.Position() != 0, a.Position());
	NEED(read_all(copy) == "fresh" && !(copy != a) && copy == reader, 0);
	a.Unset();
	NEED(a.InitCheck() == B_NO_INIT && a.Read(two, 1) == B_NO_INIT, 0);
	NEED(read_all(copy) == "fresh", 0);

	// All of a path's directories, each if it is not there.
	OK(create_directory("/work/kit/p/q//r/", 0755));
	OK(create_directory("/work/kit/p/q", 0755));
	NEED(create_directory("/work/hello/x", 0755) != B_OK &&
	         create_directory("", 0755) == B_BAD_VALUE,
	     0);
	BDirectory r(&kit, "p/q/r");
	OK(r.InitCheck());
	BEntry of;
	OK(r.GetEntry(&of));
	NEED(path_of(of) == "/work/kit/p/q/r", 0);
	NEED(names_in(kit) == (std::set<std::string>{"a.txt", "p"}), 0);

	// More names than one piece of entries has.
	BDirectory many;
	OK(kit.CreateDirectory("many", &many));
	for (int i = 0; i < 300; i++) {
		char name[64];
		(void)std::snprintf(name, sizeof name, "a-rather-long-name-of-a-file-%03d", i);
		OK(many.CreateFile(name, nullptr, true));
	}
	NEED(many.CountEntries() == 300 && names_in(many).size() == 300, many.CountEntries());
	entry_ref ref;
	OK(many.Rewind());
	OK(many.GetNextRef(&ref));
	NEED(ref.cap != nullptr && std::strncmp(ref.name, "a-rather", 8) == 0, 0);
}

// ---- Attributes ----

void attributes()
{
	BNode node("/work/kit/a.txt");
	OK(node.InitCheck());
	const int32 number = 0x12345678;
	NEED(node.WriteAttr("test:number", B_INT32_TYPE, 0, &number, sizeof number) == 4, 0);
	NEED(node.WriteAttr("test:text", B_STRING_TYPE, 0, "some text", 10) == 10, 0);
	int32 back = 0;
	NEED(node.ReadAttr("test:number", B_INT32_TYPE, 0, &back, sizeof back) == 4 && back == number,
	     back);
	char text[32] = {};
	NEED(node.ReadAttr("test:text", B_STRING_TYPE, 5, text, sizeof text) == 5, 0);
	NEED(std::strcmp(text, "text") == 0, 0);
	attr_info info{};
	OK(node.GetAttrInfo("test:text", &info));
	NEED(info.type == B_STRING_TYPE && info.size == 10, info.size);
	NEED(node.GetAttrInfo("test:none", &info) == B_ENTRY_NOT_FOUND, 0);
	NEED(node.ReadAttr("test:none", B_STRING_TYPE, 0, text, 1) == B_ENTRY_NOT_FOUND, 0);
	// What is written at 0 is the attribute; further on it is a part of it.
	NEED(node.WriteAttr("test:text", B_STRING_TYPE, 0, "abc", 4) == 4, 0);
	NEED(node.WriteAttr("test:text", B_STRING_TYPE, 3, "def", 4) == 4, 0);
	OK(node.GetAttrInfo("test:text", &info));
	NEED(info.size == 7, info.size);
	BString string;
	OK(node.ReadAttrString("test:text", &string));
	NEED(string == "abcdef", string.Length());
	string = "from a BString";
	OK(node.WriteAttrString("test:string", &string));
	BString again;
	OK(node.ReadAttrString("test:string", &again));
	NEED(again == string, again.Length());
	// A value that one request does not carry.
	std::vector<char> big(40000);
	for (size_t i = 0; i < big.size(); i++) {
		big[i] = char('a' + i % 23);
	}
	NEED(node.WriteAttr("test:big", B_RAW_TYPE, 0, big.data(), big.size()) == ssize_t(big.size()),
	     0);
	std::vector<char> big_back(big.size() + 10);
	NEED(node.ReadAttr("test:big", B_RAW_TYPE, 0, big_back.data(), big_back.size()) ==
	         ssize_t(big.size()),
	     0);
	NEED(std::memcmp(big.data(), big_back.data(), big.size()) == 0, 0);

	const auto all = [&node] {
		std::set<std::string> names;
		char name[B_ATTR_NAME_LENGTH];
		OK(node.RewindAttrs());
		for (;;) {
			const status_t s = node.GetNextAttrName(name);
			if (s == B_ENTRY_NOT_FOUND) {
				return names;
			}
			OK(s);
			NEED(names.insert(name).second, 0);
		}
	};
	NEED(all() == (std::set<std::string>{"test:number", "test:text", "test:string", "test:big"}),
	     all().size());
	OK(node.RenameAttr("test:number", "test:renamed"));
	NEED(node.RenameAttr("test:number", "test:other") == B_ENTRY_NOT_FOUND, 0);
	OK(node.RemoveAttr("test:big"));
	NEED(node.RemoveAttr("test:big") == B_ENTRY_NOT_FOUND, 0);
	NEED(all() == (std::set<std::string>{"test:renamed", "test:text", "test:string"}),
	     all().size());
	NEED(node.GetNextAttrName(text) == B_ENTRY_NOT_FOUND, 0); // and stays at the end

	// The node's lock: who else has it open is refused while it is held.
	BFile other("/work/kit/a.txt", B_READ_WRITE);
	OK(other.InitCheck());
	OK(node.Lock());
	NEED(other.Write("x", 1) == B_BUSY, 0);
	NEED(other.WriteAttr("test:text", B_STRING_TYPE, 0, "x", 2) == B_BUSY, 0);
	NEED(node.WriteAttr("test:text", B_STRING_TYPE, 0, "mine", 5) == 5, 0);
	OK(node.Unlock());
	NEED(other.Write("F", 1) == 1, 0);
	// Directories have attributes too.
	BDirectory kit("/work/kit");
	NEED(kit.WriteAttr("test:dir", B_STRING_TYPE, 0, "d", 2) == 2, 0);
	NEED(kit.ReadAttr("test:dir", B_STRING_TYPE, 0, text, 2) == 2 && text[0] == 'd', 0);
}

// ---- What a node says of itself, and its volume ----

void stats()
{
	BEntry entry("/work/kit/a.txt");
	OK(entry.InitCheck());
	NEED(entry.Exists() && entry.IsFile() && !entry.IsDirectory() && !entry.IsSymLink(), 0);
	struct stat st; // NOLINT(cppcoreguidelines-pro-type-member-init): filled in
	OK(entry.GetStat(&st));
	NEED(S_ISREG(st.st_mode) && st.st_size == 5 && st.st_nlink == 1, st.st_size);
	BNode node(&entry);
	OK(node.InitCheck());
	struct stat same; // NOLINT(cppcoreguidelines-pro-type-member-init): filled in
	OK(node.GetStat(&same));
	NEED(same.st_ino == st.st_ino && same.st_dev == st.st_dev, 0);
	OK(node.SetPermissions(0640));
	mode_t mode = 0;
	OK(entry.GetPermissions(&mode));
	NEED(mode == 0640, mode);
	OK(node.SetModificationTime(1'000'000));
	OK(node.SetCreationTime(900'000));
	time_t when = 0;
	OK(entry.GetModificationTime(&when));
	NEED(when == 1'000'000, when);
	OK(entry.GetCreationTime(&when));
	NEED(when == 900'000, when);
	OK(entry.SetAccessTime(1'100'000));
	OK(node.GetAccessTime(&when));
	NEED(when == 1'100'000, when);
	OK(node.SetOwner(17));
	OK(node.SetGroup(18));
	uid_t owner = 0;
	gid_t group = 0;
	OK(entry.GetOwner(&owner));
	OK(entry.GetGroup(&group));
	NEED(owner == 17 && group == 18, owner);
	off_t size = 0;
	OK(entry.GetSize(&size));
	NEED(size == 5 && entry.GetSize(nullptr) == B_BAD_VALUE, size);

	BVolume volume;
	OK(node.GetVolume(&volume));
	OK(volume.InitCheck());
	NEED(volume.Device() == st.st_dev, volume.Device());
	NEED(volume.KnowsAttr() && volume.KnowsQuery() && volume.IsPersistent() && !volume.IsReadOnly(),
	     0);
	NEED(volume.Capacity() > 0 && volume.FreeBytes() > 0 && volume.FreeBytes() < volume.Capacity(),
	     volume.FreeBytes());
	NEED(volume.BlockSize() == 4096, volume.BlockSize());
	char name[B_FILE_NAME_LENGTH];
	OK(volume.GetName(name));
	BDirectory root;
	OK(volume.GetRootDirectory(&root));
	NEED(root.IsRootDirectory() && root.Contains("hello"), 0);
	BEntry of;
	OK(root.GetEntry(&of));
	NEED(path_of(of) == "/work", 0);
	// The system's volume is another one, and `/` is its root.
	BVolume system;
	OK(BDirectory("/").GetVolume(&system));
	NEED(system != volume && BVolume(volume) == volume, system.Device());
	NEED(BDirectory("/").IsRootDirectory(), 0);
	NEED(BVolume(999).InitCheck() == B_BAD_VALUE && BVolume().InitCheck() == B_NO_INIT, 0);
}

// ---- Entries: names, and what is done to them ----

void entries()
{
	BDirectory kit("/work/kit");
	BEntry a(&kit, "a.txt");
	OK(a.InitCheck());
	NEED(path_of(a) == "/work/kit/a.txt", 0);
	char name[B_FILE_NAME_LENGTH];
	OK(a.GetName(name));
	NEED(std::strcmp(name, "a.txt") == 0, 0);
	BEntry parent;
	OK(a.GetParent(&parent));
	NEED(path_of(parent) == "/work/kit" && parent.IsDirectory(), 0);
	BDirectory parent_dir;
	OK(a.GetParent(&parent_dir));
	NEED(parent_dir == kit, 0);
	// An entry is a name: it need not be there, but its directory must.
	BEntry none(&kit, "none");
	OK(none.InitCheck());
	NEED(!none.Exists() && path_of(none) == "/work/kit/none", 0);
	NEED(BEntry("/work/nothing/none").InitCheck() == B_ENTRY_NOT_FOUND, 0);
	work_in("/work/kit");
	NEED(path_of(BEntry("relative")) == "/work/kit/relative" &&
	         BEntry("no/relative").InitCheck() == B_ENTRY_NOT_FOUND && BEntry("p/q").Exists(),
	     0);
	OK(create_directory("here/below", 0755));
	NEED(BDirectory("here/below").InitCheck() == B_OK && BNode("/work/kit/here").IsDirectory(), 0);
	OK(BFile("here/file", B_WRITE_ONLY | B_CREATE_FILE).InitCheck());
	OK(BEntry("/work/kit/here/file").Remove());
	OK(BEntry("here/below").Remove());
	OK(BEntry("here").Remove());
	work_in("/");
	BEntry found;
	NEED(kit.FindEntry("none", &found) == B_ENTRY_NOT_FOUND, 0);
	OK(kit.FindEntry("p/q", &found));
	NEED(path_of(found) == "/work/kit/p/q", 0);
	// The root is in itself.
	BEntry root("/");
	OK(root.InitCheck());
	NEED(root.IsDirectory() && path_of(root) == "/", 0);
	OK(root.GetName(name));
	NEED(std::strcmp(name, "/") == 0 && root.GetParent(&parent) == B_ENTRY_NOT_FOUND, 0);
	// Above a volume's root is the directory that it covers.
	BEntry work("/work");
	OK(work.GetParent(&parent));
	NEED(path_of(work) == "/work" && path_of(parent) == "/", 0);

	OK(a.Rename("b.txt"));
	NEED(path_of(a) == "/work/kit/b.txt" && a.Exists() && !BEntry("/work/kit/a.txt").Exists(), 0);
	OK(kit.CreateFile("c.txt", nullptr, true));
	NEED(a.Rename("c.txt") == B_FILE_EXISTS && path_of(a) == "/work/kit/b.txt", 0);
	OK(a.Rename("c.txt", true));
	NEED(!BEntry("/work/kit/b.txt").Exists() && text_of("/work/kit/c.txt") == "Fresh", 0);
	BDirectory q("/work/kit/p/q");
	OK(a.MoveTo(&q));
	NEED(path_of(a) == "/work/kit/p/q/c.txt" && q.Contains("c.txt", B_FILE_NODE), 0);
	OK(a.MoveTo(&kit, "a.txt"));
	NEED(path_of(a) == "/work/kit/a.txt" && !q.Contains("c.txt"), 0);
	// Not to another volume: that is a copy, which is not an entry's to make.
	BDirectory top("/");
	NEED(a.MoveTo(&top) == B_CROSS_DEVICE_LINK && a.Exists(), 0);
	NEED(kit.Contains(&a) && !q.Contains(&a) && top.Contains(&a), 0);

	BEntry copy(a);
	NEED(copy == a && copy != none && BEntry() == BEntry(), 0);
	OK(kit.CreateFile("gone", nullptr, true));
	BEntry gone(&kit, "gone");
	OK(gone.Remove());
	NEED(!gone.Exists() && gone.Remove() == B_ENTRY_NOT_FOUND, 0);
	NEED(BEntry("/work/kit/p").Remove() == B_DIRECTORY_NOT_EMPTY, 0);
	OK(BEntry("/work/kit/p/q/r").Remove());
}

// ---- Symbolic links ----

void links()
{
	BDirectory kit("/work/kit");
	BSymLink link;
	OK(kit.CreateSymLink("link", "a.txt", &link));
	OK(link.InitCheck());
	NEED(link.IsSymLink(), 0);
	char target[B_PATH_NAME_LENGTH];
	NEED(link.ReadLink(target, sizeof target) == 5 && std::strcmp(target, "a.txt") == 0, 0);
	NEED(!link.IsAbsolute(), 0);
	NEED(kit.CreateSymLink("link", "x", nullptr) == B_FILE_EXISTS, 0);
	OK(kit.CreateSymLink("p/absolute", "/work/kit/p", nullptr));
	BSymLink absolute("/work/kit/p/absolute");
	NEED(absolute.IsAbsolute(), 0);
	// The link itself, and what it means.
	BEntry itself(&kit, "link"), meant(&kit, "link", true);
	NEED(itself.IsSymLink() && path_of(itself) == "/work/kit/link", 0);
	NEED(meant.IsFile() && path_of(meant) == "/work/kit/a.txt", 0);
	NEED(kit.Contains("link", B_SYMLINK_NODE) && !kit.Contains("link", B_FILE_NODE), 0);
	NEED(text_of("/work/kit/link") == "Fresh", 0);
	NEED(text_of("/work/kit/p/absolute/../a.txt") == "Fresh", 0);
	// A node of the link's name is the link; a directory or a file there is what it means.
	NEED(BNode("/work/kit/link").IsSymLink() && BNode(&itself).IsSymLink(), 0);
	NEED(BFile(&itself, B_READ_ONLY).IsFile(), 0);
	BDirectory through("/work/kit/p/absolute");
	OK(through.InitCheck());
	NEED(through.Contains("q") && BDirectory(&kit, "p/absolute").InitCheck() == B_OK, 0);
	NEED(BDirectory("/work/kit/link").InitCheck() == B_NOT_A_DIRECTORY, 0);
	// A BSymLink of what is no link says so when it is read.
	BSymLink file("/work/kit/a.txt");
	OK(file.InitCheck());
	NEED(file.ReadLink(target, sizeof target) == B_BAD_VALUE, 0);
	// A link to nothing is there; what it means is not.
	OK(kit.CreateSymLink("dangling", "nowhere", nullptr));
	NEED(BEntry("/work/kit/dangling").Exists(), 0);
	NEED(BFile("/work/kit/dangling", B_READ_ONLY).InitCheck() == B_ENTRY_NOT_FOUND, 0);
	OK(BEntry("/work/kit/dangling").Remove());
}

// ---- Refs: the numbers and the name grant nothing; what goes with them opens it ----

void refs()
{
	BEntry a("/work/kit/a.txt");
	entry_ref ref;
	OK(a.GetRef(&ref));
	NEED(ref.cap != nullptr && std::strcmp(ref.name, "a.txt") == 0, 0);
	struct stat st; // NOLINT(cppcoreguidelines-pro-type-member-init): filled in
	OK(BDirectory("/work/kit").GetStat(&st));
	NEED(ref.device == st.st_dev && ref.directory == st.st_ino, ref.directory);
	OK(get_ref_for_path("/work/kit/a.txt", &ref));
	BFile file(&ref, B_READ_WRITE);
	OK(file.InitCheck());
	NEED(read_all(file) == "Fresh", 0);
	BNode node(&ref);
	char text[8] = {};
	NEED(node.ReadAttr("test:text", B_STRING_TYPE, 0, text, 5) == 5 &&
	         std::strcmp(text, "mine") == 0,
	     0);
	// hey's file() is one with a capability, and not of a file that is not there.
	const std::vector<std::string> load{"x", "load", "with", "file(/work/kit/a.txt)"};
	const hey::Line line = hey::parse(load, hey::open_ref);
	entry_ref sent;
	OK(line.message.FindRef("refs", &sent));
	BFile opened(&sent, B_READ_ONLY);
	OK(opened.InitCheck());
	NEED(line.message.what == B_REFS_RECEIVED && read_all(opened) == "Fresh", 0);
	for (const char* const none : {"/work/kit/none", "/none/a", ""}) {
		NEED(hey::open_ref(none, sent) != B_OK, 0);
	}
	// An entry from a ref is that name alone.
	BEntry of(&ref);
	OK(of.InitCheck());
	NEED(of.Exists() && of.IsFile(), 0);
	// Where the name is, a ref does not say.
	BPath where;
	NEED(of.GetPath(&where) == B_NOT_ALLOWED && BPath(&ref).InitCheck() == B_NOT_ALLOWED, 0);
	char name[B_FILE_NAME_LENGTH];
	OK(of.GetName(name));
	NEED(std::strcmp(name, "a.txt") == 0, 0);
	BEntry parent;
	NEED(of.GetParent(&parent) == B_NOT_ALLOWED && of.Remove() == B_NOT_ALLOWED, 0);
	NEED(of.Rename("z") == B_NOT_ALLOWED, 0);
	entry_ref again;
	OK(of.GetRef(&again));
	NEED(again == ref && again.cap == ref.cap, 0);
	// The numbers and the name alone.
	const entry_ref bare(ref.device, ref.directory, "a.txt");
	NEED(BEntry(&bare).InitCheck() == B_NOT_ALLOWED &&
	         BFile(&bare, B_READ_ONLY).InitCheck() == B_NOT_ALLOWED,
	     0);
	NEED(BNode(&bare).InitCheck() == B_NOT_ALLOWED, 0);
	// A ref of a name that is not there yet makes the file, if it is asked to.
	entry_ref fresh;
	OK(BEntry("/work/kit/made-by-ref").GetRef(&fresh));
	NEED(BFile(&fresh, B_READ_WRITE).InitCheck() == B_ENTRY_NOT_FOUND, 0);
	BFile made(&fresh, B_READ_WRITE | B_CREATE_FILE);
	OK(made.InitCheck());
	NEED(made.Write("by ref", 6) == 6 && text_of("/work/kit/made-by-ref") == "by ref", 0);
	BFile emptied(&fresh, B_READ_WRITE | B_ERASE_FILE);
	off_t size = 1;
	OK(emptied.GetSize(&size));
	NEED(size == 0, size);

	node_ref nref;
	OK(file.GetNodeRef(&nref));
	OK(a.GetStat(&st));
	NEED(nref.cap != nullptr && nref.device == st.st_dev && nref.node == st.st_ino, nref.node);
	BNode by_node(&nref);
	OK(by_node.InitCheck());
	NEED(by_node == node, 0);
	const node_ref bare_node(nref.device, nref.node);
	NEED(BNode(&bare_node).InitCheck() == B_NOT_ALLOWED, 0);
	BDirectory kit(&nref);
	NEED(kit.InitCheck() == B_NOT_A_DIRECTORY, kit.InitCheck());
	OK(BDirectory("/work/kit").GetNodeRef(&nref));
	OK(kit.SetTo(&nref));
	NEED(kit.Contains("a.txt"), 0);
}

// ---- Every thread has its own message page, which the kit's calls go by ----

int32 reader(void* done)
{
	for (int i = 0; i < 200; i++) {
		NEED(text_of("/work/hello") == "hello from the test", i);
		BNode node("/work/kit/a.txt");
		char text[8] = {};
		NEED(node.ReadAttr("test:text", B_STRING_TYPE, 0, text, 5) == 5 &&
		         std::strcmp(text, "mine") == 0,
		     i);
	}
	*static_cast<int32*>(done) = 1;
	return 0;
}

void threads()
{
	int32 done[3] = {};
	thread_id ids[3];
	for (int i = 0; i < 3; i++) {
		ids[i] = spawn_thread(reader, "reader", B_NORMAL_PRIORITY, &done[i]);
		NEED(ids[i] > 0, ids[i]);
		OK(resume_thread(ids[i]));
	}
	BDirectory kit("/work/kit");
	for (int i = 0; i < 100; i++) {
		BFile file;
		OK(kit.CreateFile("busy", &file, false));
		NEED(file.Write("abc", 3) == 3, i);
		OK(BEntry(&kit, "busy").Remove());
	}
	for (int i = 0; i < 3; i++) {
		status_t result = -1;
		OK(wait_for_thread(ids[i], &result));
		NEED(result == 0 && done[i] == 1, i);
	}
}

// ---- Notices as messages (LLD-06.6 §4.2 to §4.4), and live queries ----

constexpr uint32 kMark = 'mark';

// A looper that keeps what the kit's thread posts to it. With `hold` it stops in its hook, as a
// program that does not read.
class Catcher final : public BLooper
{
  public:
	explicit Catcher(const char* name) : BLooper(name) { (void)Run(); }
	void MessageReceived(BMessage* message) override
	{
		while (__atomic_load_n(&hold, __ATOMIC_ACQUIRE) != 0) {
			snooze(2000);
		}
		lock_.Lock();
		got_.push_back(std::make_unique<BMessage>(*message));
		lock_.Unlock();
	}
	bool QuitRequested() override { return true; }
	// The next message, which is to come in twenty seconds.
	std::unique_ptr<BMessage> next(int line = __builtin_LINE())
	{
		for (const bigtime_t until = system_time() + 20'000'000;; snooze(1000)) {
			lock_.Lock();
			if (at_ < got_.size()) {
				std::unique_ptr<BMessage> m = std::move(got_[at_++]);
				lock_.Unlock();
				return m;
			}
			lock_.Unlock();
			if (system_time() >= until) {
				wrong("no message came", line, 0);
			}
		}
	}
	// The next with that opcode: for what comes beside it.
	std::unique_ptr<BMessage> next_with(int32 opcode, int line = __builtin_LINE())
	{
		for (;;) {
			std::unique_ptr<BMessage> m = next(line);
			if (m->GetInt32("opcode", -1) == opcode) {
				return m;
			}
		}
	}
	size_t count()
	{
		lock_.Lock();
		const size_t n = got_.size() - at_;
		lock_.Unlock();
		return n;
	}
	bool quiet(bigtime_t for_us)
	{
		snooze(for_us);
		return count() == 0;
	}
	uint32 hold = 0;

  private:
	BLocker lock_;
	std::vector<std::unique_ptr<BMessage>> got_;
	size_t at_ = 0;
};

ino_t ino_of(const BStatable& of)
{
	struct stat st; // NOLINT(cppcoreguidelines-pro-type-member-init): filled in
	OK(of.GetStat(&st));
	return st.st_ino;
}
bool is(const BMessage& m, uint32 what, int32 opcode, const char* name = nullptr)
{
	return m.what == what && m.GetInt32("opcode", -1) == opcode &&
	       (name == nullptr || std::strcmp(m.GetString("name", ""), name) == 0);
}

void monitor(Catcher& catcher)
{
	const BMessenger target(nullptr, &catcher);
	BDirectory kit("/work/kit"), watched;
	OK(kit.CreateDirectory("watched", &watched));
	node_ref dir_ref;
	OK(watched.GetNodeRef(&dir_ref));
	const auto device = int32(dir_ref.device);
	const auto dir = int64(dir_ref.node);
	OK(watch_node(&dir_ref, B_WATCH_DIRECTORY, target));

	// An entry is made, moved and removed (`notice.each`, as messages).
	BFile one;
	OK(watched.CreateFile("one", &one, true));
	std::unique_ptr<BMessage> m = catcher.next();
	NEED(is(*m, B_NODE_MONITOR, B_ENTRY_CREATED, "one"), m->GetInt32("opcode", -1));
	NEED(m->GetInt32("device", -1) == device && m->GetInt64("directory", -1) == dir, 0);
	NEED(m->GetInt64("node", -1) == int64(ino_of(one)) && m->HasInt64("be:txn"), 0);
	BEntry entry(&watched, "one");
	OK(entry.Rename("two"));
	m = catcher.next();
	NEED(is(*m, B_NODE_MONITOR, B_ENTRY_MOVED, "two"), m->GetInt32("opcode", -1));
	NEED(m->GetInt64("from directory", -1) == dir && m->GetInt64("to directory", -1) == dir, 0);
	NEED(m->GetInt64("node", -1) == int64(ino_of(one)), 0);

	// The file itself: its attributes and what stat() says.
	node_ref file_ref;
	OK(one.GetNodeRef(&file_ref));
	OK(watch_node(&file_ref, B_WATCH_STAT | B_WATCH_ATTR, target));
	NEED(one.WriteAttr("test:seen", B_STRING_TYPE, 0, "yes", 4) == 4, 0);
	m = catcher.next();
	NEED(is(*m, B_NODE_MONITOR, B_ATTR_CHANGED) && m->GetInt32("cause", -1) == B_ATTR_CREATED, 0);
	NEED(std::strcmp(m->GetString("attr", ""), "test:seen") == 0, 0);
	NEED(m->GetInt64("node", -1) == int64(file_ref.node) && m->GetInt32("device", -1) == device, 0);
	OK(one.SetPermissions(0600));
	// A new attribute changed the node's time of change too, which is told as well.
	do {
		m = catcher.next();
		NEED(is(*m, B_NODE_MONITOR, B_STAT_CHANGED), m->GetInt32("opcode", -1));
		NEED(m->GetInt64("node", -1) == int64(file_ref.node), 0);
	} while ((uint32(m->GetInt32("fields", 0)) & B_STAT_MODE) == 0);
	// The same node and target again: the flags are set anew, and stat is told no more.
	OK(watch_node(&file_ref, B_WATCH_ATTR, target));
	OK(one.SetPermissions(0644));
	OK(one.RemoveAttr("test:seen"));
	m = catcher.next();
	NEED(is(*m, B_NODE_MONITOR, B_ATTR_CHANGED) && m->GetInt32("cause", -1) == B_ATTR_REMOVED, 0);
	// This node alone is stopped; the directory's watch goes on.
	OK(watch_node(&file_ref, B_STOP_WATCHING, target));
	NEED(watch_node(&file_ref, B_STOP_WATCHING, target) == B_BAD_VALUE, 0);
	NEED(one.WriteAttr("test:unseen", B_STRING_TYPE, 0, "no", 3) == 3, 0);
	OK(entry.Remove());
	m = catcher.next();
	NEED(is(*m, B_NODE_MONITOR, B_ENTRY_REMOVED, "two"), m->GetInt32("opcode", -1));

	// The numbers alone grant no watch; nor is there one without a target.
	OK(watched.CreateDirectory("closed", nullptr));
	const node_ref bare(dir_ref.device, ino_t(ino_of(BDirectory(&watched, "closed"))));
	NEED(watch_node(&bare, B_WATCH_ALL, target) == B_NOT_ALLOWED, 0);
	// But this program has the node open: then they say which one is meant.
	OK(stop_watching(target));
	{
		const BDirectory open(&watched, "closed");
		OK(watch_node(&bare, B_WATCH_DIRECTORY, target));
	}
	(void)catcher.quiet(100'000); // the directory's own was told of "closed"
	while (catcher.count() != 0) {
		(void)catcher.next();
	}
	OK(BDirectory(&watched, "closed").CreateDirectory("in", nullptr));
	NEED(is(*catcher.next(), B_NODE_MONITOR, B_ENTRY_CREATED, "in"), 0);
	OK(stop_watching(target));
	NEED(watch_node(&dir_ref, B_WATCH_ALL, BMessenger()) == B_BAD_VALUE, 0);
	NEED(watch_node(nullptr, B_WATCH_NAME, target) == B_BAD_VALUE, 0);
	NEED(watch_node(&dir_ref, 0x8000, target) == B_BAD_VALUE, 0);
	NEED(stop_watching(BMessenger()) == B_BAD_VALUE, 0);
	NEED(watch_volume(-1, B_WATCH_NAME, target) == B_BAD_VALUE, 0);

	// `notice.stop`: nothing is posted after stop_watching() has returned. What was posted
	// before it is in the queue before the mark.
	for (int round = 0; round < 30; round++) {
		char name[32];
		(void)std::snprintf(name, sizeof name, "stop-%d", round);
		OK(watch_node(&dir_ref, B_WATCH_DIRECTORY, target));
		for (int i = 0; i < 4; i++) {
			OK(watched.CreateFile(name, nullptr, false));
			OK(BEntry(&watched, name).Remove());
		}
		OK(stop_watching(target));
		OK(catcher.PostMessage(kMark));
		OK(watched.CreateFile(name, nullptr, false));
		OK(BEntry(&watched, name).Remove());
		while (catcher.next()->what != kMark) {
		}
		NEED(catcher.quiet(round == 0 ? 200'000 : 2000), round);
	}
	NEED(stop_watching(target) == B_BAD_VALUE, 0); // it has none
}

// `notice.flood`: a target that does not read. Its looper fills to the kit's bound and no
// further; the other target is told all the while; and when it reads again it is told once
// that it missed something.
void flood(Catcher& catcher)
{
	Catcher& slow = *new Catcher("slow"); // its Quit() deletes it
	const BMessenger fast_target(nullptr, &catcher), slow_target(nullptr, &slow);
	BDirectory kit("/work/kit"), flooded, calm;
	OK(kit.CreateDirectory("flooded", &flooded));
	OK(kit.CreateDirectory("calm", &calm));
	node_ref flooded_ref, calm_ref;
	OK(flooded.GetNodeRef(&flooded_ref));
	OK(calm.GetNodeRef(&calm_ref));
	OK(watch_node(&flooded_ref, B_WATCH_DIRECTORY, slow_target));
	OK(watch_node(&calm_ref, B_WATCH_DIRECTORY, fast_target));
	__atomic_store_n(&slow.hold, 1U, __ATOMIC_RELEASE);
	for (int i = 0; i < 700; i++) { // 1,400 notices
		OK(flooded.CreateFile("f", nullptr, true));
		OK(BEntry(&flooded, "f").Remove());
		if (i % 100 == 0) {
			OK(calm.CreateFile("c", nullptr, true));
			NEED(is(*catcher.next(), B_NODE_MONITOR, B_ENTRY_CREATED, "c"), i);
			OK(BEntry(&calm, "c").Remove());
			NEED(is(*catcher.next(), B_NODE_MONITOR, B_ENTRY_REMOVED, "c"), i);
		}
	}
	NEED(slow.MessageQueue()->CountMessages() <= 1001, slow.MessageQueue()->CountMessages());
	__atomic_store_n(&slow.hold, 0U, __ATOMIC_RELEASE);
	// What it had, then the one word that something is missing, and then notices as before.
	int32 before = 0;
	std::unique_ptr<BMessage> m;
	for (;;) {
		m = slow.next();
		if (m->GetInt32("opcode", -1) == B_WATCH_OVERFLOW) {
			break;
		}
		before++;
	}
	NEED(before >= 900 && before < 1400, before);
	NEED(m->what == B_NODE_MONITOR && m->GetInt32("device", -1) == int32(flooded_ref.device), 0);
	OK(flooded.CreateFile("after", nullptr, true));
	NEED(is(*slow.next(), B_NODE_MONITOR, B_ENTRY_CREATED, "after"), 0);
	OK(stop_watching(slow_target));
	OK(stop_watching(fast_target));
	OK(slow.Lock() ? B_OK : B_ERROR);
	slow.Quit();
}

void queries(Catcher& catcher)
{
	// The predicate as text, from the calls of BeOS.
	BQuery text;
	OK(text.PushAttr("name"));
	OK(text.PushString("a*b\"c", true));
	OK(text.PushOp(B_CONTAINS));
	OK(text.PushAttr("size"));
	OK(text.PushUInt64(1000));
	OK(text.PushOp(B_GE));
	OK(text.PushOp(B_AND));
	OK(text.PushAttr("MAIL:when"));
	OK(text.PushDate("86400"));
	OK(text.PushOp(B_LT));
	OK(text.PushOp(B_NOT));
	OK(text.PushOp(B_OR));
	BString predicate;
	OK(text.GetPredicate(&predicate));
	NEED(predicate == "(((\"name\" ~= \"*a\\*b\\\"c*\") && (\"size\" >= 1000)) || !((\"MAIL:when\" "
	                  "< 86400)))",
	     predicate.Length());
	NEED(text.PredicateLength() == size_t(predicate.Length()) + 1, text.PredicateLength());
	char small[8];
	NEED(text.GetPredicate(small, sizeof small) == B_BAD_VALUE, 0);
	BQuery bad;
	OK(bad.PushAttr("name"));
	NEED(bad.PushOp(B_EQ) == B_BAD_VALUE && bad.GetPredicate(&predicate) == B_BAD_VALUE, 0);
	NEED(bad.Fetch() == B_BAD_VALUE, 0);
	OK(bad.Clear());
	NEED(bad.Fetch() == B_NO_INIT && bad.PushDate("some day") == B_BAD_VALUE, 0);

	BDirectory kit("/work/kit"), asked;
	OK(kit.CreateDirectory("asked", &asked));
	const int32 rank = 3, other = 4;
	for (int i = 0; i < 40; i++) {
		char name[32];
		(void)std::snprintf(name, sizeof name, "item-%02d", i);
		BFile file;
		OK(asked.CreateFile(name, &file, true));
		NEED(file.WriteAttr("test:rank", B_INT32_TYPE, 0, i % 4 == 0 ? &rank : &other, 4) == 4, i);
		NEED(file.Write(name, std::strlen(name)) == ssize_t(std::strlen(name)), i);
	}
	// A date in words stays in the predicate, and is a number when it is asked.
	BQuery dated;
	OK(dated.SetDirectory(&asked));
	OK(dated.PushAttr("last_modified"));
	OK(dated.PushDate("yesterday"));
	OK(dated.PushOp(B_GE));
	OK(dated.GetPredicate(&predicate));
	NEED(predicate == "(\"last_modified\" >= %yesterday%)", predicate.Length());
	OK(dated.Fetch());
	int32 recent = 0;
	for (entry_ref each; dated.GetNextRef(&each) == B_OK;) {
		recent++;
	}
	NEED(recent == 40, recent);
	BQuery later;
	OK(later.SetDirectory(&asked));
	// A server that was never told the time begins in 2027, whatever this program's clock says.
	OK(later.SetPredicate("last_modified >= %2040-01-01 12:00%"));
	OK(later.Fetch());
	entry_ref nothing;
	NEED(later.GetNextRef(&nothing) == B_ENTRY_NOT_FOUND, 0);
	// One that was read to its end gives its place back: a session has 32.
	for (int32 i = 0; i < 40; i++) {
		BQuery again;
		OK(again.SetDirectory(&asked));
		OK(again.SetPredicate("last_modified >= %2040-01-01 12:00%"));
		const status_t fetched = again.Fetch();
		NEED(fetched == B_OK, i);
		NEED(again.GetNextRef(&nothing) == B_ENTRY_NOT_FOUND, i);
	}
	// No index has the attribute: the query walks, and says so before it does.
	BQuery scan;
	OK(scan.SetDirectory(&asked));
	OK(scan.PushAttr("test:rank"));
	OK(scan.PushInt32(3));
	OK(scan.PushOp(B_EQ));
	NEED(scan.Fetch() == B_BAD_VALUE && scan.Fault() != 0, scan.Fault());
	OK(scan.SetFlags(B_QUERY_SCAN));
	OK(scan.Fetch());
	NEED(scan.PushAttr("more") == B_NOT_ALLOWED && scan.Fetch() == B_NOT_ALLOWED, 0);
	struct stat st; // NOLINT(cppcoreguidelines-pro-type-member-init): filled in
	OK(asked.GetStat(&st));
	NEED(scan.TargetDevice() == dev_t(st.st_dev), scan.TargetDevice());
	std::set<std::string> found;
	entry_ref ref;
	for (;;) {
		const status_t s = scan.GetNextRef(&ref);
		if (s == B_ENTRY_NOT_FOUND) {
			break;
		}
		OK(s);
		// Each has what opens it, and no more than that.
		NEED(ref.cap != nullptr && ino_t(ref.directory) == ino_of(asked), 0);
		BFile file(&ref, B_READ_ONLY);
		OK(file.InitCheck());
		NEED(read_all(file) == ref.name && found.insert(ref.name).second, found.size());
	}
	NEED(found.size() == 10 && found.contains("item-00") && found.contains("item-36"),
	     found.size());
	NEED(scan.GetNextRef(&ref) == B_ENTRY_NOT_FOUND && scan.Rewind() == B_NOT_SUPPORTED, 0);
	// A text that is wrong: what, and where.
	BQuery wrong_text;
	OK(wrong_text.SetDirectory(&asked));
	OK(wrong_text.SetPredicate("name == a || (size > 3"));
	NEED(wrong_text.Fetch() == B_BAD_VALUE && wrong_text.Fault() == 5 &&
	         wrong_text.FaultPlace() == 22,
	     wrong_text.FaultPlace());
	// By the volume: beneath its root, so the directory's files are among what is found.
	BVolume volume;
	OK(asked.GetVolume(&volume));
	BQuery whole;
	OK(whole.SetVolume(&volume));
	OK(whole.SetPredicate("name == \"item-1*\""));
	OK(whole.Fetch());
	BEntry entry;
	int32 count = 0;
	while (whole.GetNextEntry(&entry) == B_OK) {
		NEED(entry.IsFile(), count);
		count++;
	}
	NEED(count == 10, count);

	// A live one: what the answer has, and then what changes, each once.
	const BMessenger target(nullptr, &catcher);
	BQuery live;
	OK(live.SetDirectory(&asked));
	OK(live.SetPredicate("test:rank == 3"));
	OK(live.SetTarget(target));
	NEED(live.IsLive(), 0);
	OK(live.SetFlags(B_LIVE_QUERY | B_QUERY_SCAN));
	OK(live.Fetch());
	count = 0;
	while (live.GetNextRef(&ref) == B_OK) {
		count++;
	}
	NEED(count == 10 && catcher.quiet(100'000), count);
	BFile made;
	OK(asked.CreateFile("new", &made, true));
	NEED(made.Write("fresh", 5) == 5, 0);
	NEED(made.WriteAttr("test:rank", B_INT32_TYPE, 0, &rank, 4) == 4, 0);
	std::unique_ptr<BMessage> m = catcher.next();
	NEED(is(*m, B_QUERY_UPDATE, B_ENTRY_CREATED, "new"), m->GetInt32("opcode", -1));
	NEED(m->GetInt64("directory", -1) == int64(ino_of(asked)) &&
	         m->GetInt64("node", -1) == int64(ino_of(made)),
	     0);
	entry_ref told;
	OK(m->FindRef("ref", &told));
	NEED(told.cap != nullptr && std::strcmp(told.name, "new") == 0, 0);
	BFile by_ref(&told, B_READ_ONLY);
	OK(by_ref.InitCheck());
	NEED(read_all(by_ref) == "fresh", 0);
	NEED(made.WriteAttr("test:rank", B_INT32_TYPE, 0, &other, 4) == 4, 0);
	m = catcher.next();
	NEED(is(*m, B_QUERY_UPDATE, B_ENTRY_REMOVED, "new"), m->GetInt32("opcode", -1));
	// The query's end is the end of its messages.
	OK(live.Clear());
	NEED(made.WriteAttr("test:rank", B_INT32_TYPE, 0, &rank, 4) == 4, 0);
	NEED(catcher.quiet(100'000), catcher.count());
}

// ---- The system's volumes, a volume's indexes, a node's type ----

void volumes()
{
	const dev_t work = dev_for_path("/work/kit");
	NEED(int32(work) > 0 && dev_for_path("/work") == work && int32(dev_for_path("/work/none")) < 0,
	     work);
	// Each volume once, and the one with /work among them.
	std::set<dev_t> seen;
	int32 pos = 0;
	for (dev_t dev = next_dev(&pos); int32(dev) >= 0; dev = next_dev(&pos)) {
		NEED(seen.insert(dev).second, dev);
	}
	NEED(seen.contains(work) && seen.size() >= 3 && int32(next_dev(&pos)) < 0, seen.size());
	fs_info info;
	OK(fs_stat_dev(work, &info));
	NEED(info.dev == work && std::strcmp(info.fsh_name, "kfs") == 0, 0);
	NEED((info.flags & (B_FS_HAS_ATTR | B_FS_HAS_QUERY | B_FS_IS_PERSISTENT)) ==
	         (B_FS_HAS_ATTR | B_FS_HAS_QUERY | B_FS_IS_PERSISTENT),
	     info.flags);
	NEED(info.block_size > 0 && info.total_blocks > info.free_blocks && info.free_blocks > 0, 0);
	NEED(fs_stat_dev(0, &info) == B_BAD_VALUE && fs_stat_dev(9999, &info) != B_OK, 0);
	BVolumeRoster roster;
	BVolume volume;
	std::set<dev_t> by_roster;
	while (roster.GetNextVolume(&volume) == B_OK) {
		NEED(by_roster.insert(volume.Device()).second && seen.contains(volume.Device()), 0);
	}
	NEED(by_roster.contains(work) && roster.GetNextVolume(&volume) == B_BAD_VALUE,
	     by_roster.size());
	roster.Rewind();
	OK(roster.GetNextVolume(&volume));
	NEED(volume.Device() == *by_roster.begin(), volume.Device());
	OK(roster.GetBootVolume(&volume));
	NEED(volume.Device() == dev_for_path("/system"), volume.Device());

	// An index: made, listed, used by a query without a walk, and removed.
	NEED(fs_create_index(work, "test:size", B_INT32_TYPE, 1) == B_BAD_VALUE, 0);
	NEED(fs_create_index(work, "", B_INT32_TYPE, 0) == B_BAD_VALUE, 0);
	OK(fs_create_index(work, "test:size", B_INT32_TYPE, 0));
	NEED(fs_create_index(work, "test:size", B_INT32_TYPE, 0) == B_FILE_EXISTS, 0);
	BDirectory kit("/work/kit"), sized;
	OK(kit.CreateDirectory("sized", &sized));
	for (int32 i = 0; i < 12; i++) {
		BFile file;
		OK(sized.CreateFile(("s" + std::to_string(i)).c_str(), &file, true));
		NEED(file.WriteAttr("test:size", B_INT32_TYPE, 0, &i, 4) == 4, i);
	}
	index_info index;
	for (const bigtime_t until = system_time() + 20'000'000;; snooze(10'000)) {
		OK(fs_stat_index(work, "test:size", &index));
		if (index.size == 12) {
			break;
		}
		NEED(system_time() < until, index.size);
	}
	NEED(index.type == B_INT32_TYPE, index.type);
	NEED(fs_stat_index(work, "test:none", &index) == B_ENTRY_NOT_FOUND, 0);
	std::set<std::string> indexes;
	char name[B_ATTR_NAME_LENGTH + 1];
	uint64 cookie = 0;
	while (fs_next_index(work, &cookie, name) == B_OK) {
		NEED(indexes.insert(name).second, indexes.size());
	}
	NEED(indexes.contains("test:size") && indexes.contains("name"), indexes.size());
	BQuery query;
	OK(query.SetDirectory(&sized));
	OK(query.SetPredicate("test:size >= 8"));
	// No B_QUERY_SCAN: the index answers it, once it is built.
	for (const bigtime_t until = system_time() + 20'000'000;; snooze(10'000)) {
		const status_t fetched = query.Fetch();
		if (fetched != B_BUSY) {
			OK(fetched);
			break;
		}
		NEED(system_time() < until, 0);
	}
	int32 count = 0;
	entry_ref ref;
	while (query.GetNextRef(&ref) == B_OK) {
		count++;
	}
	NEED(count == 4, count);
	OK(fs_remove_index(work, "test:size"));
	NEED(fs_remove_index(work, "test:size") == B_ENTRY_NOT_FOUND, 0);

	// A node's type is an attribute, and only a type is taken for one.
	BFile typed;
	OK(sized.CreateFile("typed", &typed, true));
	BNodeInfo of(&typed);
	OK(of.InitCheck());
	char type[B_MIME_TYPE_LENGTH];
	NEED(of.GetType(type) == B_ENTRY_NOT_FOUND, 0);
	OK(of.SetType("text/x-kaos-test"));
	OK(of.GetType(type));
	NEED(std::strcmp(type, "text/x-kaos-test") == 0, 0);
	attr_info attr{};
	OK(typed.GetAttrInfo("BEOS:TYPE", &attr));
	NEED(attr.type == B_MIME_STRING_TYPE && attr.size == 17, attr.size);
	NEED(of.SetType("no type") == B_BAD_VALUE && of.SetType("a/b/c") == B_BAD_VALUE, 0);
	NEED(of.SetType("") == B_BAD_VALUE && of.SetType("/b") == B_BAD_VALUE, 0);
	NEED(typed.WriteAttr("BEOS:TYPE", B_STRING_TYPE, 0, "text/plain", 11) == 11, 0);
	NEED(of.GetType(type) == B_BAD_VALUE, 0); // another kind of value
	OK(of.SetPreferredApp("application/x-vnd.kaos-test"));
	OK(of.GetPreferredApp(type));
	NEED(std::strcmp(type, "application/x-vnd.kaos-test") == 0, 0);
	OK(of.SetType(nullptr));
	OK(of.SetType(nullptr));
	NEED(of.GetType(type) == B_ENTRY_NOT_FOUND, 0);
	BNodeInfo none;
	NEED(none.InitCheck() == B_NO_INIT && none.GetType(type) == B_NO_INIT, 0);
}

#if !defined(__KAOS__) // libbe does not export it: cp and mv come with P2.attrarchive
// `copy.check` (LLD-06.9 §8): what a copy to a volume without attributes would lose. The target
// is the vfs's own volume of `/`, which has none.
void copy_check()
{
	BDirectory kit("/work/kit"), from, inner;
	OK(kit.CreateDirectory("from", &from));
	OK(from.CreateDirectory("inner", &inner));
	const auto put = [](BNode& node, const char* name, type_code type, const char* value) {
		const size_t size = std::strlen(value) + 1;
		NEED(node.WriteAttr(name, type, 0, value, size) == ssize_t(size), size);
	};
	BFile plain, typed, tracked, rich;
	OK(from.CreateFile("plain", &plain, true));
	OK(from.CreateFile("typed.txt", &typed, true));
	put(typed, "BEOS:TYPE", B_MIME_STRING_TYPE, "text/plain");
	OK(from.CreateFile("tracked", &tracked, true));
	put(tracked, "_trk/pinfo", B_RAW_TYPE, "icon place");
	OK(inner.CreateFile("rich", &rich, true));
	put(rich, "META:title", B_STRING_TYPE, "a title");
	put(rich, "BEOS:TYPE", B_MIME_STRING_TYPE, "text/x-other");
	put(inner, "test:of-a-directory", B_STRING_TYPE, "x");
	OK(from.CreateSymLink("loop", "/work/kit/from", nullptr)); // it is not followed

	std::vector<entry_ref> sources(1);
	OK(get_ref_for_path("/work/kit/from", sources.data()));
	const BDirectory bare("/");
	OK(bare.InitCheck());

	// As the registrar will be: it knows a type by the name's end.
	struct Guide final : BPrivate::CopyProgress {
		int32 left = 1000;
		bool go_on(const BPrivate::CopyReport&) override { return --left > 0; }
		bool guessed(const char* name, BNode&, const char* type) override
		{
#if defined(KAOS_STORAGE_FLAW_TYPE_COUNTS)
			(void)name, (void)type;
			return false; // the control: a type that the registrar knows counts as lost
#else
			const size_t size = std::strlen(name);
			return size > 4 && std::strcmp(name + size - 4, ".txt") == 0 &&
			       std::strcmp(type, "text/plain") == 0;
#endif
		}
	};
	Guide guide;
	BPrivate::CopyReport report;
	OK(BPrivate::check_copy(sources, bare, &report, &guide));
	NEED(!report.target_has_attributes && report.files == 7 && report.unread == 0, report.files);
	NEED(report.lossy == 2 && report.first.size() == 2, report.lossy);
	NEED(report.bytes == 8 + 13 + 2, report.bytes);
	for (const BPrivate::LossyFile& file : report.first) {
		if (std::strcmp(file.ref.name, "rich") == 0) {
			NEED(file.lost.size() == 2, file.lost.size());
			BNode again(&file.ref); // the ref opens it
			OK(again.InitCheck());
		} else {
			NEED(std::strcmp(file.ref.name, "inner") == 0 && file.lost.size() == 1, 0);
			NEED(file.lost[0].name == "test:of-a-directory" && file.lost[0].size == 2 &&
			         file.lost[0].type == B_STRING_TYPE,
			     0);
		}
	}
	// Without a registrar to ask, each type counts.
	OK(BPrivate::check_copy(sources, bare, &report));
	NEED(report.lossy == 3, report.lossy);
	// Stopped after three files.
	guide.left = 3;
	NEED(BPrivate::check_copy(sources, bare, &report, &guide) == B_CANCELED, 0);
	NEED(report.files == 3, report.files);
	// A target that has attributes: nothing is read.
	OK(BPrivate::check_copy(sources, kit, &report));
	NEED(report.target_has_attributes && report.files == 0, report.files);
	NEED(BPrivate::check_copy(sources, BDirectory(), &report) != B_OK, 0);
}

// `notice.restart` in the kit: the server ends at a walk to `die!` (the tests' build of it). The
// kit's thread makes the ring anew and the watches again, and says that something may be missing.
void restart()
{
	wait_work();
	Catcher& catcher = *new Catcher("catcher");
	const BMessenger target(nullptr, &catcher);
	BDirectory work("/work"), again;
	OK(work.CreateDirectory("again", &again));
	node_ref ref;
	OK(again.GetNodeRef(&ref));
	OK(watch_node(&ref, B_WATCH_DIRECTORY, target));
	for (int round = 0; round < 2; round++) {
		const std::string name = "f" + std::to_string(round);
		BFile file;
		OK(again.CreateFile(name.c_str(), &file, true));
		// What no sync has seen goes with the server: the directory too.
		for (const bigtime_t until = system_time() + 20'000'000; file.Sync() != B_OK;
		     snooze(20'000)) {
			NEED(system_time() < until, round);
		}
		NEED(is(*catcher.next(), B_NODE_MONITOR, B_ENTRY_CREATED, name.c_str()), round);
		NEED(!BEntry("/work/die!").Exists(), round);
		std::unique_ptr<BMessage> m = catcher.next();
		NEED(is(*m, B_NODE_MONITOR, B_WATCH_OVERFLOW) &&
		         m->GetInt32("device", -1) == int32(ref.device),
		     round);
	}
	// The directory that was open is open still, and is watched as before.
	for (const bigtime_t until = system_time() + 20'000'000;; snooze(20'000)) {
		if (again.CreateFile("last", nullptr, true) == B_OK) {
			break;
		}
		NEED(system_time() < until, 0);
	}
	NEED(is(*catcher.next(), B_NODE_MONITOR, B_ENTRY_CREATED, "last"), 0);
	OK(stop_watching(target));
	OK(catcher.Lock() ? B_OK : B_ERROR);
	catcher.Quit();
}
#endif

// What the test looks for on the disk after the system was turned off: no sync has seen it.
void last()
{
	std::string text;
	for (int i = 0; i < 400; i++) {
		text += "written by the Storage Kit\n";
	}
	BFile file("/work/kit/last", B_WRITE_ONLY | B_CREATE_FILE | B_FAIL_IF_EXISTS);
	OK(file.InitCheck());
	NEED(file.Write(text.data(), text.size()) == ssize_t(text.size()), 0);
}

#if !defined(__KAOS__)
// `watch_volume()`: the volume goes, although a file of it is open, and comes back. No call of the
// kit does that yet, so the test asks the vfs itself.
void mounts()
{
	const auto call = [](kaos_handle_t to, uint64 tag, uint32 n) {
		return kaos_syscall_short(KAOS_SYS_IPC_CALL, to, tag, kaos_meta(n, 0), 0, 0);
	};
	uint64* const words = kaos::service::me().words;
	const kaos_handle_t vfs = kaos::service::self().startup.slot(KAOS_SLOT_VFS);
	const dev_t work = dev_for_path("/work");
	uint64 disk = 0;
	for (uint64 cursor = 0; disk == 0;) {
		words[0] = cursor;
		const kaos_sysret r = call(vfs, KAOS_VFS_DISKS, 1);
		NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_DONE, r.r1);
		if (words[9] == uint64(work)) {
			disk = words[1] | (words[2] & 0xFFFFFFFF) << 32;
		}
		cursor = words[0];
		NEED(disk != 0 || cursor != 0, 0);
	}
	Catcher& catcher = *new Catcher("mounts"); // its Quit() deletes it
	const BMessenger target(nullptr, &catcher);
	OK(watch_volume(-1, B_WATCH_MOUNT, target));
	const BFile held("/work/kit/last", B_READ_ONLY);
	OK(held.InitCheck());
	words[0] = uint64(work);
	words[1] = 1; // even if it is in use
	kaos_sysret r = call(vfs, KAOS_VFS_UNMOUNT, 2);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_DONE, r.r1);
	std::unique_ptr<BMessage> m = catcher.next();
	NEED(is(*m, B_NODE_MONITOR, B_DEVICE_UNMOUNTED), m->GetInt32("opcode", -1));
	NEED(m->GetInt32("device", -1) == int32(work) && !m->GetBool("lost", true), 0);
	words[0] = disk;
	r = call(vfs, KAOS_VFS_MOUNT, 1);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_DONE, r.r1);
	m = catcher.next();
	NEED(is(*m, B_NODE_MONITOR, B_DEVICE_MOUNTED, "work"), m->GetInt32("opcode", -1));
	const int32 made = m->GetInt32("new device", -1);
	NEED(made > 0 && made != int32(work) && m->HasInt32("device") && m->HasInt64("directory"),
	     made);
	OK(stop_watching(target));
	NEED(catcher.quiet(50'000), catcher.count());
	wait_work();
	NEED(int32(dev_for_path("/work")) == made, made);
	NEED(!text_of("/work/kit/last").empty(), 0);
	OK(catcher.Lock() ? B_OK : B_ERROR);
	catcher.Quit();
}
#endif

void storage_kit()
{
	wait_work();
	paths();
	files();
	attributes();
	stats();
	entries();
	links();
	refs();
	threads();
	Catcher& catcher = *new Catcher("catcher"); // its Quit() deletes it
	monitor(catcher);
	flood(catcher);
	queries(catcher);
	volumes();
#if !defined(__KAOS__)
	copy_check();
#endif
	OK(catcher.Lock() ? B_OK : B_ERROR);
	catcher.Quit();
	last();
#if !defined(__KAOS__)
	mounts();
#endif
}

} // namespace

#if defined(__KAOS__)
// NOLINTNEXTLINE(bugprone-exception-escape): then the test is over
int main()
{
	storage_kit();
	say("scenario storage-kit: ok");
	return 0;
}
#else
int kaos::service::service_main()
{
	kernel_kit_begin(reinterpret_cast<uint64>(me().words), self().startup.slot(KAOS_SLOT_DOMAIN),
	                 self().support);
	for (uint32_t i = 1; i < self().startup.header().argc; i++) {
		const std::string a(self().startup.argument(i));
		if (a == "run=storage-kit") {
			storage_kit();
			say("scenario storage-kit: ok");
		} else if (a == "run=storage-kit-restart") {
			restart();
			say("scenario storage-kit-restart: ok");
		}
	}
	ready();
	wait_for_stop(nullptr);
	return 0;
}
#endif
