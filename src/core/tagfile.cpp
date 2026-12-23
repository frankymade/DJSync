#include "core/tagfile.hpp"
#include "core/serato.hpp"
#include <algorithm>
#include <cctype>
#include <fstream>

namespace djsync {
namespace {

class File {
public:
    explicit File(const std::filesystem::path& p) : f_(p, std::ios::binary) {
        if (!f_) throw std::runtime_error("cannot open file");
        f_.seekg(0, std::ios::end);
        size_ = uint64_t(f_.tellg());
    }
    uint64_t size() const { return size_; }
    Bytes read(uint64_t at, uint64_t n) {
        if (at > size_ || n > size_ - at) throw FormatError("data ends too early");
        Bytes b(static_cast<size_t>(n));
        f_.seekg(std::streamoff(at));
        f_.read(reinterpret_cast<char*>(b.data()), std::streamsize(n));
        if (uint64_t(f_.gcount()) != n) throw std::runtime_error("read failed");
        return b;
    }

private:
    std::ifstream f_;
    uint64_t size_ = 0;
};

std::string fourcc(View v) { return std::string(v.begin(), v.begin() + 4); }

uint32_t syncsafe(View v) { return uint32_t(v[0] & 127) << 21 | uint32_t(v[1] & 127) << 14 | uint32_t(v[2] & 127) << 7 | (v[3] & 127); }

Bytes unsync(View v) {
    Bytes o;
    for (size_t i = 0; i < v.size(); i++) {
        o.push_back(v[i]);
        if (v[i] == 0xFF && i + 1 < v.size() && v[i + 1] == 0) i++;
    }
    return o;
}

void store(SeratoTags& t, const std::string& name, Bytes data) {
    t.names.push_back(name);
    auto set = [&](std::optional<Bytes>& slot) {
        if (slot) t.notes.push_back("duplicate " + name + " (first one used)");
        else slot = std::move(data);
    };
    if (name == "Serato Markers_") set(t.markers1);
    else if (name == "Serato Markers2") set(t.markers2);
}

// Skips one text string in the given ID3 encoding and returns it as Latin-1/UTF-8 bytes.
std::string id3_text(Reader& r, uint8_t enc) {
    if (enc == 0 || enc == 3) return r.cstr();
    std::string s;
    for (;;) {
        View u = r.take(2);
        if (!u[0] && !u[1]) return s;
        if ((u[0] == 0xFF && u[1] == 0xFE) || (u[0] == 0xFE && u[1] == 0xFF)) continue;
        s.push_back(char(u[0] ? u[0] : u[1]));
    }
}

void parse_id3(View tag, SeratoTags& t) {
    if (tag.size() < 10 || tag[0] != 'I' || tag[1] != 'D' || tag[2] != '3') throw FormatError("no ID3 header");
    int ver = tag[3];
    uint8_t flags = tag[5];
    t.id3_version = "2." + std::to_string(ver);
    if (ver != 3 && ver != 4) { t.notes.push_back("ID3 version not supported"); return; }
    View body = tag.subspan(10, std::min<size_t>(syncsafe(tag.subspan(6, 4)), tag.size() - 10));
    Bytes plain;
    if ((flags & 0x80) && ver == 3) { plain = unsync(body); body = plain; t.notes.push_back("whole tag unsynchronised"); }
    Reader r(body);
    if (flags & 0x40) {
        View s = r.take(4);
        r.take(ver == 4 ? syncsafe(s) - 4 : (uint32_t(s[0]) << 24 | uint32_t(s[1]) << 16 | uint32_t(s[2]) << 8 | s[3]));
        t.notes.push_back("extended header");
    }
    auto id_ok = [](View v) { return std::all_of(v.begin(), v.begin() + 4, [](uint8_t c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }); };
    while (r.left() >= 10) {
        View h = r.take(10);
        if (h[0] == 0) break;
        if (!id_ok(h)) { t.notes.push_back("unreadable frame, stopped"); break; }
        uint32_t raw = uint32_t(h[4]) << 24 | uint32_t(h[5]) << 16 | uint32_t(h[6]) << 8 | h[7];
        uint32_t n = raw;
        if (ver == 4) {
            n = syncsafe(h.subspan(4, 4));
            // Some programs write plain sizes into v2.4 tags. Accept that only if the next frame then lines up.
            if (raw != n) {
                auto lines_up = [&](uint32_t k) {
                    size_t at = r.pos() + k;
                    return at == body.size() || (at < body.size() && (body[at] == 0 || (at + 4 <= body.size() && id_ok(body.subspan(at, 4)))));
                };
                if (!lines_up(n) && lines_up(raw)) { n = raw; t.notes.push_back("v2.4 frame with a plain size"); }
            }
        }
        View f = r.take(n);
        if (fourcc(h) != "GEOB") continue;
        uint8_t ff = h[9];
        bool packed = ver == 4 ? (ff & 0x0C) != 0 : (ff & 0xC0) != 0;
        if (packed) { t.notes.push_back("compressed or encrypted GEOB skipped"); continue; }
        Bytes fixed;
        if (ver == 4) {
            if (ff & 0x40) f = f.subspan(1);
            if (ff & 0x01) f = f.subspan(4);
            if (ff & 0x02) { fixed = unsync(f); f = fixed; }
        }
        Reader g(f);
        uint8_t enc = g.u8();
        g.cstr();
        id3_text(g, enc);
        std::string desc = id3_text(g, enc);
        if (desc.rfind("Serato ", 0) != 0) continue;
        if (enc != 0) t.notes.push_back(desc + ": text encoding " + std::to_string(enc));
        View data = g.take(g.left());
        store(t, desc, Bytes(data.begin(), data.end()));
    }
}

// FLAC and M4A wrap the tag: mime type, 00, name, 00, data; then base64.
void store_wrapped(SeratoTags& t, const std::string& key, std::string_view text) {
    // Fields that do not follow the wrapper are listed by name only.
    try {
        Bytes d = serato::base64_decode(text.substr(0, text.find('\0')));
        Reader r(d);
        if (r.cstr() != "application/octet-stream") { t.names.push_back(key); return; }
        r.cstr();
        std::string name = r.cstr();
        View v = r.take(r.left());
        store(t, name, Bytes(v.begin(), v.end()));
    } catch (const FormatError&) {
        t.names.push_back(key);
        t.notes.push_back(key + ": wrapper not understood");
    }
}

void parse_flac(File& f, uint64_t at, SeratoTags& t) {
    at += 4;
    for (bool last = false; !last;) {
        Bytes h = f.read(at, 4);
        last = h[0] & 0x80;
        uint32_t n = uint32_t(h[1]) << 16 | uint32_t(h[2]) << 8 | h[3];
        at += 4;
        if ((h[0] & 0x7F) == 4) {
            Bytes b = f.read(at, n);
            Reader r(b);
            r.take(r.le32());
            for (uint32_t i = r.le32(); i; i--) {
                View c = r.take(r.le32());
                std::string_view s(reinterpret_cast<const char*>(c.data()), c.size());
                size_t eq = s.find('=');
                if (eq == s.npos) continue;
                std::string key(s.substr(0, eq));
                std::transform(key.begin(), key.end(), key.begin(), [](unsigned char ch) { return char(std::toupper(ch)); });
                if (key.rfind("SERATO_", 0) == 0) store_wrapped(t, key, s.substr(eq + 1));
            }
        }
        at += n;
    }
}

void parse_mp4(File& f, uint64_t at, uint64_t end, SeratoTags& t) {
    while (end - at >= 8) {
        Bytes h = f.read(at, 8);
        Reader r(h);
        uint64_t n = r.be32();
        std::string type = fourcc(View(h).subspan(4));
        uint64_t head = 8;
        if (n == 1) { Bytes x = f.read(at + 8, 8); n = Reader(x).be64(); head = 16; }
        else if (n == 0) n = end - at;
        if (n < head || n > end - at) throw FormatError("MP4: bad atom size");
        if (type == "moov" || type == "udta" || type == "ilst") parse_mp4(f, at + head, at + n, t);
        else if (type == "meta") parse_mp4(f, at + head + 4, at + n, t);
        else if (type == "----") {
            Bytes b = f.read(at + head, n - head);
            Reader a(b);
            std::string mean, name;
            Bytes data;
            while (a.left() >= 8) {
                uint32_t k = a.be32();
                std::string ty = fourcc(a.take(4));
                if (k < 8) throw FormatError("MP4: bad atom size");
                View v = a.take(k - 8);
                if (ty == "mean" && v.size() >= 4) mean.assign(v.begin() + 4, v.end());
                else if (ty == "name" && v.size() >= 4) name.assign(v.begin() + 4, v.end());
                else if (ty == "data" && v.size() >= 8) data.assign(v.begin() + 8, v.end());
            }
            if (mean == "com.serato.dj")
                store_wrapped(t, name, std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
        }
        at += n;
    }
}

} // namespace

SeratoTags read_serato_tags(const std::filesystem::path& p) {
    File f(p);
    SeratoTags t;
    if (f.size() < 12) throw FormatError("file is too small");
    Bytes h = f.read(0, 12);
    std::string a = fourcc(h), c = fourcc(View(h).subspan(8));
    uint64_t at = 0;
    if (a.rfind("ID3", 0) == 0) {
        uint64_t n = 10ull + syncsafe(View(h).subspan(6, 4));
        Bytes tag = f.read(0, std::min(n, f.size()));
        parse_id3(tag, t);
        at = n + ((h[5] & 0x10) ? 10 : 0);
        if (f.size() >= at + 4 && fourcc(f.read(at, 4)) == "fLaC") {
            t.container = "flac";
            t.notes.push_back("ID3 tag in front of FLAC data");
            parse_flac(f, at, t);
            return t;
        }
    }
    if (a == "fLaC") { t.container = "flac"; parse_flac(f, 0, t); return t; }
    if (a == "OggS") { t.container = "ogg"; t.notes.push_back("OGG is not supported"); return t; }
    if (fourcc(View(h).subspan(4)) == "ftyp") { t.container = "m4a"; parse_mp4(f, 0, f.size(), t); return t; }
    bool wav = a == "RIFF" && c == "WAVE", aiff = a == "FORM" && (c == "AIFF" || c == "AIFC");
    if (wav || aiff) {
        t.container = wav ? "wav" : "aiff";
        for (at = 12; at + 8 <= f.size();) {
            Bytes ch = f.read(at, 8);
            Reader r(View(ch).subspan(4));
            uint64_t n = wav ? r.le32() : r.be32();
            std::string id = fourcc(ch);
            if (id == "ID3 " || id == "id3 ") {
                t.notes.push_back("ID3 chunk id '" + id + "'");
                Bytes tag = f.read(at + 8, n);
                parse_id3(tag, t);
            }
            at += 8 + n + (n & 1);
        }
        return t;
    }
    t.container = "mp3";
    t.audio_offset = at;
    return t;
}

} // namespace djsync
