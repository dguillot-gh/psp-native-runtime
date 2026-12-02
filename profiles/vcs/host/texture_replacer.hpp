#pragma once

// PPSSPP-compatible texture replacement (textures.ini packs such as "BBS HD ReMix", hash = quick).
// The key layout, the "quick" hash and the lookup order re-implement the behaviour of PPSSPP's
// TextureReplacer (GPL-2, ideas only; see psp-native-runtime/CREDITS.md). No PPSSPP code is copied.
//
// Switches (environment or files/env.txt on Android):
//   PSPRECOMP_TEX_DIR=<folder with textures.ini>   pack folder (Android sets a default under getExternalFilesDir)
//   PSPRECOMP_TEX_DUMP_KEYS=1                      log every new key once ([tex-key]) and append it to a file:
//   PSPRECOMP_TEX_DUMP_FILE=<path>                 that file (default <dir>/keys-dump.txt)
//   PSPRECOMP_TEX_REPLACE=0                        start with replacement off (the in-game menu toggles it)

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace texrepl {

struct Image {
    std::uint32_t width{};
    std::uint32_t height{};
    std::uint32_t mip_levels{1u};   // rgba8 holds the whole chain, level 0 first (box-filtered, made at load)
    std::vector<std::byte> rgba8;
};

// Returns a host pointer to `length` bytes of guest memory at `address`, or nullptr.
using GuestReader = std::function<const std::uint8_t *(std::uint32_t address, std::size_t length)>;

// Everything PPSSPP's key depends on, straight from the GE registers.
struct TextureInfo {
    std::uint32_t address{};          // level-0 address (texaddr | high bits from texbufwidth), low 4 bits clear
    std::uint32_t buffer_width{};     // texbufwidth[0] & 0x7FF
    std::uint32_t width_log2{};       // texsize[0] & 0xF
    std::uint32_t height_log2{};      // (texsize[0] >> 8) & 0xF
    std::uint32_t format{};           // GE texture format 0..10
    bool swizzled{};
    std::uint32_t clut_format_word{}; // full 0xC5 command word (opcode in the top byte)
    std::uint32_t clut_address{};
    std::uint32_t clut_load_bytes{};  // bytes of the last CLUT load (cmd 0xC4)
    // PPSSPP's maxSeenV for 512-tall textures: the highest V the texture was drawn with (through mode, at least
    // 272), or 512 when unknown. 0 = not tracked. A 512-tall texture is hashed only down to this row.
    std::uint32_t max_seen_v{};
};

// Start-up: the pack folder. Loads <directory>/textures.ini if it exists. Safe to call again.
void set_directory(const std::string &directory);
[[nodiscard]] bool active() noexcept;          // dumping keys, or a pack is loaded and replacement is on
void set_enabled(bool enabled) noexcept;      // in-game menu toggle
[[nodiscard]] bool enabled() noexcept;
[[nodiscard]] bool pack_loaded() noexcept;
// Changes whenever the toggle or the pack changes; mixed into the GPU texture cache key.
[[nodiscard]] std::uint32_t generation() noexcept;

// Note every CLUT load (cmd 0xC4) so the CLUT hash covers what PPSSPP's would.
void note_clut_load(std::uint32_t bytes) noexcept;

// Computes the key, logs it when dumping, and returns the decoded replacement (cached) or nullptr.
[[nodiscard]] std::shared_ptr<const Image> lookup(const TextureInfo &info, const GuestReader &read);

// Exposed for tests.
[[nodiscard]] std::uint32_t quick_hash(const std::uint8_t *data, std::size_t size, bool aligned16) noexcept;
[[nodiscard]] std::uint32_t xxh32(const std::uint8_t *data, std::size_t size, std::uint32_t seed) noexcept;
[[nodiscard]] std::uint64_t xxh64(const std::uint8_t *data, std::size_t size, std::uint64_t seed) noexcept;

} // namespace texrepl
