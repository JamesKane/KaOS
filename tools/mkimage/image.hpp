// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a board starts from (LLD-12.3): U-Boot's script image, and the SD card with its two
// partition tables and its FAT volume. Functions that can fail return an empty string, or what is
// wrong. The output depends on the arguments alone.
#pragma once

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kaos::image {

using Data = std::vector<std::uint8_t>;
using Bytes = std::span<const std::uint8_t>;

// CRC-32 as in zlib, GPT and U-Boot. `crc`: that of what came before.
std::uint32_t crc32(Bytes data, std::uint32_t crc = 0);

// ---- The script (§3.4, §4.4)

struct ScriptInput {
	std::map<std::string, std::string> names; // board.toml's [script], then the command line's
	std::map<std::string, Data> files;
	std::string args;
	std::string build;
};

// Reads the names of board.toml's [script], and its `name` as `board` and `args`.
std::string read_board(std::string_view toml, ScriptInput& in);
// The text that U-Boot runs. An error has the template's line.
std::string expand(std::string_view text, const ScriptInput& in, std::string& out);
// The legacy image header, and the text.
std::string script_image(std::string_view text, std::string_view name, std::uint32_t time,
                         Data& out);

// ---- The card (§3.1, §3.2)

struct CardFile {
	std::string name; // "boot.scr" or "kaos/kernel": 8.3, one directory at most
	Data data;
};

struct Card {
	std::string name;
	std::uint64_t boot_bytes = 0; // of partition 1; a multiple of 1 MiB
	std::vector<CardFile> files;
	std::string root; // a file with partition 2, or ""
	std::uint32_t time = 0;
};

constexpr std::uint32_t kSector = 512;
constexpr std::uint64_t kMiB = 1U << 20;

std::string write_card(const Card& card, const std::string& path);
// Reads an image or a card back: both tables, both FATs, every file. `files` may be null.
std::string read_card(const std::string& path, std::vector<CardFile>* files, std::string* listing);
// The recipe (§4.4): what is in it, with the files read from below `root`.
std::string read_recipe(std::string_view text, const std::string& root, Card& card,
                        std::vector<std::string>& sources);

} // namespace kaos::image
