// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A disk whose blocks are in a file of the host (LLD-12.2 §4.9), behind the block protocol
// (LLD-05.5). It has a cache that a loss of power takes, and no write that goes past it. The words
// of the property `fake` in its devicetree node:
//
//   file=<n>   the file, by its place in the test's Options::files; 0 if it is not said
//   cuts=<n>   start k of the first n has its power cut in the middle of its k-th command that
//              changes something. For each block of which the cache has what no flush had to save,
//              the file then has any of its contents since: by chance, the same at each run.
//   cut=<n>    the first start, and only that, has its power cut at its n-th such command.
//   kept=1     the cut takes the driver alone: the cache is kept, and the driver says so.
//
// What the cache loses is each block's own matter, so writes are torn and out of order, as a disk's
// are. A flush saves only the writes whose end was told before it began.
#include <cstdlib>
#include <kaos/driver/block_server.hpp>
#include <kaos/driver/run.hpp>
#include <kaos/syshost/host_io.h>

using namespace kaos::driver;

namespace {

using P = SysPlatform;
constexpr uint32_t kBlock = 512, kMost = 128, kSlots = 64;

class FakeBlock final : public BlockDevice
{
  public:
	static Status stop_device(Device<P>&) { return Status::Ok; }
	Status attach(Device<P>& d);
	void detach(Device<P>&) {}
	static uint8_t access(uint64_t tag) { return BlockServer::access(tag); }
	void serve(kaos::service::Ask& ask, Client& c) { server_.serve(ask, c); }
	void closed(Client& c) { server_.closed(c); }
	void badge_gone(uint64_t badge) { server_.badge_gone(badge); }
	BlockServer& generic() { return server_; }

	BlockInfo info() override
	{
		return {.blocks = blocks_,
		        .block_size = kBlock,
		        .physical_size = kBlock,
		        .atomic_blocks = 1,
		        .transfer_blocks = kMost,
		        .flags = uint32_t{KAOS_BLOCK_CACHE} |
		                 (kept_ != 0 ? uint32_t{KAOS_BLOCK_CACHE_KEPT} : 0U),
		        .discard_blocks = 1};
	}
	bool room() override { return used_ < kSlots; }
	Status start(const BlockWork& w, const Loan<P>* data) override;
	void kick() override
	{
		if (used_ != 0) { // else it would wake itself for ever
			(void)kaos::service::kcall(KAOS_SYS_SIGNAL_RAISE, signal_, uint64_t{1});
		}
	}
	Status restart() override
	{
		used_ = 0;
		return Status::Ok;
	}

  private:
	// What a block was given and no flush has saved, the newest first.
	struct Version {
		Version* older;
		uint32_t command;
		bool told; // that its write is over
		std::byte bytes[kBlock];
	};
	struct Over {
		uint32_t token, command, status;
		uint64_t first, blocks; // of a write
	};

	bool word(kstd::StrView name, uint64_t& value) const;
	void put(uint64_t block, const std::byte* bytes);
	bool save(uint64_t block, const Version& v);
	bool flush();
	[[noreturn]] void cut();
	void finish();

