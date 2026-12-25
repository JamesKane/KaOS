// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A boot image with `init`, its servers and a service table of the test's.
#pragma once

#include "h3_test.hpp"

#include <algorithm>
#include <crucible/host/kernel.hpp>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <unistd.h>
#include <vector>

namespace kaos::hosttest {

// `name`, or in the control of that name (kaos_h3_control) the one with the flaw built in.
inline std::vector<std::string> program(const std::string& name, const std::string& control)
{
	return flaw(control) ? std::vector<std::string>{name, name + "-" + control}
	                     : std::vector<std::string>{};
}
inline uint32_t count(const std::string& in, const std::string& what)
{
	uint32_t n = 0;
	for (size_t at = in.find(what); at != std::string::npos; at = in.find(what, at + 1)) {
		n++;
	}
	return n;
}

// Their blocks of the table, as the system's own has them.
struct Servers {
	static std::string syslog(const std::string& extra = {})
	{
		return "service syslog_daemon\n\timage system/servers/syslog_daemon\n\tsignature "
		       "application/x-vnd.kaos-syslog_daemon\n\tpolicy restart\n\tauthority log "
		       "fixed_high\n"
		       "\tgrant log-ring\n\tendpoint keep\n\tfaults init\n" +
		       extra;
	}
	static std::string loader(const std::string& extra = {})
	{
		return "service loader\n\timage system/servers/loader\n\tsignature "
		       "application/x-vnd.kaos-loader\n\tpolicy critical\n\tauthority mint_exec "
		       "fixed_high\n"
		       "\tgrant bootfs\n\tfaults init\n" +
		       extra;
	}
	static std::string debug(const std::string& extra = "\tneeds syslog_daemon loader\n")
	{
		return "service debug_server\n\timage system/servers/debug_server\n\tsignature "
		       "application/x-vnd.kaos-debug_server\n\tpolicy restart\n\tauthority fixed_high\n"
		       "\tendpoint keep\n\tfaults init\n" +
		       extra;
	}
	static std::string all() { return syslog() + loader("\tneeds syslog_daemon\n") + debug(); }
};

// `name` with `arguments`, and what else its block of the table has.
inline std::string service(const std::string& name, const std::string& arguments,
                           const std::string& more = {})
{
	std::string t = "service " + name + "\n\timage system/test/service\n\tsignature " +
	                "application/x-vnd.kaos-test-" + name + "\n\tauthority log\n" + more;
	if (more.find("faults") == std::string::npos) {
		t += "\tfaults init\n";
	}
	for (size_t at = 0; at < arguments.size();) {
		const size_t end = std::min(arguments.find(' ', at), arguments.size());
		t += "\targ " + arguments.substr(at, end - at) + "\n";
		at = end + 1;
	}
	return t;
}
// More lines of a service: it runs once and has no endpoint; and it may take an hour to be ready.
inline std::string once()
{
	return "\tpolicy once\n\tendpoint none\n";
}
inline std::string once_long()
{
	return once() + "\tready 3600\n";
}

// With the log and the crash reports as files (LLD-03.7): a debug_server, and more for the daemon.
struct Files {
	bool on = false;
	std::string log{};
	std::vector<std::string> other{}; // as Boot's
};

class Boot : public SysHost
{
  public:
	// `other`: a program's name, and the one that takes its place (program()). `damaged`: one more
	// file of the image, whose digest is wrong.
	explicit Boot(const std::string& table, const std::vector<std::string>& other = {},
	              bool no_reset = false, const std::string& damaged = {}, const Options& more = {})
	    : SysHost(options(table, other, damaged, more))
	{
		const_cast<HostKernel&>(kernel()).srst_broken = no_reset;
		std::filesystem::remove(table_file()); // it is in the image
		init_ = start_first();
	}

  private:
	static std::filesystem::path table_file()
	{
		return KAOS_HOST_STUBS "/services-" + std::to_string(getpid());
	}
	static Options options(const std::string& table, const std::vector<std::string>& other,
	                       const std::string& damaged, const Options& more)
	{
		// Which program runs is its path's last part (LLD-12.2 §4.2), so another has another path.
		std::string text = table;
		const auto name = [&](const std::string& directory, const std::string& usual) {
			if (other.size() != 2 || other[0] != usual) {
				return usual;
			}
			const std::string from = "\timage " + directory + usual + "\n",
			                  to = "\timage " + directory + other[1] + "\n";
			for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at)) {
				text.replace(at, from.size(), to);
			}
			return other[1];
		};
		Options o = more; // whose files come after these
		o.echo = env("KAOS_H3_ECHO") != nullptr;
		if (o.wall_limit == Options{}.wall_limit) { // the test has none of its own
#if __has_feature(thread_sanitizer) || __has_feature(address_sanitizer)
			constexpr uint64_t kFlawed = 40'000'000'000;
#else
			constexpr uint64_t kFlawed = 10'000'000'000;
#endif
			o.wall_limit = env("KAOS_H3_FLAW") != nullptr ? kFlawed : 60'000'000'000;
		}
		o.bootfs = {"file system/init " + name("system/", "init") + " exec init",
		            "file system/boot/services " + table_file().filename().string() + " config",
		            "file system/runtime_loader runtime_loader exec"};
		for (const std::string p :
		     {"system/test/service", "system/servers/loader", "system/servers/syslog_daemon",
		      "system/servers/debug_server"}) {
			const size_t leaf = p.rfind('/') + 1;
			const std::string n = name(p.substr(0, leaf), p.substr(leaf));
			o.bootfs.push_back(std::string("file ")
			                       .append(p, 0, leaf)
			                       .append(n)
			                       .append(" ")
			                       .append(n)
			                       .append(" exec"));
		}
		o.bootfs.insert(o.bootfs.end(), more.bootfs.begin(), more.bootfs.end());
		if (!damaged.empty()) {
			o.bootfs.push_back("file " + damaged + " service exec");
			o.flaws.damaged = damaged;
		}
		std::ofstream(table_file()) << text;
		return o;
	}
	Team init_;
};

} // namespace kaos::hosttest
