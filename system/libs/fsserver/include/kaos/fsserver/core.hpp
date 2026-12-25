// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The part of a file system server that is the same for all of them (LLD-06.2 §4, §5.2): sessions,
// fids, rights, floors, exports and locks, over a Volume. It makes no system call: the transport
// reads a call or a ring's slot, copies what a place names, asks here, and sends the answer. So a
// test asks here directly.
//
// Every call reads first and changes last: if the volume says Miss, nothing has happened, and the
// same call is asked again. One caller at a time.
#pragma once

#include <kaos/fsserver/volume.hpp>
#include <kaos/query/query.hpp>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace kaos::fsserver {

// Badges on the server's endpoint: the vfs's master, a session, an export.
inline constexpr uint64_t kSessionBadge = uint64_t{1} << 61, kExportBadge = uint64_t{1} << 62;
inline constexpr uint64_t kLost = ~uint64_t{0};
// A fid with a mapping that can be written: what the mapping stores, nobody tells the fid. For the
// next server it is newer than all that is durable.
inline constexpr uint64_t kStores = kLost - 1;
// SESSION's flags to a server: more than BY_ID, because an export's floor hangs on SYSTEM.
inline constexpr uint32_t kSessionById = 1 << 0, kSessionSystem = 1 << 1;
inline constexpr size_t kStateBytes =
    sizeof(kaos_fs_state_header) + KAOS_FS_SESSIONS * sizeof(kaos_fs_state_session) +
    KAOS_FS_FIDS * sizeof(kaos_fs_state_fid) + KAOS_FS_EXPORTS * sizeof(kaos_fs_state_export) +
    size_t{KAOS_FS_STATE_NAMES} * KAOS_FS_STATE_NAME_SIZE;

struct Request {
	uint64_t badge = 0, tag = 0;
	std::span<const uint64_t> words; // words 0 to 3; one that did not come is 0
	std::span<const uint8_t> text;   // what word 4, the place, names
	// The capability that came along, if it is a badge of this server's endpoint.
	bool own_badge = false;
	uint64_t given = 0;
	uint64_t word(size_t i) const { return i < words.size() ? words[i] : 0; }
};

struct Answer {
	uint64_t tag = KAOS_FS_DONE;
	uint64_t words[4]{};
	uint32_t count = 0;
	std::vector<uint8_t> bytes; // behind the words: node info, text
	uint64_t mint = 0;          // a badge of the endpoint with this value goes along
	uint64_t give = 0;          // a handle of the volume's goes along, and is the client's then
	bool miss = false;          // ask again when the volume's blocks have come
	bool wait = false;          // ask again when a lock was let go (unlocks() changed)
};

struct Done { // of a ring's request
	kaos_fs_completion completion{};
	bool miss = false;
};

class Core final : private Volume::Observer
{
  public:
	// `state`: kStateBytes that outlive this server; all 0 the first time.
	Core(Volume& volume, std::span<uint8_t> state, uint32_t volume_id);
	~Core();
	Core(const Core&) = delete;
	Core& operator=(const Core&) = delete;

	// After the volume is mounted, before the first call: what the state memory says is kept if it
	// can be, and a fid that wrote in a transaction which is not there is LOST (§4.12).
	void adopt();

	Answer call(const Request& r);
	// A slot that the transport has copied out. `from`: the client's area; `to`: the server's.
	Done ring(uint64_t badge, const kaos_fs_request& q, std::span<const uint8_t> from,
	          std::span<uint8_t> to);
	// The last handle of a badge has closed.
	void badge_gone(uint64_t value);

	// What a fid of that session is, for a call of the program's own (the vfs's DEVICE).
	bool peek(uint64_t badge, uint64_t fid, Ino& node, uint32_t& rights);
	uint64_t unlocks() const { return unlocks_; }
	// STOP was answered with DONE: the volume is synced, and its server may end.
	bool stopped() const { return stopped_; }
	// How many fids others than `koid` have, and the koids of the first three of these.
	uint32_t fids_of_others(uint64_t koid, uint64_t (*users)[3] = nullptr) const;
	uint32_t sessions() const { return sessions_used_; }
	uint32_t exports() const { return exports_used_; }
	kaos_fs_state_header& header() { return *header_; }
	// 32 bytes that nobody else knows, for the tokens of queries (LLD-06.5 §3.2). A server gives
	// new ones at each start: its queries do not outlive it.
	void set_secret(std::span<const uint8_t> secret);
	uint32_t queries() const { return uint32_t(queries_.size()); }

	// Notices (LLD-06.6). The transport maps the two regions of a session's ring: `mine` is the
	// server's, which is formatted here, `peer` the client's page.
	bool notices_open(uint64_t badge, std::byte* mine, size_t mine_size, const std::byte* peer,
	                  size_t peer_size, size_t slots);
	void notices_close(uint64_t badge);
	// The time, in ns: before a call, and when next_tick() has come (0: nothing waits).
	void tick(uint64_t now);
	uint64_t next_tick() const;
	// The sessions whose readers are to be woken; asked after each call and tick.
	std::vector<uint64_t> take_bells();
	uint32_t watches() const;

  private:
	struct Session {
		std::vector<uint32_t> fids; // by number: the record's place + 1
		uint32_t used = 0, exports = 0;
	};
	struct Locks {
		std::vector<uint32_t> shared;     // fid records
		uint32_t exclusive = 0, node = 0; // a record's place + 1
	};
	// A query that a session has open (LLD-06.5 §4.6): the plan, and how far the answer is.
	struct Query {
		uint32_t session = 0, rights = 0;
		uint64_t number = 0, id = 0, cookie = 0;
		Ino directory = 0;
		bool live = false, end = false;
		query::Predicate predicate;
		query::Plan plan;
		size_t branch = 0;
		std::string key;              // the last one that an index gave
		Ino node = 0;                 // a scan's last one
		std::vector<uint8_t> pending; // records that were made and not taken yet
	};
	struct Changed;
	using Entries = std::vector<std::pair<Ino, std::string>>; // directories and names
	using Edges = std::vector<std::pair<uint64_t, bool>>;     // was it beneath the query's?
	struct Notices;
	using Fid = kaos_fs_state_fid;
	using Export = kaos_fs_state_export;
	struct Walked;

