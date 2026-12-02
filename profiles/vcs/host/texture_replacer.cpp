#include "texture_replacer.hpp"

// stb_image v2.30 (public domain / MIT, Sean Barrett): PNG decoding only.
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_STDIO_DEPRECATION_WARNINGS
#include "../../../third_party/stb/stb_image.h"

#include <algorithm>
#include <cmath>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace texrepl {
namespace {

struct KeyHash {
    std::size_t operator()(const std::pair<std::uint64_t, std::uint32_t> &k) const noexcept {
        return std::hash<std::uint64_t>{}(k.first * 0x9E3779B97F4A7C15ull ^ k.second);
    }
};

struct State {
    std::mutex mutex;
    std::string directory;
    bool loaded{};
    // (cachekey, hash) -> file relative to directory. An empty file means "keep the original".
    std::unordered_map<std::pair<std::uint64_t, std::uint32_t>, std::string, KeyHash> hashes;
    // (address << 32 | w << 16 | h) -> (new w, new h)
    std::unordered_map<std::uint64_t, std::pair<std::uint32_t, std::uint32_t>> hashranges;
    std::unordered_map<std::string, std::shared_ptr<const Image>> images;   // decoded files (nullptr = failed)
    std::unordered_set<std::string> dumped;
    std::FILE *dump_file{};
    std::uint32_t clut_total_bytes{};
    std::uint32_t clut_max_bytes{};
    // [options] hash = quick | xxh32 | xxh64 (PPSSPP; the xxh ones seeded 0xBACD7814, truncated to 32 bits), and
    // reduceHash: hash only part of the texture data (reduceHashGlobalValue, default 0.5, or [reducehashranges]).
    // 2026-12-01, for Persona 2's HD UI pack (xxh64 + reduceHash).
    enum class Hash { Quick, Xxh32, Xxh64 } hash{Hash::Quick};
    bool reduce{};
    float reduce_global{0.5f};
    std::unordered_map<std::uint32_t, float> reduce_ranges;   // (w << 16 | h) -> fraction
};

State &state() {
    static State s;
    return s;
}

std::atomic<bool> g_enabled{true};
std::atomic<bool> g_loaded{false};
std::atomic<std::uint32_t> g_generation{1u};

bool dump_keys() noexcept {
    static const bool on = [] {
        const char *v = std::getenv("PSPRECOMP_TEX_DUMP_KEYS");
        return v != nullptr && *v != '\0' && std::strcmp(v, "0") != 0;
    }();
    return on;
}

std::string trim(std::string s) {
    const auto not_space = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_space));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
    return s;
}

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::uint32_t read_le32(const std::uint8_t *p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8u) |
           (static_cast<std::uint32_t>(p[2]) << 16u) | (static_cast<std::uint32_t>(p[3]) << 24u);
}

std::uint32_t rotl(std::uint32_t x, int r) noexcept { return (x << r) | (x >> (32 - r)); }

// Bits per texel by GE format: 5650, 5551, 4444, 8888, CLUT4, CLUT8, CLUT16, CLUT32, DXT1, DXT3, DXT5.
constexpr std::uint32_t kBitsPerTexel[11] = {16, 16, 16, 32, 4, 8, 16, 32, 4, 8, 8};
// Valid buffer-width bits by format (the GE ignores the low bits).
constexpr std::uint32_t kBufwMask[11] = {0x7F8, 0x7F8, 0x7F8, 0x7FC, 0x7E0, 0x7F0, 0x7F8, 0x7FC, 0x7FF, 0x7FF, 0x7FF};

// Parses "<16 hex cachekey><8 hex hash>[_level]". Shorter keys become a cachekey with hash 0.
bool parse_key(const std::string &text, std::uint64_t &cachekey, std::uint32_t &hash, int &level) {
    std::string hex;
    std::size_t i = 0;
    while (i < text.size() && std::isxdigit(static_cast<unsigned char>(text[i]))) hex.push_back(text[i++]);
    if (hex.empty()) return false;
    level = 0;
    if (i < text.size() && text[i] == '_') level = std::atoi(text.c_str() + i + 1);
    const std::string ck = hex.substr(0, std::min<std::size_t>(16u, hex.size()));
    cachekey = std::strtoull(ck.c_str(), nullptr, 16);
    hash = hex.size() > 16u ? static_cast<std::uint32_t>(std::strtoul(hex.substr(16, 8).c_str(), nullptr, 16)) : 0u;
    return true;
}

