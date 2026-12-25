// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Who runs (LLD-03.4 §4.2, §4.4, §3.5): launches that wait for each other, what a program may say
// that it is, and the file that a new registrar begins with. It makes no kernel call and sends
// nothing: each operation says what is to be done, and the caller does it without the lock.
#pragma once

#include <Entry.h>
#include <Message.h>
#include <Messenger.h>
#include <functional>
#include <kaos/abi/types.h>
#include <list>
#include <string>
#include <string_view>
#include <vector>

namespace kaos::registrar {

inline constexpr uint32 kLaunchMask = 3, kSingle = 0, kMultiple = 1, kExclusive = 2;
inline constexpr uint32 kBackground = 4, kArgvOnly = 8, kTrustedTool = 0x100, kService = 0x200;
inline constexpr size_t kQueueMax = 256; // messages for one that has not registered yet

struct Exe { // a file, whatever its name
	int64 volume = 0, inode = 0;
	explicit operator bool() const { return inode != 0; }
	friend bool operator==(const Exe&, const Exe&) = default;
};

enum class State : uint8 {
	Launching, // no team yet
	Started,   // its team runs, and it has not registered
	Running,
	Ended, // its children still have its badge
};

using Launched = std::function<void(status_t status, int64 team, bool running)>;

struct Entry {
	uint64 id = 0; // the registrar's own, never used twice
	State state = State::Launching;
	kaos_koid_t team = 0, thread = 0;
	std::string signature; // what it says
	std::string folder;    // its policy record's: that is who it is
	Exe exe;
	entry_ref ref; // shown to others without its capability
	std::string path;
	uint8 digest[32]{};
	uint32 flags = 0;
	bool found = false;   // it is what its signature means to others
	bool spawned = false; // not by the registrar: it holds no Domain of it
	std::vector<std::string> grants;
	std::vector<std::string> file_types; // that its executable says it opens, checked
	int32 rt_share = 0;
	int64 launched = 0; // µs
	BMessenger messenger;
	BMessenger leash; // only kept: that it is let go tells the program that the registrar died

	std::vector<BMessage> queue; // for it, in order
	std::vector<Launched> waiting;

	bool alive() const { return state != State::Ended; }
	bool tool() const { return (flags & kTrustedTool) != 0; }
	bool confined() const { return (flags & (kTrustedTool | kService)) == 0; }
};

class Roster
{
  public:
	// ---- A launch ----
	struct Wanted {
		std::string signature, folder;
		bool found = false;
		Exe exe;
		entry_ref ref;
		std::string path;
		uint32 flags = 0;
		std::vector<BMessage> messages; // argv first
		Launched answer;
		kaos_koid_t from = 0; // the team that asks
	};
	struct Begun {
		uint64 id = 0; // the new entry's; 0: another one stands for it
		// That one is running: the messages are the caller's to send there, and the answer to
		// give. Else both wait in its entry.
		bool running = false;
		kaos_koid_t team = 0;
		BMessenger to;
		std::vector<BMessage> messages;
		Launched answer;
		status_t status = B_OK; // B_ALREADY_RUNNING, or why nothing was sent
	};
	Begun begin(Wanted&& wanted, int64 now);
	// Step 4: the manifest said more than the file's attributes. Another entry may stand for this
	// one now; then this one is gone, and what waited in it waits there, or comes back.
	std::vector<Begun> refine(uint64 id, const std::string& signature, const std::string& folder,
	                          bool found, uint32 flags);
	// Its team is there. The answers to give.
	std::vector<Launched> started(uint64 id, kaos_koid_t team, kaos_koid_t thread);
	std::vector<Launched> failed(uint64 id);
	// No REGISTER in time: whoever wrote to it is not kept waiting.
	void drop_queue(uint64 id);

	// ---- What a team says ----
	struct Registering {
		std::string signature;
		uint32 flags = 0;
		BMessenger messenger, leash;
		kaos_koid_t team = 0, thread = 0; // the kernel's word, by the thread's handle
		kaos_koid_t badge = 0;            // whose badge the message came on
	};
	struct Registered {
		status_t status = B_OK;
		uint64 id = 0;
		kaos_koid_t other = 0; // with B_ALREADY_RUNNING
		bool fresh = false;    // it was not registered before: tell the watchers
		bool spawned = false;  // it needs a badge of its own
		std::vector<BMessage> queue;
	};
	Registered enroll(Registering&& who, int64 now);
	// Without windows and without a messenger, but its team goes on.
	bool unregister(kaos_koid_t team);
	// `children`: some may still have its badge, so its class and grants stay.
	std::vector<Launched> ended(kaos_koid_t team, bool children, int64 now);
	// Nobody has its badge any more.
	void forget(kaos_koid_t team);
	// Entries of ended teams that nobody asked about since `before`.
	void sweep(int64 before);

	// ---- Questions ----
	const Entry* by_id(uint64 id) const;
	const Entry* by_team(kaos_koid_t team) const; // an ended one too
	// The program that `signature` means: a spawned child of a confined one is not found, nor one
	// that uses another's name.
	const Entry* by_signature(std::string_view signature) const;
	const Entry* by_exe(const Exe& exe) const;
	std::vector<const Entry*> all() const;  // that are alive and have a team, oldest first
	void used(kaos_koid_t team, int64 now); // see sweep()
	int32 rt_given() const;                 // the sum of the real-time shares

	// Whom a shutdown asks next (§4.9): applications, those in the background, Tracker and Deskbar;
	// the newest first. 0: nobody is left. `but`: who asked for it.
	uint64 next_to_quit(const std::vector<uint64>& asked, kaos_koid_t but) const;

	// ---- §3.5 ----
	status_t to(BMessage& file, const uint8 (&boot)[16]) const;
	// False: it is another boot's, or damaged; the roster is empty.
	bool from(const BMessage& file, const uint8 (&boot)[16]);
	std::vector<kaos_koid_t> kept() const; // the teams of the file, ended ones too
	Entry* change(uint64 id);
	uint64 add(Entry&& entry); // a service of the volume, which init watches

  private:
	Entry* find(kaos_koid_t team);
	// The one that a launch must not start a second time.
	Entry* stands_for(const std::string& signature, const std::string& folder, bool found,
	                  const Exe& exe, uint32 flags, uint64 but);
	static bool same_program(const Entry& e, const std::string& signature,
	                         const std::string& folder, bool found);
	static Begun join(Entry& there, std::vector<BMessage>&& messages, Launched&& answer,
	                  kaos_koid_t from);

	std::list<Entry> entries_; // pointers stay good
	uint64 next_ = 1;
};

} // namespace kaos::registrar