	// Tables.
	kaos_fs_state_session* session_of(uint64_t badge, uint32_t& index);
	Fid* fid(uint32_t session, uint64_t number);
	Fid* new_fid(uint32_t session, uint64_t number, Ino node, Ino floor, uint32_t rights,
	             int32_t& status);
	void close_fid(uint32_t session, uint32_t number);
	Export* export_of(uint64_t value);
	Export* new_export(uint32_t session, int32_t& status);
	void drop_export(Export& e);
	std::string_view name_of(const Export& e) const;
	void keep(Ino node);
	void let_go(Ino node);
	uint32_t place(const Fid& f) const { return uint32_t(&f - fids_); }

	// Checks.
	static int32_t name_status(std::string_view name);
	Step beneath(Ino node, Ino floor, bool& yes);
	bool node_locked(Ino node, const Fid& by) const;
	static bool grows(uint32_t source, uint32_t target);

	// Calls.
	Step walk(uint32_t session, const Request& r, Answer& a);
	Step walk_path(const Fid& start, std::string path, uint32_t flags, uint32_t links, Walked& w);
	Step stat(Ino node, uint32_t rights, kaos_node_info& out);
	Step call_fid(uint32_t session, const kaos_fs_state_session& s, const Request& r, Answer& a);
	Step call_master(const Request& r, Answer& a);
	Step rename(uint32_t session, const Request& r);
	Step remove(uint32_t session, const Request& r);
	Step link(uint32_t session, const Request& r);
	Step export_fid(uint32_t session, const kaos_fs_state_session& s, const Request& r, Answer& a);
	Step redeem(uint32_t session, const Request& r, Answer& a);
	Step describe(const Request& r, Answer& a, bool floor_too);
	Step path(const Fid& f, Answer& a);
	Step lock(uint32_t session, const Request& r, Answer& a);
	void unlock(const Fid& f);
	Step index_call(uint32_t session, const Request& r, Answer& a);
	Step tend_call(uint32_t session, const Request& r, Answer& a);
	Step query(uint32_t session, const Request& r, Answer& a);
	Step query_next(uint32_t session, const Request& r, Answer& a);
	Step query_step(Query& q);
	Step query_judge(const Query& q, size_t branch, Ino node, Ino directory,
	                 const std::string& name, bool& yes, uint8_t& type);
	Step query_beneath(const Query& q, Ino directory, bool& yes);
	Step redeem_token(uint32_t session, const Request& r, Answer& a);
	Query* query_of(uint32_t session, uint64_t number);
	void end_queries(uint32_t session);
	uint64_t token(const Query& q, Ino node) const;
	void make_notices();
	void made_entry(Ino directory, std::string_view name, Ino node);
	void end_notices(uint32_t session);
	void put(uint32_t session, const kaos_fs_notice& notice, std::string_view name);
	Step watch(uint32_t session, const Request& r);
	Step unwatch(uint32_t session, const Request& r, Answer& a);
	void note_entry(uint8_t opcode, Ino directory, std::string_view name, Ino node, Ino to = 0);
	void note_gone(Ino node);
	void note_stat(Ino node, uint32_t fields, bool writing);
	void note_attr(Ino node, std::string_view attribute, uint32_t cause, uint32_t type);
	void note_closed(Ino node);
	Step attr_there(Ino node, std::string_view name, bool& there);
	void send_stats(Ino only, uint64_t until);
	bool notices_ready(uint32_t session) const;
	void live_count(int by);
	Query* live_query(uint64_t id);
	Step live_judge(const Query& q, Ino node, Ino directory, const std::string& name, bool& yes);
	Step live_names(Ino node, Entries& out);
	Step live_before(Ino node);
	void live_new(Ino node);
	void live_roll();
	void live_drop();
	void live_tell(Ino node, const Changed& c,
	               const std::vector<std::pair<uint64_t, Entries>>& has);
	void live_send();
	Step live_step(bool& more);
	Step live_edge_before(Edges& below, Ino node, Ino from);
	void live_edge_after(const Edges& below, Ino to);
	void live_removed(Ino node);
	Step storing(Ino node, const std::function<Step()>& change) override;
	int32_t lost(Fid& f);
	void wrote(Fid& f);

	Volume& volume_;
	uint32_t volume_id_;
	kaos_fs_state_header* header_;
	kaos_fs_state_session* sessions_;
	Fid* fids_;
	Export* exports_;
	uint8_t* names_;
	std::vector<Session> live_;
	std::vector<uint32_t> free_fids_, free_exports_, free_names_;
	std::unordered_map<Ino, uint32_t> kept_;    // fids and node exports of a node
	std::unordered_map<Ino, uint64_t> covered_; // the mount's id
	std::unordered_map<Ino, Locks> locks_;
	uint32_t sessions_used_ = 0, exports_used_ = 0;
	uint64_t unlocks_ = 0;
	bool stopped_ = false;
	std::vector<std::unique_ptr<Query>> queries_;
	std::unordered_map<Ino, bool> beneath_memory_;
	uint64_t query_serial_ = 0;
	uint8_t secret_[32]{};
	query::Fault fault_{}; // of the text of the QUERY that is being answered
	std::unique_ptr<Notices> notices_;
};

} // namespace kaos::fsserver
