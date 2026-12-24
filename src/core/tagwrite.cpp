#include "core/tagwrite.hpp"
#include "core/mpeg.hpp"
#include <algorithm>

namespace djsync {
namespace fs = std::filesystem;
namespace {

constexpr size_t kGrowPadding = 1024;
const char kM1[] = "Serato Markers_", kM2[] = "Serato Markers2";

uint32_t be32(View v) { return uint32_t(v[0]) << 24 | uint32_t(v[1]) << 16 | uint32_t(v[2]) << 8 | v[3]; }
uint32_t le32(View v) { return uint32_t(v[3]) << 24 | uint32_t(v[2]) << 16 | uint32_t(v[1]) << 8 | v[0]; }
uint32_t syncsafe(View v) { return uint32_t(v[0] & 127) << 21 | uint32_t(v[1] & 127) << 14 | uint32_t(v[2] & 127) << 7 | (v[3] & 127); }
Bytes bytes_be32(uint32_t v) { Bytes b; put_be32(b, v); return b; }
Bytes bytes_le32(uint32_t v) { return {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)}; }
Bytes bytes_syncsafe(uint32_t v) {
    if (v >= 1u << 28) throw FormatError("the tag would be too large");
    return {uint8_t(v >> 21 & 127), uint8_t(v >> 14 & 127), uint8_t(v >> 7 & 127), uint8_t(v & 127)};
}
std::string str(View v) { return {v.begin(), v.end()}; }
bool zeros(View v) { return std::all_of(v.begin(), v.end(), [](uint8_t b) { return b == 0; }); }

struct Chunk { std::string id; uint64_t at = 0, size = 0; };   // `at` is the start of the content

struct Shape {
    std::string container;
    uint64_t id3_at = 0, id3_size = 0;     // whole ID3 tag, header included; size 0 if there is none
    std::vector<Chunk> chunks;             // WAV, AIFF: chunks; M4A: top-level atoms (content only)
    uint64_t flac_at = 0, audio = 0;
};

uint64_t id3_length(WinFile& f, uint64_t at, uint64_t limit) {
    if (limit < 10) return 0;
    Bytes h = f.read(at, 10);
    if (str(View(h).first(3)) != "ID3") return 0;
    if (h[5] & 0x10) throw FormatError("ID3 footers are not supported");
    uint64_t n = 10ull + syncsafe(View(h).subspan(6));
    if (n > limit) throw FormatError("the ID3 tag is damaged");
    return n;
}

Shape shape_of(WinFile& f, const fs::path& p) {
    Shape s;
    const uint64_t size = f.size();
    if (size < 12) throw FormatError("the file is too small");
    Bytes h = f.read(0, 12);
    std::string a = str(View(h).first(4)), c = str(View(h).subspan(8, 4));
    if (a == "OggS") throw FormatError("OGG files are not supported");
    if (a == "fLaC") {
        s.container = "flac";
        for (uint64_t at = 4;;) {
            Bytes b = f.read(at, 4);
            at += 4 + (uint64_t(b[1]) << 16 | uint64_t(b[2]) << 8 | b[3]);
            if (b[0] & 0x80) { s.audio = at; break; }
        }
        if (s.audio >= size) throw FormatError("the FLAC file has no audio");
        return s;
    }
    if (str(View(h).subspan(4, 4)) == "ftyp") {
        s.container = "m4a";
        for (uint64_t at = 0; at < size;) {
            if (size - at < 8) throw FormatError("the M4A file ends in the middle of a block");
            Bytes b = f.read(at, 8);
            uint64_t n = be32(b), head = 8;
            if (n == 1) { Bytes x = f.read(at + 8, 8); n = Reader(x).be64(); head = 16; }
            else if (n == 0) n = size - at;
            if (n < head || n > size - at) throw FormatError("the M4A file is damaged");
            std::string id = str(View(b).subspan(4));
            if (id == "moof") throw FormatError("fragmented M4A files are not supported");
            if (id == "moov" && head != 8) throw FormatError("unusual M4A header");
            s.chunks.push_back({id, at + head, n - head});
            at += n;
        }
        auto count = [&](const char* id) { return std::count_if(s.chunks.begin(), s.chunks.end(), [&](auto& k) { return k.id == id; }); };
        if (count("moov") != 1 || count("mdat") != 1) throw FormatError("unusual M4A layout");
        return s;
    }
    bool wav = a == "RIFF" && c == "WAVE", aiff = a == "FORM" && (c == "AIFF" || c == "AIFC");
    if (wav || aiff) {
        s.container = wav ? "wav" : "aiff";
        uint64_t stated = wav ? le32(View(h).subspan(4)) : be32(View(h).subspan(4));
        if (stated + 8 != size) throw FormatError("the file's stated size is wrong");
        for (uint64_t at = 12; at < size;) {
            if (size - at < 8) throw FormatError("the file ends in the middle of a chunk");
            Bytes b = f.read(at, 8);
            uint64_t n = wav ? le32(View(b).subspan(4)) : be32(View(b).subspan(4));
            if (at + 8 + n + (n & 1) > size) throw FormatError("the file ends in the middle of a chunk");
            std::string id = str(View(b).first(4));
            if (id == "ID3 " || id == "id3 ") {
                if (s.id3_size) throw FormatError("the file has two ID3 tags");
                s.id3_at = at + 8;
                s.id3_size = n;
            }
            s.chunks.push_back({id, at + 8, n});
            at += 8 + n + (n & 1);
        }
        const char* audio = wav ? "data" : "SSND";
        if (std::count_if(s.chunks.begin(), s.chunks.end(), [&](auto& k) { return k.id == audio; }) != 1) throw FormatError("the file has no single audio chunk");
        return s;
    }
    s.container = "mp3";
    s.id3_size = id3_length(f, 0, size);
    s.audio = s.id3_size;
    if (size - s.audio < 4) throw FormatError("the MP3 file has no audio");
    std::string next = str(f.read(s.audio, 4));
    if (next == "fLaC") throw FormatError("FLAC with an ID3 tag in front is read-only for now");
    if (next.rfind("ID3", 0) == 0) throw FormatError("the file has two ID3 tags");
    read_mpeg_info(p, s.audio); // throws if this is not MPEG audio
    return s;
}

struct Frame {
    uint64_t at = 0, size = 0;    // header included, relative to the tag
    std::string serato;           // the Serato name for a GEOB frame, or empty
    size_t data = 0;              // where the Serato data starts within the frame
};
struct Id3 { int ver = 0; std::vector<Frame> frames; uint64_t end = 0; };

Id3 parse_id3_strict(View tag) {
    Id3 t;
    if (tag.size() < 10 || str(tag.first(3)) != "ID3") throw FormatError("the ID3 tag is damaged");
    t.ver = tag[3];
    if (t.ver != 3 && t.ver != 4) throw FormatError("ID3v2." + std::to_string(t.ver) + " tags are not supported");
    if (tag[5]) throw FormatError("this kind of ID3 tag is not supported");
    if (10ull + syncsafe(tag.subspan(6)) != tag.size()) throw FormatError("the ID3 tag size does not match");
    size_t at = 10;
    while (at < tag.size() && tag[at]) {
        if (tag.size() - at < 10) throw FormatError("the ID3 tag is damaged");
        View h = tag.subspan(at, 10);
        for (int i = 0; i < 4; i++)
            if (!((h[i] >= 'A' && h[i] <= 'Z') || (h[i] >= '0' && h[i] <= '9'))) throw FormatError("the ID3 tag has an unreadable frame");
        if (t.ver == 4 && ((h[4] | h[5] | h[6] | h[7]) & 0x80)) throw FormatError("the ID3 tag has a frame with a wrong size");
        uint64_t n = t.ver == 4 ? syncsafe(h.subspan(4)) : be32(h.subspan(4));
        if (n > tag.size() - at - 10) throw FormatError("the ID3 tag has a frame with a wrong size");
        Frame f{at, n + 10, {}, 0};
        if (str(h.first(4)) == "GEOB" && n > 4) {
            View b = tag.subspan(at + 10, size_t(n));
            std::string whole = str(b);
            // Serato writes encoding 0. Any other marker frame is left alone, which means the file is refused.
            size_t mime = whole.find('\0', 1), file = mime == whole.npos ? mime : whole.find('\0', mime + 1), desc = file == whole.npos ? file : whole.find('\0', file + 1);
            bool plain = b[0] == 0 && h[8] == 0 && h[9] == 0 && desc != whole.npos;
            std::string name = plain ? whole.substr(file + 1, desc - file - 1) : "";
            if (name == kM1 || name == kM2) { f.serato = name; f.data = 10 + desc + 1; }
            else if (whole.find(kM1) != whole.npos || whole.find(kM2) != whole.npos) throw FormatError("the Serato tag is stored in an unusual way");
            else {
                std::string thin;
                for (char ch : whole.substr(0, 400)) if (ch) thin.push_back(ch);
                if (thin.find("Serato Markers") != thin.npos) throw FormatError("the Serato tag is stored in an unusual way");
            }
        }
        t.frames.push_back(f);
        at += size_t(n) + 10;
    }
    t.end = at;
    if (!zeros(tag.subspan(at))) throw FormatError("the ID3 tag has unknown data after its last frame");
    return t;
}

Bytes geob(int ver, const std::string& name, const Bytes& data) {
    Bytes body{0};
    put(body, "application/octet-stream");
    body.push_back(0);
    body.push_back(0);
    put(body, name);
    body.push_back(0);
    put(body, View(data));
    Bytes f;
    put(f, "GEOB");
    put(f, View(ver == 4 ? bytes_syncsafe(uint32_t(body.size())) : bytes_be32(uint32_t(body.size()))));
    f.push_back(0);
    f.push_back(0);
    put(f, View(body));
    return f;
}

// Returns the new tag. Frames other than the two marker frames are copied byte for byte.
Bytes rebuild_id3(View tag, int new_ver, const serato::MarkerTags& want) {
    Bytes out;
    Id3 t;
    t.ver = new_ver;
    if (!tag.empty()) t = parse_id3_strict(tag);
    out = {'I', 'D', '3', uint8_t(t.ver), uint8_t(tag.empty() ? 0 : tag[4]), 0, 0, 0, 0, 0};
    bool done1 = false, done2 = false;
    for (auto& f : t.frames) {
        View raw = tag.subspan(size_t(f.at), size_t(f.size));
        if (f.serato.empty()) { put(out, raw); continue; }
        bool& done = f.serato == kM1 ? done1 : done2;
        if (done) throw FormatError("the file has the same Serato tag twice");
        done = true;
        auto& w = f.serato == kM1 ? want.markers1 : want.markers2;
        if (w) put(out, View(geob(t.ver, f.serato, *w)));
    }
    if (want.markers1 && !done1) put(out, View(geob(t.ver, kM1, *want.markers1)));
    if (want.markers2 && !done2) put(out, View(geob(t.ver, kM2, *want.markers2)));
    // Reuse the old padding when it is enough, so the audio does not move.
    out.resize(out.size() <= tag.size() ? tag.size() : out.size() + kGrowPadding + (out.size() & 1), 0);
    Bytes n = bytes_syncsafe(uint32_t(out.size() - 10));
    std::copy(n.begin(), n.end(), out.begin() + 6);
    return out;
}

// Adds the smallest set of changes that turns `was` into `now`.
void splice_diff(std::vector<Splice>& out, uint64_t at, View was, View now) {
    if (was.size() == now.size()) {
        for (size_t i = 0; i < was.size();) {
            if (was[i] == now[i]) { i++; continue; }
            size_t end = i + 1;
            for (size_t same = 0, j = end; j < was.size() && same < 64; j++) {
                if (was[j] == now[j]) same++;
                else { same = 0; end = j + 1; }
            }
            out.push_back({at + i, end - i, Bytes(now.begin() + i, now.begin() + end)});
            i = end;
        }
        return;
    }
    size_t a = 0, b = 0, m = std::min(was.size(), now.size());
    while (a < m && was[a] == now[a]) a++;
    while (b < m - a && was[was.size() - 1 - b] == now[now.size() - 1 - b]) b++;
    out.push_back({at + a, was.size() - a - b, Bytes(now.begin() + a, now.end() - b)});
}

Bytes wrap(const std::string& name, const Bytes& data) {
    Bytes b;
    put(b, "application/octet-stream");
    b.push_back(0);
    b.push_back(0);
    put(b, name);
    b.push_back(0);
    put(b, View(data));
    Bytes t;
    put(t, serato::base64_wrapped(b, true));
    t.push_back('\n');
    return t;
}

std::string upper(std::string s) {
    for (char& c : s) if (c >= 'a' && c <= 'z') c = char(c - 32);
    return s;
}

struct FlacBlock { uint8_t type; Bytes data; };
std::vector<FlacBlock> flac_blocks(View meta) {
    std::vector<FlacBlock> out;
    Reader r(meta);
    r.take(4);
    for (bool last = false; !last;) {
        uint8_t h = r.u8();
        last = h & 0x80;
        View d = r.take(r.be24());
        out.push_back({uint8_t(h & 127), Bytes(d.begin(), d.end())});
    }
    return out;
}
struct Comments { Bytes vendor; std::vector<Bytes> items; Bytes rest; };
Comments parse_comments(View d) {
    Comments c;
    Reader r(d);
    View v = r.take(r.le32());
    c.vendor.assign(v.begin(), v.end());
    for (uint32_t n = r.le32(); n; n--) { View i = r.take(r.le32()); c.items.emplace_back(i.begin(), i.end()); }
    View rest = r.take(r.left());
    c.rest.assign(rest.begin(), rest.end());
    return c;
}
bool is_flac_marker(View item) {
    const std::string key = "SERATO_MARKERS_V2=";
    return item.size() >= key.size() && upper(str(item.first(key.size()))) == key;
}

Bytes rebuild_flac(View meta, const serato::MarkerTags& want) {
    if (want.markers1) throw FormatError("FLAC has no Markers_ tag");
    auto blocks = flac_blocks(meta);
    if (std::count_if(blocks.begin(), blocks.end(), [](auto& b) { return b.type == 4; }) > 1) throw FormatError("the FLAC file has two comment blocks");
    auto it = std::find_if(blocks.begin(), blocks.end(), [](auto& b) { return b.type == 4; });
    Comments c;
    if (it == blocks.end()) { put(c.vendor, "DJSync"); it = blocks.insert(blocks.begin() + 1, FlacBlock{4, {}}); }
    else c = parse_comments(it->data);
    size_t old = it->data.size();
    std::vector<Bytes> items;
    bool done = false;
    for (auto& i : c.items) {
        if (!is_flac_marker(i)) { items.push_back(i); continue; }
        if (done) throw FormatError("the file has the same Serato tag twice");
        done = true;
        if (!want.markers2) continue;
        Bytes n(i.begin(), i.begin() + 18);
        put(n, View(wrap(kM2, *want.markers2)));
        items.push_back(n);
    }
    if (want.markers2 && !done) {
        Bytes n;
        put(n, "SERATO_MARKERS_V2=");
        put(n, View(wrap(kM2, *want.markers2)));
        items.push_back(n);
    }
    Bytes d = bytes_le32(uint32_t(c.vendor.size()));
    put(d, View(c.vendor));
    put(d, View(bytes_le32(uint32_t(items.size()))));
    for (auto& i : items) { put(d, View(bytes_le32(uint32_t(i.size())))); put(d, View(i)); }
    put(d, View(c.rest));
    if (d.size() >= 1u << 24) throw FormatError("the FLAC comments would be too large");
    it->data = d;
    // Take the difference from the padding block when there is room, so the audio does not move.
    int64_t grow = int64_t(d.size()) - int64_t(old);
    for (auto& b : blocks)
        if (b.type == 1 && zeros(b.data) && int64_t(b.data.size()) >= grow && int64_t(b.data.size()) - grow < 1 << 24) { b.data.resize(size_t(int64_t(b.data.size()) - grow), 0); break; }
    Bytes out;
    put(out, "fLaC");
    for (size_t i = 0; i < blocks.size(); i++) {
        put_be32(out, uint32_t(blocks[i].type | (i + 1 == blocks.size() ? 0x80 : 0)) << 24 | uint32_t(blocks[i].data.size()));
        put(out, View(blocks[i].data));
    }
    return out;
}

struct Atom { std::string id; Bytes data; };   // content only
std::vector<Atom> atoms(View d) {
    std::vector<Atom> out;
    Reader r(d);
    while (r.left()) {
        // Some files end a container with four zero bytes.
        if (r.left() < 8) { View v = r.take(r.left()); if (!zeros(v)) throw FormatError("the M4A tags are damaged"); out.push_back({"", Bytes(v.begin(), v.end())}); break; }
        uint32_t n = r.be32();
        std::string id = str(r.take(4));
        if (n < 8) throw FormatError("the M4A tags are damaged");
        View v = r.take(n - 8);
        out.push_back({id, Bytes(v.begin(), v.end())});
    }
    return out;
}
Bytes join(const std::vector<Atom>& v) {
    Bytes b;
    for (auto& a : v) {
        if (a.id.empty()) { put(b, View(a.data)); continue; }
        put_be32(b, uint32_t(a.data.size() + 8));
        put(b, a.id);
        put(b, View(a.data));
    }
    return b;
}
Atom* only(std::vector<Atom>& v, const char* id) {
    Atom* f = nullptr;
    for (auto& a : v)
        if (a.id == id) { if (f) throw FormatError("unusual M4A layout"); f = &a; }
    return f;
}
// "markers" or "markersv2" for a Serato marker atom, otherwise empty.
std::string serato_atom(const Atom& a) {
    if (a.id != "----") return {};
    std::string mean, name;
    for (auto& s : atoms(a.data)) {
        if (s.id == "mean" && s.data.size() >= 4) mean = str(View(s.data).subspan(4));
        if (s.id == "name" && s.data.size() >= 4) name = str(View(s.data).subspan(4));
    }
    return mean == "com.serato.dj" && (name == "markers" || name == "markersv2") ? name : "";
}
Atom make_serato_atom(const std::string& name, const std::string& tag, const Bytes& data) {
    Bytes mean(4, 0), nm(4, 0), d{0, 0, 0, 1, 0, 0, 0, 0};
    put(mean, "com.serato.dj");
    put(nm, name);
    put(d, View(wrap(tag, data)));
    return {"----", join({{"mean", mean}, {"name", nm}, {"data", d}})};
}

template <class F> void each_chunk_offset(Bytes& data, bool wide, F f) {
    Reader r(data);
    r.take(4);
    uint32_t n = r.be32();
    size_t step = wide ? 8 : 4;
    if (uint64_t(n) * step != r.left()) throw FormatError("the M4A chunk table is damaged");
    for (uint32_t i = 0; i < n; i++) {
        size_t at = 8 + i * step;
        uint64_t v = wide ? r.be64() : r.be32();
        uint64_t w = f(v);
        if (!wide && w > 0xFFFFFFFF) throw FormatError("the M4A file is too large to change");
        for (size_t k = 0; k < step; k++) data[at + k] = uint8_t(w >> (8 * (step - 1 - k)));
    }
}
template <class F> void walk_chunk_tables(std::vector<Atom>& moov, F f) {
    for (auto& a : moov) {
        if (a.id == "trak" || a.id == "mdia" || a.id == "minf" || a.id == "stbl") {
            auto kids = atoms(a.data);
            walk_chunk_tables(kids, f);
            a.data = join(kids);
        } else if (a.id == "stco" || a.id == "co64") each_chunk_offset(a.data, a.id == "co64", f);
    }
}

Bytes rebuild_moov(View content, uint64_t moov_end, const serato::MarkerTags& want) {
    auto moov = atoms(content);
    Atom* udta = only(moov, "udta");
    if (!udta) throw FormatError("the M4A file has no tag area");
    auto in_udta = atoms(udta->data);
    Atom* meta = only(in_udta, "meta");
    if (!meta || meta->data.size() < 4 || !zeros(View(meta->data).first(4))) throw FormatError("the M4A file has no tag area");
    auto in_meta = atoms(View(meta->data).subspan(4));
    Atom* ilst = only(in_meta, "ilst");
    if (!ilst) throw FormatError("the M4A file has no tag area");
    std::vector<Atom> out;
    bool done1 = false, done2 = false;
    for (auto& a : atoms(ilst->data)) {
        std::string s = serato_atom(a);
        if (s.empty()) { out.push_back(a); continue; }
        bool& done = s == "markers" ? done1 : done2;
        if (done) throw FormatError("the file has the same Serato tag twice");
        done = true;
        if (auto& w = s == "markers" ? want.markers1 : want.markers2) out.push_back(make_serato_atom(s, s == "markers" ? kM1 : kM2, *w));
    }
    if (want.markers1 && !done1) out.push_back(make_serato_atom("markers", kM1, *want.markers1));
    if (want.markers2 && !done2) out.push_back(make_serato_atom("markersv2", kM2, *want.markers2));
    size_t old = ilst->data.size();
    ilst->data = join(out);
    int64_t grow = int64_t(ilst->data.size()) - int64_t(old);
    if (grow) {
        for (auto& a : in_meta)
            if (a.id == "free" && int64_t(a.data.size()) >= grow) { a.data.resize(size_t(int64_t(a.data.size()) - grow), 0); grow = 0; break; }
        if (grow < 0 && -grow >= 8) { in_meta.push_back({"free", Bytes(size_t(-grow - 8), 0)}); grow = 0; }
    }
    Bytes m(4, 0);
    put(m, View(join(in_meta)));
    meta->data = m;
    udta->data = join(in_udta);
    if (grow) walk_chunk_tables(moov, [&](uint64_t v) { return v >= moov_end ? uint64_t(int64_t(v) + grow) : v; });
    Bytes b = join(moov);
    if (int64_t(b.size()) != int64_t(content.size()) + grow) throw FormatError("the M4A tags could not be rebuilt");
    return b;
}

// Visits everything in the tag that must not change.
void add_item(Sha256& h, std::string_view label, View v) {
    h.add(label);
    h.add(View(bytes_be32(uint32_t(v.size()))));
    if (!v.empty()) h.add(v);
}
void hash_moov(Sha256& h, View content, const std::string& path, std::vector<uint64_t>& offsets) {
    for (auto& a : atoms(content)) {
        std::string p = path + "/" + a.id;
        if (a.id == "stco" || a.id == "co64") each_chunk_offset(a.data, a.id == "co64", [&](uint64_t v) { offsets.push_back(v); return v; });
        else if (a.id == "trak" || a.id == "mdia" || a.id == "minf" || a.id == "stbl" || a.id == "udta" || a.id == "ilst") { h.add(p); hash_moov(h, a.data, p, offsets); }
        else if (a.id == "meta" && a.data.size() >= 4 && zeros(View(a.data).first(4))) { h.add(p); hash_moov(h, View(a.data).subspan(4), p, offsets); }
        else if (a.id == "free" || !serato_atom(a).empty()) continue;
        else add_item(h, p, a.data);
    }
}
void hash_range(Sha256& h, WinFile& f, uint64_t at, uint64_t n) {
    while (n) {
        Bytes b = f.read(at, std::min<uint64_t>(n, 1 << 20));
        h.add(b);
        at += b.size();
        n -= b.size();
    }
}

void apply_splices(WinFile& in, const std::vector<Splice>& s, const std::function<void(View)>& sink) {
    uint64_t at = 0, size = in.size();
    auto copy_to = [&](uint64_t end) {
        while (at < end) { Bytes b = in.read(at, std::min<uint64_t>(end - at, 1 << 20)); sink(b); at += b.size(); }
    };
    for (auto& x : s) {
        if (x.at < at || x.at + x.remove > size) throw std::logic_error("splices overlap");
        copy_to(x.at);
        if (!x.insert.empty()) sink(x.insert);
        at += x.remove;
    }
    copy_to(size);
}

std::vector<Splice> plan(WinFile& f, const fs::path& p, const serato::MarkerTags& want) {
    Shape s = shape_of(f, p);
    // Some files carry the wrong extension. Whether Serato finds cues in those is not proven.
    std::wstring x = p.extension().wstring();
    for (wchar_t& c : x) if (c >= L'A' && c <= L'Z') c += 32;
    bool fits = s.container == "mp3" ? x == L".mp3" : s.container == "wav" ? x == L".wav" : s.container == "flac" ? x == L".flac"
              : s.container == "aiff" ? x == L".aif" || x == L".aiff" : x == L".m4a" || x == L".mp4";
    if (!fits) throw FormatError("this is really " + std::string(s.container == "aiff" ? "an AIFF" : "a " + s.container) + " file with the wrong extension");
    std::vector<Splice> out;
    if (s.container == "mp3") {
        Bytes was = f.read(0, s.id3_size), now = rebuild_id3(was, 3, want);
        splice_diff(out, 0, was, now);
    } else if (s.container == "wav" || s.container == "aiff") {
        bool wav = s.container == "wav";
        auto num = [&](uint64_t v) {
            if (v > 0xFFFFFFFF) throw FormatError("the file is too large to change");
            return wav ? bytes_le32(uint32_t(v)) : bytes_be32(uint32_t(v));
        };
        Bytes was = f.read(s.id3_at, s.id3_size);
        Bytes now = rebuild_id3(was, wav ? 3 : 4, want);
        uint64_t size = f.size(), grown;
        if (s.id3_size) {
            grown = now.size() + (now.size() & 1) - (was.size() + (was.size() & 1));
            if (now.size() != was.size()) {
                splice_diff(out, 4, f.read(4, 4), num(size - 8 + grown));
                splice_diff(out, s.id3_at - 4, f.read(s.id3_at - 4, 4), num(now.size()));
            }
            // Include the pad byte that follows a chunk with an odd size.
            if (was.size() & 1) was.push_back(f.read(s.id3_at + s.id3_size, 1)[0]);
            if (now.size() & 1) now.push_back(0);
            splice_diff(out, s.id3_at, was, now);
        } else {
            Bytes chunk;
            put(chunk, wav ? "id3 " : "ID3 ");
            put(chunk, View(num(now.size())));
            put(chunk, View(now));
            if (now.size() & 1) chunk.push_back(0);
            splice_diff(out, 4, f.read(4, 4), num(size - 8 + chunk.size()));
            out.push_back({size, 0, chunk});
        }
    } else if (s.container == "flac") {
        Bytes was = f.read(0, s.audio);
        splice_diff(out, 0, was, rebuild_flac(was, want));
    } else {
        auto& m = *std::find_if(s.chunks.begin(), s.chunks.end(), [](auto& c) { return c.id == "moov"; });
        Bytes was = f.read(m.at, m.size), now = rebuild_moov(was, m.at + m.size, want);
        if (was.size() != now.size()) splice_diff(out, m.at - 8, f.read(m.at - 8, 4), bytes_be32(uint32_t(now.size() + 8)));
        splice_diff(out, m.at, was, now);
    }
    return out;
}

FileChange commit(const fs::path& p, WinFile& f, FileChange c, const std::vector<Splice>& splices, const Fingerprint* keep, const BeforeWrite& before) {
    fs::path tmp = p;
    tmp += kTempSuffix;
    uint64_t modified = f.modified(), size = f.size();
    struct Cleanup {
        const fs::path& t;
        ~Cleanup() { remove_quietly(t); }
    };
    {
        // Left over from an interrupted run. The original was never replaced, so the copy is worthless.
        remove_quietly(tmp);
        Cleanup clean{tmp}; // before `out`, so the file is closed by the time it is removed
        WinFile out(tmp, WinFile::Mode::create);
        Sha256 h;
        apply_splices(f, splices, [&](View v) { out.write(v); h.add(v); step("file half written"); });
        out.flush();
        out.close();
        c.after = h.done();
        // Check the finished copy before the original is touched.
        auto check = [&](const fs::path& q) {
            if (hash_file(q) != c.after) throw std::runtime_error("the new file did not read back correctly");
            if (!(marker_tags(read_serato_tags(q)) == c.new_tags)) throw FormatError("the cues did not read back correctly");
            if (keep && !(fingerprint(q) == *keep)) throw FormatError("something other than the cues would have changed");
        };
        check(tmp);
        step("file written");
        if (before) before(c);
        step("file recorded");
        if (f.modified() != modified || f.size() != size) throw std::runtime_error("the file changed while it was being updated");
        fs::path old = p;
        old += kOldSuffix;
        replace_file(p, tmp, old);
        f.close();
        step("file replaced");
        try {
            check(p);
        } catch (...) {
            put_back(p, old);
            throw;
        }
        remove_quietly(old);
    }
    return c;
}

std::vector<Splice> inverse(WinFile& f, const std::vector<Splice>& s) {
    std::vector<Splice> out;
    int64_t shift = 0;
    for (auto& x : s) {
        out.push_back({uint64_t(int64_t(x.at) + shift), x.insert.size(), f.read(x.at, x.remove)});
        shift += int64_t(x.insert.size()) - int64_t(x.remove);
    }
    return out;
}

} // namespace

