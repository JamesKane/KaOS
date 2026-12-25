// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// One message that a server has received: what came, and the one answer to it. The words are those
// of the receiving thread's page, so the answer is written over the request.
#pragma once

#include <kaos/abi/kinds.h>
#include <kaos/abi/structs.h>
#include <kaos/service/call.hpp>

namespace kaos::service {

class Ask
{
  public:
	Ask(uint64_t* page, const kaos_sysret& r, uint64_t refusal)
	    : words(page), tag(r.r1), badge(r.r3), count(kaos_meta_words(r.r2)),
	      caps(kaos_meta_recv_caps(r.r2)), kernel(kaos_meta_from_kernel(r.r2) != 0), token_(r.r4),
	      reply_(refusal)
	{
		for (uint32_t i = 0; i < caps; i++) {
			got[i] = words[count - caps + i];
		}
	}
	// One whose token was taken: it is answered now, and its words are not here any more.
	Ask(uint64_t* page, uint64_t token, uint64_t asked, uint64_t by, uint64_t refusal)
	    : words(page), tag(asked), badge(by), count(0), caps(0), kernel(false), token_(token),
	      reply_(refusal)
	{
	}
	~Ask()
	{
		if (token_ != 0) {
			(void)kcall(KAOS_SYS_IPC_REPLY, token_, reply_, kaos_meta(words_, caps_));
		}
		for (kaos_handle_t& h : mine_) {
			close(h);
		}
		for (kaos_handle_t& h : got) {
			close(h);
		}
	}
	Ask(const Ask&) = delete;
	Ask& operator=(const Ask&) = delete;

	void answer(uint64_t with, uint32_t n = 0)
	{
		reply_ = with;
		words_ = n;
	}
	// `h`, which is this request's own, goes behind `n` words.
	void give(uint64_t with, kaos_handle_t h, uint32_t n)
	{
		words_ = n;
		caps_ = 0;
		reply_ = with;
		also(h);
	}
	// One more behind it: three at most.
	void also(kaos_handle_t h)
	{
		mine_[caps_++] = h;
		words[words_++] = h;
	}
	// Somebody else answers.
	uint64_t take_token()
	{
		const uint64_t t = token_;
		token_ = 0;
		return t;
	}
	// The proof of a koid: a Domain with that one, and `rights` at least.
	bool proves(kaos_koid_t koid, uint32_t rights) const
	{
		kaos_cap_info i{};
		return caps == 1 &&
		       kcall(KAOS_SYS_CAP_INFO, got[0], reinterpret_cast<uint64_t>(&i)).status == KAOS_OK &&
		       i.kind == KAOS_KIND_DOMAIN && i.koid == koid && (i.rights & rights) == rights;
	}

	uint64_t* const words;
	const uint64_t tag, badge;
	const uint32_t count, caps;
	const bool kernel;
	kaos_handle_t got[KAOS_META_CAPS_MASK]{};

  private:
	uint64_t token_, reply_;
	uint32_t words_ = 0, caps_ = 0;
	kaos_handle_t mine_[KAOS_META_CAPS_MASK]{};
};

inline bool domain_lives(kaos_handle_t domain)
{
	kaos_domain_info i{};
	return kcall(KAOS_SYS_DOMAIN_INFO, domain, reinterpret_cast<uint64_t>(&i)).status == KAOS_OK &&
	       i.state == KAOS_DOMAIN_LIVE;
}

} // namespace kaos::service
