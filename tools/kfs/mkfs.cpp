// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// mkfs.kfs [--name N] [--uuid HEX] [--node BYTES] [--single] [--blake3] [--system] [--root DIR]
//          <image or device> [size]: LLD-06.3 §4.3. With SOURCE_DATE_EPOCH set, the times are
// that, and the UUID and the secret come from the name, so that the same input gives the same
// image. `size` in bytes, or with K, M, G: the image is made that large.
#include "filedisk.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <kaos/bootfs/blake3.hpp>
#include <kaos/kfs/engine.hpp>
#include <kaos/kfs/mempages.hpp>
#include <random>
#include <string>
#include <vector>

using namespace kaos::kfs;

namespace {

struct FixedClock final : Clock {
	i64 time = 0;
	i64 now() override { return time; }
};
struct Log final : Events {
	void log(const std::string& text) override { std::fprintf(stderr, "%s\n", text.c_str()); }
};

struct Maker {
	kaos::tools::FileDisk disk;
	MemPages pages;
	FixedClock clock;
	Log log;
	Engine engine{disk, pages, clock, log};

	template <class F> bool run(const char* what, F&& step)
	{
		for (;;) {
			const Step s = step();
			if (s.done()) {
				return true;
			}
			if (!s.miss()) {
				std::fprintf(stderr, "mkfs.kfs: %s: %s\n", what, error_name(s.error));
				return false;
			}
			engine.pump();
		}
	}