	Device<P>* d_ = nullptr;
	BlockServer server_;
	kaos_handle_t signal_ = 0;
	uint64_t file_ = 0, blocks_ = 0, cut_at_ = 0, kept_ = 0;
	Version** cache_ = nullptr; // by block
	Over over_[kSlots]{};
	uint32_t used_ = 0, command_ = 0;
	std::byte buffer_[kMost * kBlock]{};
};

bool FakeBlock::word(kstd::StrView name, uint64_t& value) const
{
	kaos::fdt::Prop p;
	if (d_->tree().prop(d_->instances()[0].tree_offset, "fake", p) != kaos::fdt::Error::Ok) {
		return false;
	}
	kstd::StrView s;
	for (uint32_t at = 0; kaos::fdt::next_string(p, at, s);) {
		if (s.size() > name.size() && s.starts_with(name)) {
			value = 0;
			for (const char c : s.substr(name.size())) {
				value = value * 10 + static_cast<uint64_t>(c - '0');
			}
			return true;
		}
	}
	return false;
}

Status FakeBlock::attach(Device<P>& d)
{
	d_ = &d;
	uint64_t cuts = 0;
	(void)word("file=", file_);
	(void)word("cuts=", cuts);
	const int64_t size = kaos_host_file_size(static_cast<uint32_t>(file_));
	if (size < kBlock) {
		return Status::NotFound;
	}
	blocks_ = static_cast<uint64_t>(size) / kBlock;
	cache_ = static_cast<Version**>(calloc(blocks_, sizeof(Version*)));
	signal_ = kaos::service::kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	if (cache_ == nullptr || signal_ == 0) {
		return Status::NoMemory;
	}
	const uint32_t start = d.header().start_number;
	cut_at_ = start <= cuts ? start : 0;
	if (uint64_t at = 0; start == 1 && word("cut=", at)) {
		cut_at_ = at;
	}
	(void)word("kept=", kept_);
	Status s = d.loop.on_signal(signal_, 1, [this](uint64_t) { finish(); });
	s = s == Status::Ok ? server_.open(d, *this) : s;
	if (s != Status::Ok) {
		return s;
	}
	return d
	    .publish({.device_class = KAOS_DEVICE_BLOCK,
	              .index = 0,
	              .access = KAOS_ACCESS_ALL,
	              .leaf = "",
	              .vendor = "KaOS",
	              .model = "Fake Disk",
	              .serial = {}})
	    .status;
}

// It is done now, and told later: the last first.
Status FakeBlock::start(const BlockWork& w, const Loan<P>* data)
{
	const bool changes = w.op != KAOS_BLOCK_READ;
	command_ += changes ? 1 : 0;
	const size_t size = size_t{w.blocks} * kBlock;
	bool good = w.blocks <= kMost && (w.op == KAOS_BLOCK_FLUSH || w.first + w.blocks <= blocks_);
	if (good && w.op == KAOS_BLOCK_WRITE) {
		size_t at = 0;
		data->runs([&](uint64_t from, size_t n) {
			good = kaos_host_dma_read(from, buffer_ + at, n) == static_cast<int64_t>(n) && good;
			at += n;
		});
		for (uint32_t b = 0; good && b < w.blocks; b++) {
			put(w.first + b, buffer_ + size_t{b} * kBlock);
		}
	}
	if (changes && cut_at_ != 0 && command_ == cut_at_) {
		cut();
	}
	if (good && w.op == KAOS_BLOCK_READ) {
		good = kaos_host_file_read(static_cast<uint32_t>(file_), w.first * kBlock, buffer_, size) ==
		       static_cast<int64_t>(size);
		for (uint32_t b = 0; good && b < w.blocks; b++) {
			if (const Version* const v = cache_[w.first + b]; v != nullptr) {
				__builtin_memcpy(buffer_ + size_t{b} * kBlock, v->bytes, kBlock);
			}
		}
		size_t at = 0;
		data->runs([&](uint64_t to, size_t n) {
			good = good && kaos_host_dma_write(to, buffer_ + at, n) == static_cast<int64_t>(n);
			at += n;
		});
	} else if (good && w.op == KAOS_BLOCK_FLUSH) {
		good = flush();
	} else if (w.op != KAOS_BLOCK_WRITE) {
		return Status::Unsupported;
	}
	over_[used_++] = {.token = w.token,
	                  .command = w.op == KAOS_BLOCK_WRITE ? command_ : 0,
	                  .status = good ? uint32_t{KAOS_DEV_DONE} : uint32_t{KAOS_DEV_IO_ERROR},
	                  .first = w.first,
	                  .blocks = good && w.op == KAOS_BLOCK_WRITE ? w.blocks : 0U};
	return Status::Ok;
}

void FakeBlock::put(uint64_t block, const std::byte* bytes)
{
	auto* const v = static_cast<Version*>(malloc(sizeof(Version)));
	wrong(v == nullptr);
	v->older = cache_[block];
	v->command = command_;
	v->told = false;
	__builtin_memcpy(v->bytes, bytes, kBlock);
	cache_[block] = v;
}
bool FakeBlock::save(uint64_t block, const Version& v)
{
	return kaos_host_file_write(static_cast<uint32_t>(file_), block * kBlock, v.bytes, kBlock) ==
	       kBlock;
}

bool FakeBlock::flush()
{
#ifdef KAOS_FAKE_FLAW_NO_FLUSH
	return true;
#endif
	bool good = true;
	for (uint64_t b = 0; b < blocks_; b++) {
		Version** at = &cache_[b];
		while (*at != nullptr && !(*at)->told) {
			at = &(*at)->older;
		}
		if (*at != nullptr) {
			good = save(b, **at) && good;
		}
		for (Version* v = std::exchange(*at, nullptr); v != nullptr;) {
			free(std::exchange(v, v->older));
		}
	}
	return good;
}

void FakeBlock::cut()
{
	uint64_t chance = 0x9E37'79B9'7F4A'7C15 * cut_at_;
	for (uint64_t b = 0; b < blocks_; b++) {
		uint64_t n = 1; // the one that is in the file
		for (const Version* v = cache_[b]; v != nullptr; v = v->older) {
			n++;
		}
		chance = chance * 6'364'136'223'846'793'005 + 1'442'695'040'888'963'407;
		uint64_t which = kept_ != 0 ? 0 : (chance >> 33) % n;
		for (const Version* v = cache_[b]; v != nullptr; v = v->older) {
			if (which-- == 0) {
				(void)save(b, *v);
				break;
			}
		}
	}
	(void)kaos_syscall(KAOS_SYS_DOMAIN_KILL, kaos::service::self().startup.slot(KAOS_SLOT_DOMAIN),
	                   9, 0, 0, 0, 0);
	__builtin_trap();
}

void FakeBlock::finish()
{
	while (used_ != 0) {
		const Over o = over_[--used_];
		for (uint64_t b = o.first; b < o.first + o.blocks; b++) {
			for (Version* v = cache_[b]; v != nullptr; v = v->older) {
				v->told = v->told || v->command == o.command;
			}
		}
		server_.done(o.token, o.status);
	}
	server_.pump();
}

} // namespace

int kaos::service::service_main()
{
	return kaos::driver::run<FakeBlock>();
}