void load_ini(State &s) {
    s.hashes.clear();
    s.hashranges.clear();
    s.reduce_ranges.clear();
    s.reduce = false;
    s.reduce_global = 0.5f;
    s.hash = State::Hash::Quick;
    bool ignore_address = false;
    s.images.clear();
    s.loaded = false;
    std::ifstream in(s.directory + "/textures.ini");
    if (!in) {
        std::fprintf(stderr, "[tex-repl] no textures.ini in %s\n", s.directory.c_str());
        return;
    }
    std::string section, line;
    std::size_t ranges = 0, hashes = 0;
    std::string hash_mode = "quick";
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t comment = line.find('#');
        if (comment != std::string::npos) line.erase(comment);
        line = trim(line);
        if (line.empty()) continue;
        if (line.front() == '[') {
            section = lower(line);
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(line.substr(0, eq));
        std::string value = trim(line.substr(eq + 1));
        if (section == "[options]") {
            const std::string k = lower(key), v = lower(value);
            if (k == "hash") hash_mode = v;
            else if (k == "reducehash") s.reduce = v == "true" || v == "1";
            else if (k == "ignoreaddress") ignore_address = v == "true" || v == "1";
            else if (k == "reducehashglobalvalue") s.reduce_global = std::strtof(value.c_str(), nullptr);
        } else if (section == "[reducehashranges]") {
            unsigned w = 0, h = 0;
            if (std::sscanf(key.c_str(), "%u,%u", &w, &h) != 2) continue;
            s.reduce_ranges[(w << 16u) | h] = std::strtof(value.c_str(), nullptr);
        } else if (section == "[hashranges]") {
            unsigned addr = 0, w = 0, h = 0, nw = 0, nh = 0;
            std::string k = lower(key);
            if (k.rfind("0x", 0) != 0) k = "0x" + k;
            if (std::sscanf(k.c_str(), "0x%x,%u,%u", &addr, &w, &h) != 3) continue;
            if (std::sscanf(value.c_str(), "%u,%u", &nw, &nh) != 2) continue;
            if (w > 1024 || h > 1024 || nw > w || nh > h || nw == 0 || nh == 0) continue;
            s.hashranges[(static_cast<std::uint64_t>(addr) << 32u) | (w << 16u) | h] = {nw, nh};
            ++ranges;
        } else if (section == "[hashes]") {
            std::uint64_t ck = 0;
            std::uint32_t hash = 0;
            int level = 0;
            if (!parse_key(key, ck, hash, level) || level != 0) continue;   // only level 0 is used
            std::replace(value.begin(), value.end(), '\\', '/');
            s.hashes[{ck, hash}] = value;
            ++hashes;
        }
    }
    // PPSSPP ignores reduceHash unless ignoreAddress is on.
    if (s.reduce && !ignore_address) s.reduce = false;
    if (s.reduce_global <= 0.0f || s.reduce_global > 1.0f) s.reduce_global = 0.5f;
    const bool known = hash_mode == "quick" || hash_mode == "xxh32" || hash_mode == "xxh64";
    if (hash_mode == "xxh32") s.hash = State::Hash::Xxh32;
    if (hash_mode == "xxh64") s.hash = State::Hash::Xxh64;
    if (!known) std::fprintf(stderr, "[tex-repl] hash = %s is not supported\n", hash_mode.c_str());
    s.loaded = known && hashes != 0u;
    std::fprintf(stderr, "[tex-repl] %s/textures.ini: %zu hashes, %zu hashranges%s\n", s.directory.c_str(),
                 hashes, ranges, s.loaded ? "" : " (not used)");
}

