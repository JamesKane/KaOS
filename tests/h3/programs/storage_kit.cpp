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

#include <Directory.h>
#include <Entry.h>
#include <File.h>
#include <Node.h>
#include <OS.h>
#include <Path.h>
#include <String.h>
#include <SymLink.h>
#include <TypeConstants.h>
#include <Volume.h>
#include <cstdio>
#include <cstring>
#include <fs_attr.h>
#include <set>
#include <string>
#include <vector>

#if !defined(__KAOS__)
namespace BPrivate {

kaos_handle_t storage_vfs()
{
	return kaos::service::self().startup.slot(KAOS_SLOT_VFS);
}
const kaos_support_page* storage_support()
{
	return kaos::service::self().support;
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
	// No working directory: a relative path names nothing.
	NEED(BPath("work/x").InitCheck() == B_BAD_VALUE, 0);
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
	NEED(BFile("kit/a.txt", B_READ_ONLY).InitCheck() == B_BAD_VALUE, 0);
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
	         create_directory("p", 0755) == B_BAD_VALUE,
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
	NEED(BEntry("relative").InitCheck() == B_BAD_VALUE, 0);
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
	last();
}

} // namespace

#if defined(__KAOS__)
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
		}
	}
	ready();
	wait_for_stop(nullptr);
	return 0;
}
#endif
