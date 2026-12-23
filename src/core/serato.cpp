#include "core/serato.hpp"

namespace djsync::serato {

static const char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64_encode(View d) {
    std::string out;
    out.reserve(d.size() * 4 / 3 + 3);
    size_t i = 0;
    for (; i + 3 <= d.size(); i += 3) {
        uint32_t v = d[i] << 16 | d[i + 1] << 8 | d[i + 2];
        for (int s = 18; s >= 0; s -= 6) out.push_back(kAlphabet[v >> s & 63]);
    }
    if (size_t rest = d.size() - i) {
        uint32_t v = d[i] << 16 | (rest == 2 ? d[i + 1] << 8 : 0);
        out.push_back(kAlphabet[v >> 18 & 63]);
        out.push_back(kAlphabet[v >> 12 & 63]);
        if (rest == 2) out.push_back(kAlphabet[v >> 6 & 63]);
    }
    return out;
}

Bytes base64_decode(std::string_view text) {
    std::vector<uint8_t> six;
    six.reserve(text.size());
    for (char c : text) {
        if (c == '\n' || c == '\r') continue;
        if (c == '=') break;
        uint8_t v;
        if (c >= 'A' && c <= 'Z') v = uint8_t(c - 'A');
        else if (c >= 'a' && c <= 'z') v = uint8_t(c - 'a' + 26);
        else if (c >= '0' && c <= '9') v = uint8_t(c - '0' + 52);
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        else throw FormatError("invalid base64 character");
        six.push_back(v);
    }
    // Serato sometimes writes one character too many; the documented fix is to append an 'A'.
    if (six.size() % 4 == 1) six.push_back(0);
    Bytes out;
    out.reserve(six.size() * 3 / 4);
    uint32_t acc = 0;
    int bits = 0;
    for (uint8_t v : six) {
        acc = acc << 6 | v;
        bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back(uint8_t(acc >> bits)); }
    }
    return out;
}

Markers2 parse_markers2(View tag) {
    Markers2 m;
    m.tag_size = tag.size();
    Reader r(tag);
    if (r.u8() != 1 || r.u8() != 1) throw FormatError("Markers2: unknown version");
    while (r.left()) {
        uint8_t c = r.u8();
        if (!c) break;
        m.text.push_back(char(c));
    }
    Bytes d = base64_decode(m.text);
    if (d.empty()) return m;
    Reader e(d);
    if (e.u8() != 1 || e.u8() != 1) throw FormatError("Markers2: unknown inner version");
    while (e.left()) {
        size_t at = e.pos();
        if (d[at] == 0) { View t = e.take(e.left()); m.tail.assign(t.begin(), t.end()); break; }
        Entry x;
        x.type = e.cstr();
        View v = e.take(e.be32());
        x.data.assign(v.begin(), v.end());
        m.entries.push_back(std::move(x));
    }
    return m;
}

Bytes encode_markers2(const Markers2& m) {
    Bytes in{1, 1};
    for (auto& e : m.entries) {
        put(in, e.type);
        in.push_back(0);
        put_be32(in, uint32_t(e.data.size()));
        put(in, View(e.data));
    }
    put(in, View(m.tail));
    std::string b = base64_encode(in);
    Bytes out{1, 1};
    for (size_t i = 0; i < b.size(); i += 72) {
        if (i) out.push_back('\n');
        put(out, std::string_view(b).substr(i, 72));
    }
    if (out.size() < 470) out.resize(470, 0);
    else out.push_back(0);
    return out;
}

std::vector<Cue> Markers2::cues() const {
    std::vector<Cue> out;
    for (auto& e : entries) {
        bool looped = e.type == "CUELOOP";
        if (e.type != "CUE" && !looped) continue;
        Reader r(e.data);
        Cue c;
        r.u8(); c.index = r.u8(); c.ms = int32_t(r.be32());
        if (looped) c.loop_end = int32_t(r.be32());
        r.u8(); c.rgb = r.be24();
        if (!looped) r.take(2);
        c.name = r.cstr();
        out.push_back(c);
    }
    return out;
}

std::vector<Loop> Markers2::loops() const {
    std::vector<Loop> out;
    for (auto& e : entries) {
        if (e.type != "LOOP") continue;
        Reader r(e.data);
        Loop l;
        r.u8(); l.index = r.u8(); l.start = int32_t(r.be32()); l.end = int32_t(r.be32()); r.take(4);
        l.argb = r.be32(); r.u8(); l.locked = r.u8() != 0; l.name = r.cstr();
        out.push_back(l);
    }
    return out;
}

uint32_t serato32_decode(View f) {
    uint32_t w = f[0], x = f[1], y = f[2], z = f[3];
    uint32_t c = (z & 0x7F) | (y & 1) << 7;
    uint32_t b = (y & 0x7F) >> 1 | (x & 3) << 6;
    uint32_t a = (x & 0x7F) >> 2 | (w & 7) << 5;
    return a << 16 | b << 8 | c;
}

std::array<uint8_t, 4> serato32_encode(uint32_t v) {
    return {uint8_t(v >> 21 & 7), uint8_t(v >> 14 & 0x7F), uint8_t(v >> 7 & 0x7F), uint8_t(v & 0x7F)};
}

Markers1 parse_markers1(View tag) {
    Reader r(tag);
    Markers1 m;
    m.v0 = r.u8();
    m.v1 = r.u8();
    if (m.v0 != 2 || m.v1 != 5) throw FormatError("Markers_: unknown version");
    uint32_t n = r.be32();
    if (n > 64) throw FormatError("Markers_: unreasonable entry count");
    for (uint32_t i = 0; i < n; i++) {
        View v = r.take(22);
        OldMarker k;
        k.raw.assign(v.begin(), v.end());
        if (v[0] == 0) k.start = int32_t(serato32_decode(v.subspan(1, 4)));
        if (v[5] == 0) k.end = int32_t(serato32_decode(v.subspan(6, 4)));
        k.rgb = serato32_decode(v.subspan(16, 4));
        k.type = v[20];
        k.locked = v[21];
        m.markers.push_back(std::move(k));
    }
    View f = r.take(r.left());
    m.footer.assign(f.begin(), f.end());
    return m;
}

Markers1 parse_markers1_mp4(View tag) {
    Reader r(tag);
    Markers1 m;
    m.v0 = r.u8();
    m.v1 = r.u8();
    if (m.v0 != 2 || m.v1 != 5) throw FormatError("Markers_: unknown version");
    uint32_t n = r.be32();
    if (n > 64) throw FormatError("Markers_: unreasonable entry count");
    for (uint32_t i = 0; i < n; i++) {
        View v = r.take(19);
        Reader e(v);
        OldMarker k;
        k.raw.assign(v.begin(), v.end());
        int32_t s = int32_t(e.be32()), t = int32_t(e.be32());
        e.take(6);
        k.rgb = e.be24();
        k.type = e.u8();
        k.locked = e.u8();
        // -1 is both "not set" and a possible position, so an unused slot is judged by its type as well.
        if (s != -1 || k.type == 1) k.start = s;
        if (t != -1) k.end = t;
        m.markers.push_back(std::move(k));
    }
    View f = r.take(r.left());
    m.footer.assign(f.begin(), f.end());
    return m;
}

} // namespace djsync::serato