std::uint32_t texture_hash(const State &s, const TextureInfo &info, const GuestReader &read,
                           std::uint32_t &w, std::uint32_t &h, bool &ranged) {
    const std::uint32_t fmt = std::min<std::uint32_t>(info.format, 10u);
    const std::uint32_t bpp = kBitsPerTexel[fmt];
    w = 1u << info.width_log2;
    h = 1u << info.height_log2;
    std::uint32_t bufw = info.buffer_width & kBufwMask[fmt];
    if (bufw == 0u) bufw = 128u / bpp;
    ranged = false;
    const auto range = s.hashranges.find((static_cast<std::uint64_t>(info.address) << 32u) | (w << 16u) | h);
    if (range != s.hashranges.end()) {
        w = range->second.first;
        h = range->second.second;
        ranged = true;
    }
    // PPSSPP shrinks 512-tall textures to the highest V seen (ge_renderer.cpp tracks it; 2026-12-01, Persona 2's
    // title-screen portrait).
    if (!ranged && h == 512u && info.max_seen_v != 0u && info.max_seen_v < 512u) h = info.max_seen_v;
    float reduce = 1.0f;
    if (s.reduce) {
        const auto found = s.reduce_ranges.find((w << 16u) | h);
        reduce = found != s.reduce_ranges.end() ? found->second : s.reduce_global;
    }
    const auto hash_bytes = [&s](const std::uint8_t *p, std::size_t n, std::uint32_t address) -> std::uint32_t {
        switch (s.hash) {
        case State::Hash::Xxh32: return xxh32(p, n, 0xBACD7814u);
        case State::Hash::Xxh64: return static_cast<std::uint32_t>(xxh64(p, n, 0xBACD7814u));
        default: return quick_hash(p, n, (address & 0xFu) == 0u);
        }
    };
    if (bufw <= w) {
        const auto full = static_cast<std::uint32_t>((static_cast<std::size_t>(bpp) * (bufw * h + (w - bufw))) / 8u);
        const auto bytes = static_cast<std::uint32_t>(static_cast<float>(full) * reduce);
        const std::uint8_t *p = read(info.address, bytes);
        return p != nullptr ? hash_bytes(p, bytes, info.address) : 0u;
    }
    const auto line = static_cast<std::uint32_t>(static_cast<float>(bpp * w / 8u) * reduce);
    const std::size_t stride = static_cast<std::size_t>(bpp) * bufw / 8u;
    std::uint32_t result = 0u;
    for (std::uint32_t y = 0; y < h; ++y) {
        const std::uint32_t row = info.address + static_cast<std::uint32_t>(stride * y);
        const std::uint8_t *p = read(row, line);
        if (p == nullptr) return 0u;
        result = (result * 11u) ^ hash_bytes(p, line, row);
    }
    return result;
}

std::uint32_t clut_hash(State &s, const TextureInfo &info, const GuestReader &read) {
    if (info.clut_load_bytes != 0u) {
        s.clut_total_bytes = info.clut_load_bytes;
        s.clut_max_bytes = std::max(s.clut_max_bytes, info.clut_load_bytes);
    }
    const std::uint32_t entry_bytes = (info.clut_format_word & 3u) == 3u ? 4u : 2u;
    const std::uint32_t start = ((info.clut_format_word >> 16u) & 0x1Fu) << 4u;
    const std::uint32_t n = std::min(s.clut_total_bytes + start * entry_bytes, s.clut_max_bytes);
    std::vector<std::uint8_t> clut(n, 0u);
    if (n != 0u) {
        if (const std::uint8_t *p = read(info.clut_address, n)) std::memcpy(clut.data(), p, n);
    }
    return xxh32(clut.data(), clut.size(), 0xC0108888u) ^ info.clut_format_word;
}

