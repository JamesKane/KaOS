// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The volume with the system (LLD-06.2 §4.11): which one it is, the wait for it, and `/system`
// from the boot image when it does not come.
#include "vfs.hpp"

#include <array>
#include <cstdlib>
#include <cstring>
#include <kaos/fdt/fdt.hpp>
#include <kaos/fs/session.hpp>
#include <kaos/fsserver/service.hpp>
#include <memory>

namespace kaos::vfs {

using service::kcall;
using service::self;

namespace {

// What the volume with the system gives to `/`, where it has them (HLD-06 §4.2). The first
// must be there.
constexpr const char* kSystemDirs[] = {"system", "home", "apps", "var"};

uint64_t now()
{
	return service::now(*self().support);
}

int digit(char c)
{
	return c >= '0' && c <= '9'   ? c - '0'
	       : c >= 'a' && c <= 'f' ? c - 'a' + 10
	       : c >= 'A' && c <= 'F' ? c - 'A' + 10
	                              : -1;
}

// 32 hexadecimal digits, with `-` anywhere between them.
bool uuid_of(std::string_view text, uint8_t out[16])
{
	uint32_t digits = 0;
	for (const char c : text) {
		const int d = digit(c);
		if (c == '-') {
			continue;
		}
		if (d < 0 || digits == 32) {
			return false;
		}
		const auto nibble = uint8_t(d);
		out[digits / 2] =
		    digits % 2 == 0 ? uint8_t(nibble << 4U) : uint8_t(out[digits / 2] | nibble);
		digits++;
	}
	return digits == 32;
}

// The value of `key` in a line of words; `found` says whether the word is there.
std::string_view value_of(std::string_view line, std::string_view key, bool& found)
{
	for (size_t at = 0; at < line.size();) {
		const size_t end = std::min(line.find(' ', at), line.size());
		const std::string_view word = line.substr(at, end - at);
		if (word.substr(0, key.size()) == key) {
			found = true;
			return word.substr(key.size());
		}
		at = end + 1;
	}
	return {};
}

} // namespace

// `root=` of the vfs's own arguments, else `kaos.root=` of the kernel's command line, which a
// vfs with the grant `devicetree` sees. A vfs that is shown neither waits for nothing.
void Vfs::root_wanted()
{
	std::string word;
	bool told = false, line_seen = false;
	const auto& startup = self().startup;
	for (uint32_t i = 1; i < startup.header().argc; i++) {
		const std::string_view a = startup.argument(i);
		if (a.substr(0, 5) == "root=") {
			word = a.substr(5);
			told = true;
		} else if (a.substr(0, 10) == "boot-wait=") { // ms; a test does not wait 30 s
			root_wait_ = uint64_t(std::strtoull(a.data() + 10, nullptr, 10)) * 1'000'000;
		}
	}
	const kaos_handle_t tree = self().named("devicetree");
	kaos_cap_info i{};
	if (!told && tree != 0 &&
	    kcall(KAOS_SYS_CAP_INFO, tree, reinterpret_cast<uint64_t>(&i)).status == KAOS_OK) {
		const kaos_handle_t domain = startup.slot(KAOS_SLOT_DOMAIN);
		const uint64_t at = kcall(KAOS_SYS_VM_MAP, domain, tree, 0, i.aux0, 0, KAOS_PROT_READ).r1;
		fdt::Blob blob;
		uint32_t chosen = 0;
		fdt::Prop args;
		if (at != 0 && fdt::Blob::open({reinterpret_cast<const uint8_t*>(at), i.aux0 * 4096},
		                               blob) == fdt::Error::Ok) {
			line_seen = true;
			if (blob.by_path("/chosen", chosen) == fdt::Error::Ok &&
			    blob.prop(chosen, "bootargs", args) == fdt::Error::Ok && args.len != 0) {
				word = value_of({reinterpret_cast<const char*>(args.data), args.len - 1},
				                "kaos.root=", told);
			}
		}
		if (at != 0) {
			(void)kcall(KAOS_SYS_VM_UNMAP, domain, at, i.aux0);
		}
	}
	// `flag`, or a command line that has no word about it: the volume that says so.
	const bool flag = told ? word == "flag" || word.empty() : line_seen;
	if (flag) {
		root_want_ = RootWant::Flag;
	} else if (told && word != "none") {
		if (uuid_of(word, root_uuid_)) {
			root_want_ = RootWant::Uuid;
		} else {
			say(3, "kaos.root=" + word + " is no UUID: /system is the boot image's");
		}
	}
}

// Is this volume, which its server has just mounted, the one with the system?
bool Vfs::is_root(const Remote& r) const
{
#if defined(KAOS_VFS_FLAW_ANY_ROOT)
	return r.id != 0;
#else
	if (root_want_ == RootWant::Flag) {
		return (r.label.flags & 1U) != 0; // the superblock's SYSTEM
	}
	// The volume's UUID, or the partition's, which a GPT keeps with three fields turned round.
	const uint8_t* const u = parts_[r.part].unique;
	const uint8_t turned[16] = {u[3], u[2], u[1],  u[0],  u[5],  u[4],  u[7],  u[6],
	                            u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]};
	return std::memcmp(r.label.uuid, root_uuid_, 16) == 0 ||
	       std::memcmp(turned, root_uuid_, 16) == 0;
#endif
}

