// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a program asks for, who it is, and what it gets (LLD-03.5): the rules alone. Nothing here
// reads a file, asks the user or keeps a clock, so every rule is tested as a table. The caller has
// the lock (§7).
#pragma once

#include <Message.h>
#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace kaos::policy {

inline constexpr size_t kManifestMax = size_t{64} * 1024;
inline constexpr int32 kNeedsMax = 64;
inline constexpr size_t kWhyMax = 200;
inline constexpr int32 kRtShareMax = 250'000; // parts per million of one core
inline constexpr uint32 kManifestWhat = 'KMAN', kPolicyWhat = 'KPOL';

// §3.2, in its order. The three with a parameter are last.
enum class Grant : uint8 {
	Home,
	Documents,
	Desktop,
	Downloads,
	Pictures,
	Music,
	Video,
	Apps,
	NetClient,
	NetLocal,
	NetListenAny,
	NetRaw,
	NetAdmin,
	MediaPlayback,
	MediaCapture,
	InputMonitor,
	InputSynthesize,
	ScreenCapture,
	ClipboardRead,
	Realtime,
	Jit,
	ScriptAny,
	LaunchAny,
	TrustedTool,
	SystemPower, // SystemPower to SystemWrite: §4.4's table
	SystemWindows,
	SystemAllRefs,
	SystemMime,
	SystemPolicy,
	SystemDebug,
	SystemPanel,
	SystemWrite,
	NetListen, // a port
	Script,    // a signature
	Launch,    // a signature
};

struct Need {
	Grant grant = Grant::Home;
	std::string text; // as §3.2 spells it: the key of its answer
	std::string why;  // the program's own words
};

// False: not an entry of §3.2.
bool parse_need(std::string_view text, Need& out);

// Lower case, or empty if it cannot be a directory's name (§4.2).
std::string checked_signature(std::string_view signature);

struct Manifest {
	std::string signature; // checked
	std::string name;
	uint32 flags = 0;
	std::vector<Need> needs;
	std::vector<std::string> unknown; // for the log
	int32 rt_share = 0;
	bool background = false;
};

// False: it does not parse, and `out` is a program's without needs.
bool parse(const BMessage& message, Manifest& out);
bool parse(const void* flat, size_t size, Manifest& out);

enum class Place : uint8 { System = 1, Apps = 2, Elsewhere = 3 };
enum class Answer : uint8 { Ask = 0, Allow = 1, Deny = 2 };
using Digest = std::array<uint8, 32>;

struct Program {
	std::string signature; // checked; empty: it has none
	Place place = Place::Elsewhere;
	std::string path;
	Digest digest{};
};

struct Record {
	struct Given {
		std::string need;
		Answer answer = Answer::Ask;
		int64 when = 0; // UTC seconds; 0: no clock yet
	};
	Program program;
	std::string folder;
	std::vector<Given> answers;

	Answer answer(std::string_view need) const;
	void set(std::string_view need, Answer answer, int64 when); // Ask: forgets it
};

struct Policy {
	std::vector<Record> records;
	std::vector<std::string> retired; // folders of programs that were forgotten: nobody gets them

	status_t to(BMessage& message) const;
	// False: it cannot be read, and *this is empty.
	bool from(const BMessage& message);
	void forget(size_t record);
};

// §4.2.
struct Identity {
	enum class What : uint8 {
		Same,
		Updated,  // the installer put another file there: store its digest
		Changed,  // anybody could have written it: its answers do not count
		New,      // no record yet
		Impostor, // none, and it uses the name of `other`
	};
	static constexpr size_t kNone = ~size_t{0};
	What what = What::New;
	size_t record = kNone, other = kNone;
};
// `there`: whether a record's program still exists; it is asked about few.
Identity identify(const Policy& policy, const Program& program,
                  const std::function<bool(const Record&)>& there);

// The settings directory of a program that has no record, or gets a new one.
std::string new_folder(const Policy& policy, const Program& program, uint64 random);

// §4.3.
class Grants
{
  public:
	bool has(Grant g) const { return (bits_ >> unsigned(g) & 1) != 0; }
	bool may_script(std::string_view signature) const;
	bool may_launch(std::string_view signature) const; // with arguments (§4.6)
	bool may_listen(uint16 port) const;
	// A file need, or the class that has all of them.
	bool trusted() const { return has(Grant::TrustedTool); }
	void add(const Need& need);
	const std::vector<std::string>& texts() const { return texts_; } // for the roster's file

	int32 rt_share = 0;       // with Realtime
	int32 memory_percent = 0; // the user's (§4.8); 0: the class's

  private:
	uint64 bits_ = 0;
	std::vector<std::string> texts_;
};

struct Decision {
	Grants granted;
	std::vector<Need> asks;
	std::vector<std::string> refused; // system needs from outside /system, for the log
};
// `record`: the program's, if its answers count; else null.
Decision decide(const Manifest& manifest, Place place, const Record* record);

} // namespace kaos::policy