std::shared_ptr<const Image> load_image(State &s, const std::string &file, std::uint32_t tex_w,
                                        std::uint32_t tex_h, std::uint32_t used_w, std::uint32_t used_h) {
    const auto found = s.images.find(file);
    if (found != s.images.end()) return found->second;
    std::shared_ptr<Image> image;
    int w = 0, h = 0, channels = 0;
    const std::string path = s.directory + "/" + file;
    if (stbi_uc *pixels = stbi_load(path.c_str(), &w, &h, &channels, 4)) {
        image = std::make_shared<Image>();
        // A [hashranges] texture's file covers only used_w x used_h of the texture: put it in the top-left of a
        // canvas scaled like the whole texture so the game's UVs (normalised by tex_w x tex_h) still line up.
        // A file whose shape matches the whole texture covers all of it, even when fewer rows were hashed
        // (PPSSPP's maxSeenV; Persona 2 EP's title portrait is a 1280x2560 file for a 256x512 texture hashed
        // over 272 rows, 2026-12-01).
        if (used_h < tex_h && used_w != 0u) {
            const double scale = static_cast<double>(w) / used_w;
            if (std::abs(h - tex_h * scale) < std::abs(h - used_h * scale)) { used_h = tex_h; used_w = tex_w; }
        }
        const double sx = static_cast<double>(w) / used_w, sy = static_cast<double>(h) / used_h;
        image->width = std::max<std::uint32_t>(static_cast<std::uint32_t>(w),
                                               static_cast<std::uint32_t>(tex_w * sx + 0.5));
        image->height = std::max<std::uint32_t>(static_cast<std::uint32_t>(h),
                                                static_cast<std::uint32_t>(tex_h * sy + 0.5));
        image->rgba8.assign(static_cast<std::size_t>(image->width) * image->height * 4u, std::byte{0});
        for (int y = 0; y < h; ++y)
            std::memcpy(image->rgba8.data() + static_cast<std::size_t>(y) * image->width * 4u,
                        pixels + static_cast<std::size_t>(y) * w * 4u, static_cast<std::size_t>(w) * 4u);
        stbi_image_free(pixels);
        // Mip chain (2x2 box filter, alpha-weighted so transparent texels don't darken edges): the image is drawn
        // several times smaller than its size until the render resolution goes up.
        std::uint32_t mw = image->width, mh = image->height;
        std::size_t level_offset = 0u;
        // Share of level-0 texels that pass a 50% alpha test; 0 means fully opaque (no coverage fix needed).
        double coverage0 = 0.0;
        {
            std::size_t pass = 0u, partial = 0u;
            const auto *p = reinterpret_cast<const std::uint8_t *>(image->rgba8.data());
            const std::size_t texels = static_cast<std::size_t>(mw) * mh;
            for (std::size_t i = 0; i < texels; ++i) {
                if (p[i * 4u + 3u] >= 128u) ++pass;
                if (p[i * 4u + 3u] != 255u) ++partial;
            }
            if (partial != 0u) coverage0 = static_cast<double>(pass) / static_cast<double>(texels);
        }
        while ((mw > 1u || mh > 1u) && image->mip_levels < 12u) {
            const std::uint32_t nw = std::max(1u, mw / 2u), nh = std::max(1u, mh / 2u);
            const std::size_t next_offset = level_offset + static_cast<std::size_t>(mw) * mh * 4u;
            image->rgba8.resize(next_offset + static_cast<std::size_t>(nw) * nh * 4u);
            const auto *src = reinterpret_cast<const std::uint8_t *>(image->rgba8.data() + level_offset);
            auto *dst = reinterpret_cast<std::uint8_t *>(image->rgba8.data() + next_offset);
            for (std::uint32_t y = 0; y < nh; ++y) {
                for (std::uint32_t x = 0; x < nw; ++x) {
                    std::uint32_t sum[3] = {}, alpha = 0u;
                    for (std::uint32_t dy = 0; dy < 2u; ++dy) {
                        for (std::uint32_t dx = 0; dx < 2u; ++dx) {
                            const std::uint32_t sx = std::min(mw - 1u, x * 2u + dx);
                            const std::uint32_t sy = std::min(mh - 1u, y * 2u + dy);
                            const std::uint8_t *p = src + (static_cast<std::size_t>(sy) * mw + sx) * 4u;
                            for (int c = 0; c < 3; ++c) sum[c] += static_cast<std::uint32_t>(p[c]) * p[3];
                            alpha += p[3];
                        }
                    }
                    std::uint8_t *q = dst + (static_cast<std::size_t>(y) * nw + x) * 4u;
                    for (int c = 0; c < 3; ++c)
                        q[c] = static_cast<std::uint8_t>(alpha != 0u ? (sum[c] + alpha / 2u) / alpha : 0u);
                    q[3] = static_cast<std::uint8_t>((alpha + 2u) / 4u);
                }
            }
            // Keep alpha coverage: averaging a 3-texel glyph stroke with its transparent neighbours drops its alpha
            // under the game's alpha test, and the stroke vanishes at 1x ("This" drew as "Tlis"). Scale this
            // level's alpha so the share of texels passing a 50% test matches level 0 (Castano's method).
            if (coverage0 > 0.0) {
                const std::size_t texels = static_cast<std::size_t>(nw) * nh;
                const auto coverage_at = [&](double scale) {
                    std::size_t pass = 0u;
                    for (std::size_t i = 0; i < texels; ++i)
                        if (dst[i * 4u + 3u] * scale >= 127.5) ++pass;
                    return static_cast<double>(pass) / static_cast<double>(texels);
                };
                double lo = 0.0, hi = 8.0, scale = 1.0;
                for (int iter = 0; iter < 16; ++iter) {
                    scale = (lo + hi) * 0.5;
                    if (coverage_at(scale) < coverage0) lo = scale; else hi = scale;
                }
                scale = hi;
                if (scale > 1.0) {
                    for (std::size_t i = 0; i < texels; ++i)
                        dst[i * 4u + 3u] = static_cast<std::uint8_t>(std::min(255.0, dst[i * 4u + 3u] * scale + 0.5));
                }
            }
            level_offset = next_offset;
            mw = nw;
            mh = nh;
            ++image->mip_levels;
        }
        std::fprintf(stderr, "[tex-repl] loaded %s (%dx%d -> %ux%u, %u mips)\n", file.c_str(), w, h, image->width,
                     image->height, image->mip_levels);
    } else {
        std::fprintf(stderr, "[tex-repl] cannot load %s: %s\n", path.c_str(), stbi_failure_reason());
    }
    s.images[file] = image;
    return image;
}

} // namespace

