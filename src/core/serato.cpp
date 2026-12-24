#include "core/serato.hpp"
#include <algorithm>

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

std::string base64_wrapped(View d, bool pad) {
    std::string b = base64_encode(d), out;
    while (pad && b.size() % 4) b.push_back('=');
    for (size_t i = 0; i < b.size(); i += 72) {
        if (i) out.push_back('\n');
        out.append(b, i, 72);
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
    // Older tags have no '=' and sometimes an impossible length; do not add padding to those.
    size_t chars = 0;
    for (char c : m.text) chars += c != '\n';
    bool pad = m.text.empty() || m.text.back() == '=' || chars % 4 == 0;
    Bytes out{1, 1};
    put(out, base64_wrapped(in, pad));
    out.push_back(0);
    out.resize(std::max({out.size(), m.tag_size, size_t(470)}), 0);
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

Bytes encode_markers1(const Markers1& m) {
    Bytes b{m.v0, m.v1};
    put_be32(b, uint32_t(m.markers.size()));
    for (auto& k : m.markers) put(b, View(k.raw));
    put(b, View(m.footer));
    return b;
}

static Markers1 parse_old(const Bytes& b, bool mp4) { return mp4 ? parse_markers1_mp4(b) : parse_markers1(b); }

static std::vector<HotCue> merged(const std::optional<Markers1>& one, const std::optional<Markers2>& two) {
    std::vector<HotCue> out;
    if (two)
        for (auto& c : two->cues()) {
            for (auto& o : out)
                if (o.slot == c.index) throw FormatError("two cues share one slot");
            out.push_back({c.index, c.ms, c.rgb, c.name, c.loop_end.has_value()});
        }
    if (one)
        for (int i = 0; i < 5 && i < int(one->markers.size()); i++) {
            auto& k = one->markers[i];
            auto it = std::find_if(out.begin(), out.end(), [&](auto& c) { return c.slot == i; });
            if (k.start.has_value() != (it != out.end())) throw FormatError("the two Serato cue tags disagree");
            if (it != out.end()) { it->ms = *k.start; it->rgb = k.rgb; }
        }
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.slot < b.slot; });
    return out;
}

std::vector<HotCue> hot_cues(const MarkerTags& t, bool mp4) {
    std::optional<Markers1> one;
    std::optional<Markers2> two;
    if (t.markers1) one = parse_old(*t.markers1, mp4);
    if (t.markers2) two = parse_markers2(*t.markers2);
    return merged(one, two);
}

// The empty forms below are what Serato DJ Pro 5 writes to a file that had no tags.
static Bytes empty_old(bool mp4, bool loop) {
    uint8_t type = loop ? 3 : 0;
    if (mp4) return {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0, type, 0};
    return {0x7F, 0x7F, 0x7F, 0x7F, 0x7F, 0x7F, 0x7F, 0x7F, 0x7F, 0x7F, 0, 0x7F, 0x7F, 0x7F, 0x7F, 0x7F, 0, 0, 0, 0, type, 0};
}

