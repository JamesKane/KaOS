// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the tests of messages between teams say to their program, and the calls that it makes to the
// test, which introduces the teams to each other as the registrar will (LLD-04.2 §8).
#pragma once

#include <cstdint>

namespace messages {

enum Part : std::uint64_t { // its first start word; the second is its argument
	kAskServer,
	kAskClient, // 1: on a connection
	kOrderServer,
	kOrderClient,
	kWordsServer,
	kWordsClient, // 1: stays, but lets go of the messenger
	kHung,        // takes calls and never answers
	kHungClient,
	kQuickServer,
	kDeafAsker, // asks, and reads nothing
	kFuzzServer,
	kFuzzSender,
	kFuzzEnd, // when so many senders have done
	kFuzzReceiver,
	kFuzzClient,
	kCapsServer,
	kCapsClient,
	kCapsFiller,
	kFullServer,
	kFullClient, // 1: few large messages
	kManyServer,
	kManyClient,
	kGrantServer,
	kGrantClient,
	kDeathServer,
	kDeathClient,
	kScriptServer,
	kScriptClient,
};

enum Call : std::uint64_t {
	kPut = 1,    // word 0: the key; a badge
	kGet = 2,    // word 0: the key. Answered when it is there
	kFailed = 3, // the others may go too
	kForget = 4, // word 0: the key. The test keeps its badge no longer
};

} // namespace messages