std::uint32_t xxh32(const std::uint8_t *p, std::size_t len, std::uint32_t seed) noexcept {
    constexpr std::uint32_t P1 = 2654435761u, P2 = 2246822519u, P3 = 3266489917u, P4 = 668265263u, P5 = 374761393u;
    const std::uint8_t *end = p + len;
    std::uint32_t h;
    if (len >= 16u) {
        std::uint32_t v1 = seed + P1 + P2, v2 = seed + P2, v3 = seed, v4 = seed - P1;
        const std::uint8_t *limit = end - 16;
        do {
            v1 = rotl(v1 + read_le32(p) * P2, 13) * P1; p += 4;
            v2 = rotl(v2 + read_le32(p) * P2, 13) * P1; p += 4;
            v3 = rotl(v3 + read_le32(p) * P2, 13) * P1; p += 4;
            v4 = rotl(v4 + read_le32(p) * P2, 13) * P1; p += 4;
        } while (p <= limit);
        h = rotl(v1, 1) + rotl(v2, 7) + rotl(v3, 12) + rotl(v4, 18);
    } else {
        h = seed + P5;
    }
    h += static_cast<std::uint32_t>(len);
    while (p + 4 <= end) {
        h = rotl(h + read_le32(p) * P3, 17) * P4;
        p += 4;
    }
    while (p < end) {
        h = rotl(h + (*p) * P5, 11) * P1;
        ++p;
    }
    h ^= h >> 15; h *= P2; h ^= h >> 13; h *= P3; h ^= h >> 16;
    return h;
}

