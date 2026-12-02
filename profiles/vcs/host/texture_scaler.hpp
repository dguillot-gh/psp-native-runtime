#pragma once
// xBRZ-style edge-directed texture upscaler (2x/3x/4x) for decoded RGBA8 textures (red in the low byte).
//
// Ported 2026-12-02 from Saumayd/Persona2-PSP-Recomp profiles/p2_common/host/p2_xbrz.cpp
// (MIT License, Copyright (c) 2026 PSPRecomp contributors, Copyright (c) 2026 Yakumo contributors).
// Changes: header-only, own namespace, and the bottom-left / top-right corner patch rotations were swapped in the
// original (corner 1's kernel is rotated counter-clockwise but its output patch was mapped clockwise, so blends
// landed in the opposite quadrant).
//
// Used by ge_renderer.cpp when PSPRECOMP_TEXTURE_SCALE=2..4 is set: each texture is scaled once, when it is
// decoded into the GPU texture cache.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace texscale {
namespace detail {

constexpr float kEqualColorTol = 16.0f;
constexpr float kDominantDirThreshold = 2.6f;
constexpr float kSteepDirThreshold = 2.0f;

enum : std::uint8_t { kBlendNone = 0, kBlendNormal = 1, kBlendDominant = 2 };

inline std::uint32_t ch(std::uint32_t c, unsigned shift) noexcept { return (c >> shift) & 0xFFu; }

// Perceptual YCbCr distance, alpha-aware so sprite cutouts stay sharp.
inline float dist(std::uint32_t p1, std::uint32_t p2) noexcept {
    if (p1 == p2) return 0.0f;
    const float a1 = static_cast<float>(ch(p1, 24)), a2 = static_cast<float>(ch(p2, 24));
    if (a1 == 0.0f && a2 == 0.0f) return 0.0f;
    const float dr = static_cast<float>(ch(p1, 0)) - static_cast<float>(ch(p2, 0));
    const float dg = static_cast<float>(ch(p1, 8)) - static_cast<float>(ch(p2, 8));
    const float db = static_cast<float>(ch(p1, 16)) - static_cast<float>(ch(p2, 16));
    const float y = 0.299f * dr + 0.587f * dg + 0.114f * db;
    const float cb = -0.168736f * dr - 0.331264f * dg + 0.5f * db;
    const float cr = 0.5f * dr - 0.418688f * dg - 0.081312f * db;
    const float c = std::sqrt(y * y + cb * cb + cr * cr);
    return c * (0.5f * (a1 + a2) / 255.0f) + std::abs(a1 - a2) * 1.6f;
}

inline bool eq(std::uint32_t a, std::uint32_t b) noexcept { return dist(a, b) < kEqualColorTol; }

template <unsigned N, unsigned M>
inline void blend(std::uint32_t &dst, std::uint32_t src) noexcept {
    const std::uint32_t sa = ch(src, 24), da = ch(dst, 24);
    const std::uint32_t ws = sa * N, wd = da * (M - N), total = ws + wd;
    if (total == 0u) { dst = 0u; return; }
    const std::uint32_t a = (sa * N + da * (M - N) + M / 2u) / M;
    const std::uint32_t r = (ch(src, 0) * ws + ch(dst, 0) * wd + total / 2u) / total;
    const std::uint32_t g = (ch(src, 8) * ws + ch(dst, 8) * wd + total / 2u) / total;
    const std::uint32_t b = (ch(src, 16) * ws + ch(dst, 16) * wd + total / 2u) / total;
    dst = r | (g << 8u) | (b << 16u) | (a << 24u);
}

//   a b c
//   d e f
//   g h i
struct K3 { std::uint32_t a, b, c, d, e, f, g, h, i; };
struct K4 { std::uint32_t a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p; };

// Blend style for the E-F-H-I (bottom-right) corner of E in a 4x4 window where E = f.
inline std::uint8_t detect(const K4 &k) noexcept {
    const std::uint32_t B = k.b, C = k.c, D = k.e, E = k.f, F = k.g, F2 = k.h, G = k.i, H = k.j, I = k.k, H2 = k.n;
    if ((eq(E, F) && eq(H, I)) || (eq(E, H) && eq(F, I))) return kBlendNone;
    const float g1 = dist(E, C) + dist(E, G) + dist(I, F2) + dist(I, H2) + 4.0f * dist(F, H);
    const float g2 = dist(F, B) + dist(F, I) + dist(H, D) + dist(H, I) + 4.0f * dist(E, I);
    if (g1 < g2) return g1 * kDominantDirThreshold < g2 ? kBlendDominant : kBlendNormal;
    return kBlendNone;
}

// Output block of one source pixel, seen through one of four rotations (0 = as is, 1 = 90 deg CCW, 2 = 180,
// 3 = 90 deg CW), matching the kernel rotations in run().
template <int S, int Rot>
struct Patch {
    std::uint32_t *base;
    int stride;
    std::uint32_t &at(int x, int y) const noexcept { return base[y * stride + x]; }
    std::uint32_t &ref(int x, int y) const noexcept {
        if constexpr (Rot == 0) return at(x, y);
        else if constexpr (Rot == 1) return at(S - 1 - y, x);
        else if constexpr (Rot == 2) return at(S - 1 - x, S - 1 - y);
        else return at(y, S - 1 - x);
    }
};

template <int S, int Rot>
inline void blend_corner(Patch<S, Rot> out, std::uint8_t type, const K3 &k) noexcept {
    if (type == kBlendNone) return;
    const bool eq_fg = eq(k.f, k.b) && eq(k.h, k.d);
    const std::uint32_t px = dist(k.e, k.f) <= dist(k.e, k.h) ? k.f : k.h;
    const bool steep = kSteepDirThreshold * dist(k.f, k.c) <= dist(k.h, k.g) && !eq(k.e, k.c) && !eq(k.b, k.c);
    const bool shallow = kSteepDirThreshold * dist(k.h, k.g) <= dist(k.f, k.c) && !eq(k.e, k.g) && !eq(k.d, k.g);
    const bool strong = type == kBlendDominant || eq_fg;
    if constexpr (S == 2) {
        if (strong && shallow) { blend<3, 4>(out.ref(1, 1), px); blend<1, 4>(out.ref(0, 1), px); }
        else if (strong && steep) { blend<3, 4>(out.ref(1, 1), px); blend<1, 4>(out.ref(1, 0), px); }
        else blend<1, 2>(out.ref(1, 1), px);
    } else if constexpr (S == 3) {
        if (strong && shallow) {
            blend<1, 4>(out.ref(0, 2), px); blend<3, 4>(out.ref(1, 2), px);
            out.ref(2, 2) = px; blend<1, 4>(out.ref(2, 1), px);
        } else if (strong && steep) {
            blend<1, 4>(out.ref(2, 0), px); blend<3, 4>(out.ref(2, 1), px);
            out.ref(2, 2) = px; blend<1, 4>(out.ref(1, 2), px);
        } else if (strong) {
            blend<1, 8>(out.ref(2, 1), px); blend<1, 8>(out.ref(1, 2), px); blend<7, 8>(out.ref(2, 2), px);
        } else blend<1, 2>(out.ref(2, 2), px);
    } else {
        if (strong && shallow) {
            blend<1, 4>(out.ref(0, 3), px); blend<3, 4>(out.ref(1, 3), px); out.ref(2, 3) = px; out.ref(3, 3) = px;
            blend<1, 4>(out.ref(2, 2), px); blend<3, 4>(out.ref(3, 2), px);
        } else if (strong && steep) {
            blend<1, 4>(out.ref(3, 0), px); blend<3, 4>(out.ref(3, 1), px); out.ref(3, 2) = px; out.ref(3, 3) = px;
            blend<1, 4>(out.ref(2, 2), px); blend<3, 4>(out.ref(2, 3), px);
        } else if (strong) {
            blend<1, 2>(out.ref(3, 2), px); blend<1, 2>(out.ref(2, 3), px); out.ref(3, 3) = px;
        } else {
            blend<1, 4>(out.ref(3, 2), px); blend<1, 4>(out.ref(2, 3), px); blend<3, 4>(out.ref(3, 3), px);
        }
    }
}

template <int S>
void run(const std::uint32_t *src, int w, int h, std::uint32_t *dst) {
    const auto at = [&](int x, int y) noexcept {
        x = std::clamp(x, 0, w - 1);
        y = std::clamp(y, 0, h - 1);
        return src[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)];
    };
    const int out_w = w * S;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::uint32_t e = at(x, y);
            std::uint32_t *block = dst + static_cast<std::size_t>(y * S) * static_cast<std::size_t>(out_w) +
                                   static_cast<std::size_t>(x * S);
            for (int py = 0; py < S; ++py)
                for (int px = 0; px < S; ++px) block[py * out_w + px] = e;
            const std::uint32_t a = at(x - 1, y - 1), b = at(x, y - 1), c = at(x + 1, y - 1);
            const std::uint32_t d = at(x - 1, y), f = at(x + 1, y);
            const std::uint32_t g = at(x - 1, y + 1), hh = at(x, y + 1), i = at(x + 1, y + 1);
            // Flat 3x3 neighbourhood: nothing to blend (most texels of most textures).
            if (a == e && b == e && c == e && d == e && f == e && g == e && hh == e && i == e) continue;
            const std::uint32_t a1 = at(x - 1, y - 2), b1 = at(x, y - 2), c1 = at(x + 1, y - 2);
            const std::uint32_t a0 = at(x - 2, y - 1), c4 = at(x + 2, y - 1);
            const std::uint32_t d0 = at(x - 2, y), f4 = at(x + 2, y);
            const std::uint32_t g0 = at(x - 2, y + 1), i4 = at(x + 2, y + 1);
            const std::uint32_t g5 = at(x - 1, y + 2), h5 = at(x, y + 2), i5 = at(x + 1, y + 2);
            blend_corner<S, 0>({block, out_w}, detect({a, b, c, c4, d, e, f, f4, g, hh, i, i4, g5, h5, i5, 0u}),
                               {a, b, c, d, e, f, g, hh, i});
            blend_corner<S, 1>({block, out_w}, detect({c, f, i, i5, b, e, hh, h5, a, d, g, g5, a0, d0, g0, 0u}),
                               {c, f, i, b, e, hh, a, d, g});
            blend_corner<S, 2>({block, out_w}, detect({i, hh, g, g0, f, e, d, d0, c, b, a, a0, c1, b1, a1, 0u}),
                               {i, hh, g, f, e, d, c, b, a});
            blend_corner<S, 3>({block, out_w}, detect({g, d, a, a1, hh, e, b, b1, i, f, c, c1, i4, f4, c4, 0u}),
                               {g, d, a, hh, e, b, i, f, c});
        }
    }
}

} // namespace detail

// Scales a w x h RGBA8 image by `scale` (2..4) into dst (resized to w*scale x h*scale).
inline void xbrz(const std::uint32_t *src, int w, int h, int scale, std::vector<std::uint32_t> &dst) {
    scale = std::clamp(scale, 2, 4);
    dst.resize(static_cast<std::size_t>(w * scale) * static_cast<std::size_t>(h * scale));
    if (scale == 2) detail::run<2>(src, w, h, dst.data());
    else if (scale == 3) detail::run<3>(src, w, h, dst.data());
    else detail::run<4>(src, w, h, dst.data());
}

} // namespace texscale
