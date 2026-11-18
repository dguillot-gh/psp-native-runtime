#pragma once
// Save-state serializer (2026-11-18, BBS save states). One function per module serves both directions:
//   void serialize_state(psphost::StateIO &io) { io(field_a); io(field_b); ... }
// When saving, io appends the fields to a byte buffer; when loading it reads them back in the same order.
// Supports trivially-copyable values, std::string, vector, deque, array, pair, map, unordered_map, set,
// unordered_set and std::vector<bool>. Each module section is framed by io.section("name") so a mismatch
// is reported by name instead of silently reading garbage.
#include <array>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace psphost {

class StateIO {
public:
    // Saving: empty buffer, loading = false. Loading: buffer = file contents, loading = true.
    explicit StateIO(bool loading, std::vector<std::uint8_t> data = {})
        : loading_(loading), data_(std::move(data)) {}

    [[nodiscard]] bool loading() const noexcept { return loading_; }
    [[nodiscard]] const std::vector<std::uint8_t> &data() const noexcept { return data_; }
    [[nodiscard]] bool at_end() const noexcept { return pos_ == data_.size(); }

    void bytes(void *p, std::size_t n) {
        if (loading_) {
            if (n > data_.size() - pos_) throw std::runtime_error("save state truncated");
            std::memcpy(p, data_.data() + pos_, n);
            pos_ += n;
        } else {
            const auto *b = static_cast<const std::uint8_t *>(p);
            data_.insert(data_.end(), b, b + n);
        }
    }

    // Section marker: a tag string written on save, checked on load.
    void section(const char *name) {
        std::string tag = name;
        std::string got = tag;
        (*this)(got);
        if (loading_ && got != tag) throw std::runtime_error("save state section mismatch: expected " + tag + ", got " + got);
    }

    template <class T>
    std::enable_if_t<std::is_trivially_copyable_v<T>> operator()(T &v) { bytes(&v, sizeof(T)); }

    void operator()(std::string &s) {
        std::uint64_t n = s.size();
        (*this)(n);
        if (loading_) s.resize(static_cast<std::size_t>(n));
        if (n != 0u) bytes(s.data(), static_cast<std::size_t>(n));
    }

    template <class T, class A>
    void operator()(std::vector<T, A> &v) {
        std::uint64_t n = v.size();
        (*this)(n);
        if (loading_) { v.clear(); v.resize(static_cast<std::size_t>(n)); }
        if constexpr (std::is_trivially_copyable_v<T> && !std::is_same_v<T, bool>) {
            if (n != 0u) bytes(v.data(), static_cast<std::size_t>(n) * sizeof(T));
        } else {
            for (auto &e : v) (*this)(e);
        }
    }

    void operator()(std::vector<bool> &v) {
        std::uint64_t n = v.size();
        (*this)(n);
        if (loading_) v.assign(static_cast<std::size_t>(n), false);
        for (std::size_t i = 0; i < v.size(); ++i) {
            std::uint8_t b = v[i] ? 1u : 0u;
            (*this)(b);
            if (loading_) v[i] = b != 0u;
        }
    }

    template <class T>
    void operator()(std::deque<T> &v) {
        std::uint64_t n = v.size();
        (*this)(n);
        if (loading_) { v.clear(); v.resize(static_cast<std::size_t>(n)); }
        for (auto &e : v) (*this)(e);
    }

    template <class T, std::size_t N>
    std::enable_if_t<!std::is_trivially_copyable_v<std::array<T, N>>> operator()(std::array<T, N> &v) {
        for (auto &e : v) (*this)(e);
    }

    template <class A, class B>
    std::enable_if_t<!std::is_trivially_copyable_v<std::pair<A, B>>> operator()(std::pair<A, B> &p) {
        (*this)(p.first);
        (*this)(p.second);
    }

    template <class M>
    void map_like(M &m) {
        std::uint64_t n = m.size();
        (*this)(n);
        if (loading_) {
            m.clear();
            for (std::uint64_t i = 0; i < n; ++i) {
                typename M::key_type k{};
                (*this)(k);
                (*this)(m[k]);
            }
        } else {
            for (auto &kv : m) {
                auto k = kv.first;
                (*this)(k);
                (*this)(kv.second);
            }
        }
    }
    template <class K, class V, class C, class A> void operator()(std::map<K, V, C, A> &m) { map_like(m); }
    template <class K, class V, class H, class E, class A>
    void operator()(std::unordered_map<K, V, H, E, A> &m) { map_like(m); }

    // Map whose values need a custom per-field function f(value&) (non-trivial structs).
    template <class M, class F>
    void map_with(M &m, F f) {
        std::uint64_t n = m.size();
        (*this)(n);
        if (loading_) {
            m.clear();
            for (std::uint64_t i = 0; i < n; ++i) {
                typename M::key_type k{};
                (*this)(k);
                f(m[k]);
            }
        } else {
            for (auto &kv : m) {
                auto k = kv.first;
                (*this)(k);
                f(kv.second);
            }
        }
    }

    template <class S>
    void set_like(S &s) {
        std::uint64_t n = s.size();
        (*this)(n);
        if (loading_) {
            s.clear();
            for (std::uint64_t i = 0; i < n; ++i) {
                typename S::key_type k{};
                (*this)(k);
                s.insert(k);
            }
        } else {
            for (auto k : s) (*this)(k);
        }
    }
    template <class K, class C, class A> void operator()(std::set<K, C, A> &s) { set_like(s); }
    template <class K, class H, class E, class A> void operator()(std::unordered_set<K, H, E, A> &s) { set_like(s); }

private:
    bool loading_;
    std::vector<std::uint8_t> data_;
    std::size_t pos_{0};
};

} // namespace psphost