std::uint64_t xxh64(const std::uint8_t *p, std::size_t len, std::uint64_t seed) noexcept {
    constexpr std::uint64_t P1 = 0x9E3779B185EBCA87ull, P2 = 0xC2B2AE3D27D4EB4Full, P3 = 0x165667B19E3779F9ull,
                            P4 = 0x85EBCA77C2B2AE63ull, P5 = 0x27D4EB2F165667C5ull;
    const auto rotl64 = [](std::uint64_t x, int r) { return (x << r) | (x >> (64 - r)); };
    const auto read64 = [](const std::uint8_t *q) {
        std::uint64_t v = 0;
        for (int i = 7; i >= 0; --i) v = (v << 8) | q[i];
        return v;
    };
    const auto round = [&](std::uint64_t acc, std::uint64_t input) { return rotl64(acc + input * P2, 31) * P1; };
    const auto merge = [&](std::uint64_t acc, std::uint64_t val) { return (acc ^ round(0, val)) * P1 + P4; };
    const std::uint8_t *end = p + len;
    std::uint64_t h;
    if (len >= 32u) {
        std::uint64_t v1 = seed + P1 + P2, v2 = seed + P2, v3 = seed, v4 = seed - P1;
        const std::uint8_t *limit = end - 32;
        do {
            v1 = round(v1, read64(p)); p += 8;
            v2 = round(v2, read64(p)); p += 8;
            v3 = round(v3, read64(p)); p += 8;
            v4 = round(v4, read64(p)); p += 8;
        } while (p <= limit);
        h = rotl64(v1, 1) + rotl64(v2, 7) + rotl64(v3, 12) + rotl64(v4, 18);
        h = merge(h, v1); h = merge(h, v2); h = merge(h, v3); h = merge(h, v4);
    } else {
        h = seed + P5;
    }
    h += static_cast<std::uint64_t>(len);
    while (p + 8 <= end) {
        h ^= round(0, read64(p));
        h = rotl64(h, 27) * P1 + P4;
        p += 8;
    }
    if (p + 4 <= end) {
        h ^= static_cast<std::uint64_t>(read_le32(p)) * P1;
        h = rotl64(h, 23) * P2 + P3;
        p += 4;
    }
    while (p < end) {
        h ^= (*p) * P5;
        h = rotl64(h, 11) * P1;
        ++p;
    }
    h ^= h >> 33; h *= P2; h ^= h >> 29; h *= P3; h ^= h >> 32;
    return h;
}

// PPSSPP's "quick" texture hash (behaviour of its StableQuickTexHash, re-implemented portably): a 16-bit-lane
// SIMD mix over 64-byte blocks when the data is 16-byte aligned and a multiple of 64 bytes, else add/xor of words.
std::uint32_t quick_hash(const std::uint8_t *data, std::size_t size, bool aligned16) noexcept {
    if (aligned16 && (size & 0x3Fu) == 0u) {
        std::uint16_t cursor[8] = {};
        std::uint16_t cursor2[8] = {0xC00Bu, 0x9BD9u, 0x4B73u, 0xB651u, 0x4D9Bu, 0x4309u, 0x0083u, 0x0001u};
        const auto lane16 = [](const std::uint8_t *v, int i) {
            return static_cast<std::uint16_t>(v[2 * i] | (v[2 * i + 1] << 8));
        };
        for (std::size_t off = 0; off < size; off += 64u) {
            const std::uint8_t *v0 = data + off, *v1 = v0 + 16, *v2 = v0 + 32, *v3 = v0 + 48;
            for (int i = 0; i < 8; ++i)
                cursor[i] = static_cast<std::uint16_t>(cursor[i] + lane16(v0, i) * cursor2[i]);
            for (int i = 0; i < 8; ++i) cursor[i] ^= lane16(v1, i);
            for (int j = 0; j < 4; ++j) {
                const std::uint32_t sum = (cursor[2 * j] | (static_cast<std::uint32_t>(cursor[2 * j + 1]) << 16u)) +
                                          read_le32(v2 + 4 * j);
                cursor[2 * j] = static_cast<std::uint16_t>(sum);
                cursor[2 * j + 1] = static_cast<std::uint16_t>(sum >> 16u);
            }
            for (int i = 0; i < 8; ++i)
                cursor[i] ^= static_cast<std::uint16_t>(lane16(v3, i) * cursor2[i]);
            for (int i = 0; i < 8; ++i) cursor2[i] = static_cast<std::uint16_t>(cursor2[i] + 0x2455u);
        }
        std::uint32_t check = 0u;
        for (int j = 0; j < 4; ++j) {
            check += (cursor[2 * j] | (static_cast<std::uint32_t>(cursor[2 * j + 1]) << 16u)) +
                     (cursor2[2 * j] | (static_cast<std::uint32_t>(cursor2[2 * j + 1]) << 16u));
        }
        return check;
    }
    std::uint32_t check = 0u;
    for (std::size_t i = 0; i + 8u <= size; i += 8u) {
        check += read_le32(data + i);
        check ^= read_le32(data + i + 4u);
    }
    return check;
}