MarkerTags apply_edits(const MarkerTags& t, const std::string& container, const std::vector<CueEdit>& edits) {
    const bool mp4 = container == "m4a";
    std::optional<Markers1> one;
    Markers2 two;
    if (!t.markers1 && !t.markers2) {
        two.entries = {{"COLOR", {0, 0xFF, 0xFF, 0xFF}}, {"BPMLOCK", {0}}};
        if (container != "flac") {
            one.emplace();
            one->v0 = 2;
            one->v1 = 5;
            for (int i = 0; i < 14; i++) { one->markers.emplace_back(); one->markers.back().raw = empty_old(mp4, i >= 5); }
            one->footer = mp4 ? Bytes{0, 0xFF, 0xFF, 0xFF} : Bytes{7, 0x7F, 0x7F, 0x7F};
        }
    } else {
        if (!t.markers2) throw FormatError("only the older Serato cue tag is present");
        two = parse_markers2(*t.markers2);
        if (t.markers1) one = parse_old(*t.markers1, mp4);
    }
    if (one && one->markers.size() < 5) throw FormatError("Markers_: too few entries");

    auto now = merged(one, two);
    bool changed = false;
    for (auto& e : edits) {
        if (e.slot < 0 || e.slot >= kSlots) throw FormatError("Serato has 8 hot cue slots");
        auto old = std::find_if(now.begin(), now.end(), [&](auto& c) { return c.slot == e.slot; });
        bool had = old != now.end();
        if (had && old->has_loop) throw FormatError("cue " + std::to_string(e.slot + 1) + " holds a loop, which DJSync cannot change yet");
        if (!e.to && !had) continue;
        HotCue want = e.to ? *e.to : HotCue{};
        want.slot = e.slot;
        if (e.to && had && want == *old) continue;
        if (want.name.find('\0') != std::string::npos) throw FormatError("a cue name contains an invalid character");
        if (want.ms < 0 && !mp4) throw FormatError("a cue cannot start before the track");
        changed = true;

        auto is_cue = [](const Entry& x) { return (x.type == "CUE" || x.type == "CUELOOP") && x.data.size() > 1; };
        auto at = std::find_if(two.entries.begin(), two.entries.end(), [&](auto& x) { return is_cue(x) && x.data[1] == e.slot; });
        if (!e.to) two.entries.erase(at);
        else {
            Bytes d{0, uint8_t(e.slot)};
            put_be32(d, uint32_t(want.ms));
            // Keep the two spots whose meaning is unknown when the cue already exists.
            d.push_back(had ? at->data[6] : 0);
            d.push_back(uint8_t(want.rgb >> 16));
            d.push_back(uint8_t(want.rgb >> 8));
            d.push_back(uint8_t(want.rgb));
            d.push_back(had ? at->data[10] : 0);
            d.push_back(had ? at->data[11] : 0);
            put(d, want.name);
            d.push_back(0);
            if (had) at->data = d;
            else {
                auto pos = two.entries.begin();
                if (pos != two.entries.end() && pos->type == "COLOR") ++pos;
                for (auto i = two.entries.begin(); i != two.entries.end(); ++i)
                    if (is_cue(*i) && i->data[1] < e.slot) pos = i + 1;
                two.entries.insert(pos, Entry{"CUE", d});
            }
        }
        if (one && e.slot < 5) {
            Bytes& r = one->markers[e.slot].raw;
            uint8_t locked = r.back();
            if (!e.to) r = empty_old(mp4, false);
            else {
                if (!had) r = empty_old(mp4, false);
                uint32_t ms = uint32_t(want.ms);
                if (mp4) {
                    for (int i = 0; i < 4; i++) r[i] = uint8_t(ms >> (24 - 8 * i));
                    for (int i = 0; i < 3; i++) r[14 + i] = uint8_t(want.rgb >> (16 - 8 * i));
                    r[17] = 1;
                } else {
                    if (ms > 0xFFFFFF) throw FormatError("the cue is too far into the track for this tag");
                    auto p = serato32_encode(ms), c = serato32_encode(want.rgb);
                    r[0] = 0;
                    std::copy(p.begin(), p.end(), r.begin() + 1);
                    std::copy(c.begin(), c.end(), r.begin() + 16);
                    r[20] = 1;
                }
                if (had) r.back() = locked;
            }
        }
        if (had) now.erase(old);
        if (e.to) { want.has_loop = false; now.push_back(want); }
    }
    if (!changed) return t;
    MarkerTags out;
    out.markers2 = encode_markers2(two);
    if (one) out.markers1 = encode_markers1(*one);
    std::sort(now.begin(), now.end(), [](auto& a, auto& b) { return a.slot < b.slot; });
    if (hot_cues(out, mp4) != now) throw FormatError("the new Serato tag did not read back correctly");
    return out;
}

} // namespace djsync::serato