	// A directory of the host with all below it, the names in the order of their bytes.
	bool copy(const std::string& from, u64 to)
	{
		DIR* dir = ::opendir(from.c_str());
		if (dir == nullptr) {
			std::fprintf(stderr, "mkfs.kfs: %s cannot be read\n", from.c_str());
			return false;
		}
		std::vector<std::string> names;
		while (const dirent* e = ::readdir(dir)) { // NOLINT(concurrency-mt-unsafe): one thread
			if (std::strcmp(e->d_name, ".") != 0 && std::strcmp(e->d_name, "..") != 0) {
				names.emplace_back(e->d_name);
			}
		}
		::closedir(dir);
		std::sort(names.begin(), names.end());
		for (const std::string& name : names) {
			std::string path = from;
			path += '/';
			path += name;
			struct stat st{};
			if (::lstat(path.c_str(), &st) != 0) {
				return false;
			}
			u64 ino = 0;
			if (S_ISDIR(st.st_mode)) {
				if (!run(path.c_str(),
				         [&] {
					         return engine.create(to, name, kModeDir | (st.st_mode & 0777), {},
							                      ino);
				         }) ||
				    !copy(path, ino)) {
					return false;
				}
			} else if (S_ISLNK(st.st_mode)) {
				char text[4096];
				const ssize_t n = ::readlink(path.c_str(), text, sizeof text);
				if (n < 0 || !run(
				                 path.c_str(),
				                 [&] {
					                 return engine.create(to, name, kModeLink | 0777,
									                      {text, std::size_t(n)}, ino);
				                 })) {
					return false;
				}
			} else if (S_ISREG(st.st_mode)) {
				if (!run(path.c_str(), [&] {
					    return engine.create(to, name, kModeFile | (st.st_mode & 0777), {}, ino);
				    })) {
					return false;
				}
				const int f = ::open(path.c_str(), O_RDONLY);
				if (f < 0) {
					return false;
				}
				std::vector<u8> buffer(1 << 20);
				u64 offset = 0;
				bool good = true;
				for (ssize_t n = 0; good && (n = ::read(f, buffer.data(), buffer.size())) != 0;) {
					good = n > 0 && run(path.c_str(), [&] {
						       return engine.write(ino, offset, {buffer.data(), std::size_t(n)});
					       });
					offset += good ? u64(n) : 0;
					// A commit now and then keeps the dirty pages few.
					if (good && offset % (16 << 20) == 0) {
						engine.request_commit();
						good = run("commit", [&] { return engine.commit_step(); });
					}
				}
				::close(f);
				if (!good) {
					return false;
				}
			}
		}
		return true;
	}
};

u64 size_of(const char* text)
{
	char* end = nullptr;
	u64 n = std::strtoull(text, &end, 0);
	switch (*end) {
	case 'G':
		n <<= 10;
		[[fallthrough]];
	case 'M':
		n <<= 10;
		[[fallthrough]];
	case 'K':
		n <<= 10;
		break;
	default:
		break;
	}
	return n;
}

int make(int argc, char** argv)
{
	FormatOptions options;
	const char *path = nullptr, *root = nullptr, *uuid = nullptr;
	u64 size = 0;
	for (int i = 1; i < argc; i++) {
		const std::string a = argv[i];
		const auto value = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
		if (a == "--name") {
			options.name = value();
		} else if (a == "--uuid") {
			uuid = value();
		} else if (a == "--node") {
			const u64 bytes = size_of(value());
			options.node_shift = 0;
			while ((u64{1} << options.node_shift) < bytes) {
				options.node_shift++;
			}
		} else if (a == "--single") {
			options.single = true;
		} else if (a == "--blake3") {
			options.blake3 = true;
		} else if (a == "--system") {
			options.system = true;
		} else if (a == "--root") {
			root = value();
		} else if (a[0] != '-' && path == nullptr) {
			path = argv[i];
		} else if (a[0] != '-' && size == 0) {
			size = size_of(argv[i]);
		} else {
			path = nullptr;
			break;
		}
	}
	if (path == nullptr) {
		std::fprintf(stderr,
		             "usage: mkfs.kfs [--name N] [--uuid HEX] [--node BYTES] [--single] [--blake3] "
		             "[--system] [--root DIR] <image or device> [size]\n");
		return 2;
	}
	Maker m;
	if (!m.disk.open(path, true, size)) {
		std::fprintf(stderr, "mkfs.kfs: %s cannot be opened\n", path);
		return 1;
	}
	const char* epoch = std::getenv("SOURCE_DATE_EPOCH"); // NOLINT(concurrency-mt-unsafe)
	u8 digest[32] = {};
	if (epoch != nullptr) {
		// The same every time (HLD-12 §4.13).
		m.clock.time = i64(std::strtoll(epoch, nullptr, 10)) * 1'000'000'000;
		kaos::bootfs::Blake3 hash;
		hash.update({reinterpret_cast<const u8*>(options.name.data()), options.name.size()});
		hash.finish(digest);
	} else {
		timespec now{};
		::clock_gettime(CLOCK_REALTIME, &now);
		m.clock.time = i64(now.tv_sec) * 1'000'000'000 + now.tv_nsec;
		std::random_device random;
		for (u8& b : digest) {
			b = u8(random());
		}
	}
	std::memcpy(options.uuid, digest, 16);
	std::memcpy(&options.secret, digest + 16, 8);
	options.time = m.clock.time;
	if (uuid != nullptr) {
		if (std::strlen(uuid) != 32) {
			std::fprintf(stderr, "mkfs.kfs: a UUID is 32 hexadecimal digits\n");
			return 2;
		}
		for (unsigned i = 0; i < 16; i++) {
			const char two[3] = {uuid[std::size_t{2} * i], uuid[std::size_t{2} * i + 1], 0};
			options.uuid[i] = u8(std::strtoul(two, nullptr, 16));
		}
	}
	if (!m.run("format", [&] { return m.engine.format(options); })) {
		return 1;
	}
	if (root != nullptr) {
		if (!m.run("mount", [&] { return m.engine.mount({}); }) || !m.copy(root, kRootIno) ||
		    !m.run("unmount", [&] { return m.engine.unmount(); })) {
			return 1;
		}
	}
	return 0;
}

} // namespace

int main(int argc, char** argv)
{
	try {
		return make(argc, argv);
	} catch (const std::exception& e) {
		std::fprintf(stderr, "mkfs.kfs: %s\n", e.what());
		return 1;
	}
}