void set_directory(const std::string &directory) {
    State &s = state();
    std::lock_guard<std::mutex> guard(s.mutex);
    s.directory = directory;
    while (!s.directory.empty() && (s.directory.back() == '/' || s.directory.back() == '\\')) s.directory.pop_back();
    load_ini(s);
    g_loaded = s.loaded;
    if (const char *v = std::getenv("PSPRECOMP_TEX_REPLACE"); v != nullptr && std::strcmp(v, "0") == 0)
        g_enabled = false;
    if (dump_keys() && s.dump_file == nullptr) {
        const char *file = std::getenv("PSPRECOMP_TEX_DUMP_FILE");
        const std::string path = file != nullptr ? file : s.directory + "/keys-dump.txt";
        s.dump_file = std::fopen(path.c_str(), "a");
        std::fprintf(stderr, "[tex-repl] key dump -> %s%s\n", path.c_str(), s.dump_file ? "" : " (cannot open)");
    }
    ++g_generation;
}

bool active() noexcept { return dump_keys() || (g_loaded && g_enabled); }
bool enabled() noexcept { return g_enabled; }
bool pack_loaded() noexcept { return g_loaded; }
std::uint32_t generation() noexcept { return g_enabled && g_loaded ? g_generation.load() : 0u; }

void set_enabled(bool on) noexcept {
    if (g_enabled.exchange(on) != on) ++g_generation;
    std::fprintf(stderr, "[tex-repl] replacement %s\n", on ? "on" : "off");
}

void note_clut_load(std::uint32_t bytes) noexcept {
    if (bytes == 0u) return;
    State &s = state();
    std::lock_guard<std::mutex> guard(s.mutex);
    s.clut_total_bytes = bytes;
    s.clut_max_bytes = std::max(s.clut_max_bytes, bytes);
}

std::shared_ptr<const Image> lookup(const TextureInfo &info, const GuestReader &read) {
    if (!active()) return nullptr;
    State &s = state();
    std::lock_guard<std::mutex> guard(s.mutex);
    std::uint32_t used_w = 0, used_h = 0;
    bool ranged = false;
    const std::uint32_t hash = texture_hash(s, info, read, used_w, used_h, ranged);
    std::uint64_t cachekey = (static_cast<std::uint64_t>(info.address & 0x3FFFFFFFu) << 32u) |
                             (info.width_log2 & 0xFu) | ((info.height_log2 & 0xFu) << 8u);
    if (info.format >= 4u && info.format <= 7u) cachekey ^= clut_hash(s, info, read);

    // PPSSPP's lookup order (ignoreAddress off): exact, then progressively wilder keys.
    const std::uint64_t lo = cachekey & 0xFFFFFFFFull, hi = cachekey & ~0xFFFFFFFFull;
    const std::pair<std::uint64_t, std::uint32_t> tries[] = {
        {cachekey, hash}, {lo, 0u}, {cachekey, 0u}, {lo, hash}, {hi, hash}, {hi, 0u}, {0u, hash}};
    const std::string *file = nullptr;
    if (s.loaded) {
        for (const auto &t : tries) {
            const auto found = s.hashes.find(t);
            if (found != s.hashes.end()) {
                file = &found->second;
                break;
            }
        }
    }
    if (dump_keys()) {
        char key[32];
        std::snprintf(key, sizeof key, "%016llx%08x", static_cast<unsigned long long>(cachekey), hash);
        if (s.dumped.insert(key).second) {
            char line[512];
            std::snprintf(line, sizeof line, "%s fmt=%u %ux%u bufw=%u%s%s hit=%s", key, info.format,
                          1u << info.width_log2, 1u << info.height_log2, info.buffer_width,
                          info.swizzled ? " swz" : "", ranged ? " ranged" : "",
                          file == nullptr ? "-" : (file->empty() ? "(ignore)" : file->c_str()));
            std::fprintf(stderr, "[tex-key] %s\n", line);
            if (s.dump_file != nullptr) {
                std::fprintf(s.dump_file, "%s\n", line);
                std::fflush(s.dump_file);
            }
        }
    }
    if (file == nullptr || file->empty() || !g_enabled || !s.loaded) return nullptr;
    return load_image(s, *file, 1u << info.width_log2, 1u << info.height_log2, used_w, used_h);
}

} // namespace texrepl