serato::MarkerTags marker_tags(const SeratoTags& t) { return {t.markers1, t.markers2}; }

Fingerprint fingerprint(const fs::path& p) {
    WinFile f(p, WinFile::Mode::read);
    Shape s = shape_of(f, p);
    Fingerprint r;
    r.container = s.container;
    Sha256 audio, others;
    auto id3 = [&](uint64_t at, uint64_t n) {
        if (!n) return;
        Bytes tag = f.read(at, n);
        for (auto& x : parse_id3_strict(tag).frames)
            if (x.serato.empty()) add_item(others, "frame", View(tag).subspan(size_t(x.at), size_t(x.size)));
    };
    if (s.container == "mp3") {
        id3(0, s.id3_size);
        hash_range(audio, f, s.audio, f.size() - s.audio);
    } else if (s.container == "flac") {
        Bytes meta = f.read(0, s.audio);
        for (auto& b : flac_blocks(meta)) {
            if (b.type == 1) continue;
            if (b.type != 4) { add_item(others, "block", b.data); continue; }
            Comments c = parse_comments(b.data);
            for (auto& i : c.items) if (!is_flac_marker(i)) add_item(others, "comment", i);
            // A comment block DJSync had to add carries its own vendor name and nothing else.
            if (str(c.vendor) != "DJSync") add_item(others, "vendor", c.vendor);
            if (!c.rest.empty()) add_item(others, "rest", c.rest);
        }
        hash_range(audio, f, s.audio, f.size() - s.audio);
    } else if (s.container == "m4a") {
        uint64_t data = 0;
        std::vector<uint64_t> offsets;
        for (auto& c : s.chunks) {
            if (c.id == "mdat") { data = c.at; hash_range(audio, f, c.at, c.size); }
            else if (c.id == "moov") { Bytes m = f.read(c.at, c.size); hash_moov(others, m, "moov", offsets); }
            else if (c.id != "free") { others.add(c.id); hash_range(others, f, c.at, c.size); }
        }
        for (uint64_t o : offsets) r.chunk_offsets.push_back(int64_t(o) - int64_t(data));
    } else {
        for (auto& c : s.chunks) {
            if (c.at == s.id3_at && s.id3_size) { id3(c.at, c.size); continue; }
            bool a = c.id == "data" || c.id == "SSND";
            if (!a) others.add(c.id);
            hash_range(a ? audio : others, f, c.at, c.size);
        }
    }
    r.audio = audio.done();
    r.others = others.done();
    return r;
}