// A volume was mounted. If it is the one that is waited for, a worker asks its server for the
// directories, and `/system` is then its own.
void Vfs::root_candidate(Remote& r)
{
	if (system_there_ || root_want_ == RootWant::None || root_volume_ != 0 || r.not_root ||
	    !is_root(r)) {
		return;
	}
	root_volume_ = r.id;
	const uint32_t id = r.id;
	const kaos_handle_t master = copy_of(r.master);
	post([this, id, master](const Caller& me) {
		constexpr uint32_t kDirs = sizeof kSystemDirs / sizeof kSystemDirs[0];
		const auto inos = std::make_shared<std::array<uint64_t, kDirs>>();
		kaos_handle_t to = master;
		const auto call = [&](uint64_t tag, uint32_t words) -> kaos_handle_t {
			const kaos_sysret s = kaos_syscall_short(KAOS_SYS_IPC_CALL, to, tag,
			                                         kaos_meta(words, 0), now() + kCallTime, 0);
			return s.status == KAOS_OK && s.r1 == KAOS_FS_DONE && kaos_meta_recv_caps(s.r2) == 1
			           ? me.words[kaos_meta_words(s.r2) - 1]
					   : 0;
		};
		me.words[0] = fsserver::kSessionSystem;
		me.words[1] = 0;
		const kaos_handle_t badge = call(KAOS_FS_SESSION, 2);
		me.words[0] = kAll;
		me.words[1] = me.words[2] = 0;
		kaos_handle_t root = badge != 0 ? call(KAOS_FS_ROOT, 3) : 0;
		service::close(to);
		if (root != 0) {
			fs::Session session(badge); // it closes the badge
			const auto walked = std::make_unique<fs::Walked>();
			if (session.redeem(me, root, 1, KAOS_FS_READ, false, nullptr) == 0) {
				for (uint32_t n = 0; n < kDirs; n++) {
					if (session.walk(me, 1, kSystemDirs[n], 2, KAOS_FS_READ, 0, 0, 0, *walked) ==
					        0 &&
					    walked->result == KAOS_FS_WALKED_DONE) {
						const bool dir = (walked->info.mode & KAOS_MODE_TYPE) == KAOS_MODE_DIR;
						(*inos)[n] = dir ? walked->info.ino : 0;
						(void)session.close(me, 2);
					}
				}
			}
			service::close(root);
		} else {
			kaos_handle_t mine = badge;
			service::close(mine);
		}
		result([this, id, inos] {
			Remote* const r = remote(id);
			root_volume_ = 0;
			if (system_there_ || r == nullptr || r->state == Remote::State::Gone || r->mount == 0) {
				return;
			}
			if ((*inos)[0] == 0 || !mount(kSystemDirs[0], id, (*inos)[0], kAll)) {
				r->not_root = true;
				return say(3, "volume " + std::to_string(id) +
				                  " was to be the one with the system, and has no /system");
			}
			for (uint32_t n = 1; n < kDirs; n++) {
				if ((*inos)[n] != 0) {
					(void)mount(kSystemDirs[n], id, (*inos)[n], kAll);
				}
			}
			root_volume_ = id;
			say(5, "/system is of volume " + std::to_string(id) + ", " + r->name);
			system_is_there();
		});
	});
}

// Nothing is waited for, or nothing came: `/system` is the boot image's directory of that name
// (LLD-06.7 §4), and there is no `/home`.
void Vfs::system_from_boot(const char* why)
{
	Ino system = 0;
	if (!boot_volume_) {
		say(3, "the boot image is no volume: there is no /system");
	} else if (boot_.lookup(boot_.root(), "system", system).done() &&
	           mount("system", KAOS_VOLUME_BOOTFS, system, kAll)) {
		// When a volume was waited for, the console says it too: errors go there.
		say(root_by_ != 0 ? 3 : 5, std::string("/system is the boot image: ") + why);
	}
	system_is_there();
}

// `init` may be told that the vfs is ready.
void Vfs::system_is_there()
{
	system_there_ = true;
	root_by_ = root_say_at_ = 0;
	(void)kcall(KAOS_SYS_SIGNAL_RAISE, started_, 1);
}

// The wait begins: when the vfs has started.
void Vfs::root_wait()
{
	if (root_want_ == RootWant::None || !can_launch_) {
		return system_from_boot("no volume of a disk is mounted");
	}
	root_by_ = now() + root_wait_;
	root_say_at_ = now() + std::min(root_wait_, 5 * kSecond);
}

void Vfs::root_timers(uint64_t t)
{
	if (system_there_) {
		return;
	}
	if (root_by_ != 0 && t >= root_by_) {
		return system_from_boot("the volume with the system did not come");
	}
	if (root_say_at_ != 0 && t >= root_say_at_) {
		root_say_at_ = 0;
		say(4, "waiting for the volume with the system");
	}
}

} // namespace kaos::vfs
