#include "core/library.hpp"
#include "core/mpeg.hpp"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <map>

namespace djsync {
namespace fs = std::filesystem;

// The 16 colors rekordbox offers, by ColorTableIndex. Source: see docs/FORMATS.md.
static constexpr struct { int index; uint32_t rgb; } kRekordbox[] = {
    {1, 0x305AFF}, {5, 0x50B4FF}, {9, 0x00E0FF}, {14, 0x1FA392}, {18, 0x10B176}, {22, 0x28E214}, {26, 0xA5E116}, {30, 0xB4BE04},
    {32, 0xC3AF04}, {38, 0xE0641B}, {42, 0xE62828}, {45, 0xFF127B}, {49, 0xDE44CF}, {56, 0xB432FF}, {60, 0xAA72FF}, {62, 0x6473FF}};
// Colors Serato DJ Pro has written to real files.
static constexpr uint32_t kSerato[] = {0xCC0000, 0xCC8800, 0xCCCC00, 0x00CC00, 0x00CCCC, 0x0088CC, 0x0000CC, 0x8800CC, 0xCC00CC};

// Distance in Oklab, where equal steps look about equally different.
static double distance(uint32_t a, uint32_t b) {
    auto lab = [](uint32_t c) {
        double v[3];
        for (int i = 0; i < 3; i++) {
            double x = (c >> (16 - 8 * i) & 255) / 255.0;
            v[i] = x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
        }
        double l = std::cbrt(0.4122214708 * v[0] + 0.5363325363 * v[1] + 0.0514459929 * v[2]);
        double m = std::cbrt(0.2119034982 * v[0] + 0.6806995451 * v[1] + 0.1073969566 * v[2]);
        double s = std::cbrt(0.0883024619 * v[0] + 0.2817188376 * v[1] + 0.6299787005 * v[2]);
        return std::array<double, 3>{0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s, 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
                                     0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s};
    };
    auto x = lab(a), y = lab(b);
    // The palettes differ in brightness across the board, so hue decides.
    return 0.25 * std::pow(x[0] - y[0], 2) + std::pow(x[1] - y[1], 2) + std::pow(x[2] - y[2], 2);
}

uint32_t rekordbox_rgb(std::optional<int> i) {
    for (auto& c : kRekordbox) if (i == c.index) return c.rgb;
    return 0x28E214;
}
int nearest_rekordbox_color(uint32_t rgb) {
    return std::min_element(std::begin(kRekordbox), std::end(kRekordbox), [&](auto& a, auto& b) { return distance(rgb, a.rgb) < distance(rgb, b.rgb); })->index;
}
uint32_t nearest_serato_color(uint32_t rgb) {
    return *std::min_element(std::begin(kSerato), std::end(kSerato), [&](auto a, auto b) { return distance(rgb, a) < distance(rgb, b); });
}

std::string path_key(const fs::path& p) {
    std::wstring s = fs::absolute(p).lexically_normal().make_preferred().wstring();
    CharLowerBuffW(s.data(), DWORD(s.size()));
    return utf8(s);
}

std::vector<LibTrack> SeratoProvider::read(const std::vector<fs::path>& files) {
    std::vector<LibTrack> out;
    for (auto& f : files) {
        LibTrack t{};
        t.file = f;
        try {
            SeratoTags s = read_serato_tags(f);
            t.title = s.title;
            t.artist = s.artist;
            t.comment = s.comment;
            t.seconds = s.seconds;
            if (s.container == "mp3")
                try {
                    MpegInfo m = read_mpeg_info(f, s.audio_offset);
                    t.seconds = m.frames ? double(m.frames) * m.samples_per_frame / m.sample_rate : m.bitrate ? double(fs::file_size(long_path(f)) - m.first_frame) * 8 / (m.bitrate * 1000.0) : 0;
                } catch (const std::exception&) {} // only the length is unknown then
            // A file that cannot be read is an error, never "no cues".
            t.cues = serato::hot_cues(marker_tags(s), s.container == "m4a");
            t.has_tags = s.markers1 || s.markers2;
            if (s.container == "m4a") t.offset = m4a_offset_ms(f);
            plan_tags(f, marker_tags(s)); // only recognised layouts may be written
        } catch (const std::exception& e) { t.problem = e.what(); }
        out.push_back(std::move(t));
    }
    return out;
}

std::vector<LibResult> SeratoProvider::write(Snapshot& snap, const std::vector<LibEdit>& edits, const Tick& tick) {
    std::vector<LibResult> out;
    for (auto& e : edits) {
        LibResult r{e.file, false, {}};
        try {
            SeratoTags s = read_serato_tags(e.file);
            r.changed = snap.write_tags(e.file, serato::apply_edits(marker_tags(s), s.container, e.edits)).has_value();
        } catch (const FileError& x) { r.error = x.what(); r.in_use = x.in_use();
        } catch (const std::exception& x) { r.error = x.what(); }
        out.push_back(std::move(r));
        if (tick && !tick(out.size())) break;
    }
    return out;
}

std::string quick_state(const fs::path& db) {
    std::string s;
    for (const wchar_t* x : {L"", L"-wal"}) {
        fs::path p = db;
        p += x;
        std::error_code e;
        auto n = fs::file_size(p, e);
        if (e || (*x && !n)) continue;
        s += std::to_string(n) + "@" + std::to_string(fs::last_write_time(p).time_since_epoch().count()) + " ";
    }
    return s;
}

PrivateCopy::PrivateCopy(const fs::path& db, const fs::path& scratch, const char* program) : dir_(scratch / ("read-" + new_uuid())) {
    file = dir_ / db.filename();
    fs::create_directories(dir_);
    try {
        // The program may save while this copies. A copy taken across a save is not one consistent state.
        for (int i = 0;; i++) {
            state = quick_state(db);
            copy_database(db, dir_, true);
            if (quick_state(db) == state) return;
            if (i == 4) throw std::runtime_error(std::string(program) + " is busy saving. Try again in a moment");
            fs::remove_all(dir_);
            fs::create_directories(dir_);
        }
    } catch (...) { clear(); throw; }
}
void PrivateCopy::clear() { std::error_code e; fs::remove_all(dir_, e); }

std::vector<std::string> RekordboxProvider::track_paths() {
    std::vector<std::string> v;
    for (auto& t : tracks()) if (!t.path.empty()) v.push_back(t.path);
    return v;
}
std::vector<RbTrack> RekordboxProvider::tracks() {
    PrivateCopy copy(db_, scratch_, "rekordbox");
    state_ = copy.state;
    Db d = Db::open_rekordbox(copy.file);
    read_only_ = djsync::why_read_only(d);
    return read_tracks(d);
}

std::vector<LibTrack> RekordboxProvider::read(const std::vector<fs::path>& files) {
    std::map<std::string, std::vector<RbTrack>> by;
    for (auto& t : tracks()) if (!t.path.empty()) by[path_key(from_utf8(t.path))].push_back(std::move(t));
    std::vector<LibTrack> out;
    for (auto& f : files) {
        LibTrack t{};
        t.file = f;
        auto it = by.find(path_key(f));
        if (it == by.end()) t.problem = kNotInCollection;
        else if (it->second.size() > 1) t.problem = "in the rekordbox collection twice";
        else {
            t.id = it->second[0].id;
            t.comment = it->second[0].comment;
            for (auto& c : it->second[0].cues)
                if (auto s = c.slot()) t.cues.push_back({*s, int32_t(c.in_ms), rekordbox_rgb(c.color_table), c.comment, c.out_ms != -1});
        }
        std::sort(t.cues.begin(), t.cues.end(), [](auto& a, auto& b) { return a.slot < b.slot; });
        out.push_back(std::move(t));
    }
    return out;
}

std::vector<LibResult> RekordboxProvider::write(Snapshot& snap, const std::vector<LibEdit>& edits, const Tick& tick) {
    const std::string planned = state_;
    std::map<std::string, std::vector<RbTrack>> ids;
    for (auto& t : tracks()) if (!t.path.empty()) ids[path_key(from_utf8(t.path))].push_back(std::move(t));
    if (!planned.empty() && planned != state_) throw std::runtime_error("the rekordbox library changed during the sync. Sync again");
    std::vector<LibResult> out;
    std::vector<RbTrackEdit> work;
    std::vector<size_t> at;
    for (auto& e : edits) {
        out.push_back({e.file, false, {}});
        auto it = ids.find(path_key(e.file));
        if (it == ids.end() || it->second.size() != 1) { out.back().error = it == ids.end() ? kNotInCollection : std::string("in the rekordbox collection twice"); continue; }
        RbTrackEdit t{it->second[0].id, {}, e.comment};
        for (auto& c : e.edits) {
            RbEdit r{c.slot, {}};
            if (c.to) r.to = RbValue{c.to->ms, nearest_rekordbox_color(c.to->rgb), c.to->name};
            // A pad on the default color is drawn green. Keep it on the default instead of naming that green.
            for (auto& old : it->second[0].cues) if (r.to && old.slot() == c.slot && !old.color_table && c.to->rgb == rekordbox_rgb({})) r.to->color_table.reset();
            t.edits.push_back(r);
        }
        work.push_back(t);
        at.push_back(out.size() - 1);
    }
    if (work.empty()) return out;
    auto done = snap.write_rekordbox(db_, work, tick);
    for (size_t i = 0; i < done.size(); i++) { out[at[i]].changed = done[i].any(); out[at[i]].error = done[i].error; }
    return out;
}

fs::path RekordboxProvider::find_database() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    if (!n || n >= MAX_PATH) return {};
    fs::path base = fs::path(buf) / "Pioneer", normal = base / "rekordbox" / "master.db", options = base / "rekordboxAgent" / "storage" / "options.json";
    std::error_code e;
    if (fs::exists(options, e)) {
        // ["db-path", "C:\\...\\master.db"]
        WinFile f(options, WinFile::Mode::read);
        Bytes b = f.read(0, f.size());
        std::string s(b.begin(), b.end());
        size_t k = s.find("\"db-path\"");
        size_t q = k == s.npos ? k : s.find('"', k + 9);
        if (q != s.npos) {
            std::string v;
            for (size_t i = q + 1; i < s.size() && s[i] != '"'; i++) { if (s[i] == '\\' && i + 1 < s.size()) i++; v.push_back(s[i]); }
            if (fs::path p = from_utf8(v); fs::exists(p, e)) return p;
        }
    }
    return fs::exists(normal, e) ? normal : fs::path{};
}

} // namespace djsync
