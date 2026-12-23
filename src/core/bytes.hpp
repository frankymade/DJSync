#pragma once
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace djsync {

using Bytes = std::vector<uint8_t>;
using View = std::span<const uint8_t>;

struct FormatError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Bounds-checked reader. Any read past the end throws FormatError.
class Reader {
public:
    explicit Reader(View d) : d_(d) {}
    size_t pos() const { return p_; }
    size_t left() const { return d_.size() - p_; }
    void seek(size_t p) { if (p > d_.size()) fail(); p_ = p; }
    View take(size_t n) { if (n > left()) fail(); View v = d_.subspan(p_, n); p_ += n; return v; }
    uint8_t u8() { return take(1)[0]; }
    uint32_t be32() { View v = take(4); return uint32_t(v[0]) << 24 | uint32_t(v[1]) << 16 | uint32_t(v[2]) << 8 | v[3]; }
    uint32_t be24() { View v = take(3); return uint32_t(v[0]) << 16 | uint32_t(v[1]) << 8 | v[2]; }
    uint64_t be64() { uint64_t hi = be32(); return hi << 32 | be32(); }
    uint32_t le32() { View v = take(4); return uint32_t(v[3]) << 24 | uint32_t(v[2]) << 16 | uint32_t(v[1]) << 8 | v[0]; }
    std::string cstr() {
        std::string s;
        while (uint8_t c = u8()) s.push_back(char(c));
        return s;
    }

private:
    [[noreturn]] static void fail() { throw FormatError("data ends too early"); }
    View d_;
    size_t p_ = 0;
};

inline void put_be32(Bytes& b, uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) b.push_back(uint8_t(v >> s));
}
inline void put(Bytes& b, std::string_view s) { b.insert(b.end(), s.begin(), s.end()); }
inline void put(Bytes& b, View v) { b.insert(b.end(), v.begin(), v.end()); }

} // namespace djsync