std::vector<Splice> plan_tags(const fs::path& p, const serato::MarkerTags& want) {
    WinFile f(p, WinFile::Mode::read);
    return plan(f, p, want);
}
Sha hash_spliced(const fs::path& p, const std::vector<Splice>& s) {
    WinFile f(p, WinFile::Mode::read);
    Sha256 h;
    apply_splices(f, s, [&](View v) { h.add(v); });
    return h.done();
}
std::vector<Splice> invert(const fs::path& p, const std::vector<Splice>& s) {
    WinFile f(p, WinFile::Mode::read);
    return inverse(f, s);
}

std::optional<FileChange> write_tags(const fs::path& p, const serato::MarkerTags& want, const BeforeWrite& before) {
    WinFile f(p, WinFile::Mode::hold);
    FileChange c;
    c.path = p;
    c.old_tags = marker_tags(read_serato_tags(p));
    c.new_tags = want;
    if (c.old_tags == want) return {};
    Fingerprint keep = fingerprint(p);
    auto splices = plan(f, p, want);
    c.before = hash_file(p);
    c.undo = inverse(f, splices);
    return commit(p, f, std::move(c), splices, &keep, before);
}

int m4a_offset_ms(const fs::path& p) {
    WinFile f(p, WinFile::Mode::read);
    Shape s = shape_of(f, p);
    int tracks = 0;
    std::optional<int> ms;
    auto find = [](const std::vector<Atom>& v, const char* id) -> const Atom* { for (auto& a : v) if (a.id == id) return &a; return nullptr; };
    for (auto& c : s.chunks) {
        if (c.id != "moov") continue;
        Bytes m = f.read(c.at, c.size);
        // iTunes can also name the delay in a tag. Whether Serato uses it has not been measured.
        const char gapless[] = "iTunSMPB";
        const bool tagged = std::search(m.begin(), m.end(), gapless, gapless + 8) != m.end();
        for (auto& trak : atoms(m)) {
            if (trak.id != "trak") continue;
            tracks++;
            auto t = atoms(trak.data);
            uint32_t skip = 0; // samples the container says to leave out
            if (const Atom* edts = find(t, "edts")) {
                auto e = atoms(edts->data);
                const Atom* elst = find(e, "elst");
                if (!elst || elst->data.size() != 20 || elst->data[0] != 0 || be32(View(elst->data).subspan(4)) != 1) continue;
                skip = be32(View(elst->data).subspan(12));
            }
            const Atom* mdia = find(t, "mdia");
            if (!mdia) continue;
            auto md = atoms(mdia->data);
            const Atom *mdhd = find(md, "mdhd"), *minf = find(md, "minf");
            if (!mdhd || !minf || mdhd->data.size() < 16 || mdhd->data[0] != 0) continue;
            auto mi = atoms(minf->data);
            const Atom* stbl = find(mi, "stbl");
            if (!stbl) continue;
            auto st = atoms(stbl->data);
            const Atom* stsd = find(st, "stsd");
            if (tagged || be32(View(mdhd->data).subspan(12)) != 44100 || !stsd || stsd->data.size() < 16 || str(View(stsd->data).subspan(12, 4)) != "mp4a") continue;
            // rekordbox counts every sample. Serato leaves out `skip` and 2112 more. Measured for these values only.
            if (skip == 0 || skip == 1024 || skip == 2112) ms = int((skip + 2112) * 1000.0 / 44100 + 0.5);
        }
    }
    if (tracks != 1 || !ms) throw FormatError("Serato and rekordbox time this kind of M4A differently, and DJSync does not know by how much yet");
    return *ms;
}

FileChange undo_change(const FileChange& was, const BeforeWrite& before) {
    WinFile f(was.path, WinFile::Mode::hold);
    if (hash_file(was.path) != was.after) throw std::runtime_error("the file has changed since then");
    if (hash_spliced(was.path, was.undo) != was.before) throw std::runtime_error("the backup does not match this file");
    FileChange c;
    c.path = was.path;
    c.before = was.after;
    c.old_tags = was.new_tags;
    c.new_tags = was.old_tags;
    c.undo = inverse(f, was.undo);
    return commit(was.path, f, std::move(c), was.undo, nullptr, before);
}

} // namespace djsync
