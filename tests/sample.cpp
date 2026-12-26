#include "sample.hpp"
#include <algorithm>
#include <ctime>
#include <random>

using namespace app;

namespace {
struct Named { const char *title, *artist; };
// Invented names, including the awkward ones a real library has.
const Named first[] = {
    {"Slow Voltage (Extended Mix)", "Marlo Venn"}, {"Paper Lanterns", "Ines Okoro"}, {"Undertow", "Halden & Rue"}, {"Nine Floors Up", "Cassia Bloom"},
    {"Everything We Said on the Last Train Home Before the Lights Went Out (Tomas Reyl Extended Afterhours Remix)", "Nora Falk, The Quiet Division and Tomas Reyl"},
    {"Salt Line", "Dario Menn"}, {"Kitchen Radio", "Ode Marsh"}, {"\xE5\xA4\x9C\xE3\x81\xAE\xE9\xAB\x98\xE9\x80\x9F", "\xE9\x9D\x92\xE6\xA8\xB9"}, {"Low Tide Club Tool", "Pell"},
    {"\xD0\x9D\xD0\xBE\xD1\x87\xD0\xBD\xD0\xBE\xD0\xB9 \xD0\xBF\xD0\xBE\xD0\xB5\xD0\xB7\xD0\xB4", "\xD0\x9B\xD1\x91\xD0\xB4 \xD0\xB8 \xD0\x94\xD1\x8B\xD0\xBC"},
    {"Glasshouse (Dub)", "Marlo Venn"}, {"Warm Machines", "Sela Voss"}, {"Two Left Turns", "Brightwater"}, {"Caf\xC3\xA9 Orbital", "Jos\xC3\xA9 Linde"}, {"Static Bloom", "Cassia Bloom"}, {"Harbour Lights", "Ines Okoro"},
};
const char* words[] = {"Amber", "Signal", "Hollow", "Drift", "Copper", "Night", "Ribbon", "Parallel", "Ember", "Velvet", "Northern", "Echo", "Marble", "Static", "Lunar", "Harbour"};
const char* nouns[] = {"Avenue", "Motion", "Garden", "Circuit", "Weather", "Rooms", "Season", "Mirror", "Pressure", "Return", "Company", "Letters", "Hours", "Theory"};
const char* people[] = {"Marlo Venn", "Ines Okoro", "Halden & Rue", "Cassia Bloom", "Dario Menn", "Ode Marsh", "Pell", "Sela Voss", "Brightwater", "Tomas Reyl", "Nora Falk"};
// The colors Serato gives pads 1 to 8.
constexpr ImU32 pad_color[8] = {IM_COL32(0xCC, 0, 0, 255), IM_COL32(0xCC, 0x88, 0, 255), IM_COL32(0x33, 0x55, 0xEE, 255), IM_COL32(0xCC, 0xCC, 0, 255), IM_COL32(0, 0xCC, 0x44, 255), IM_COL32(0xCC, 0, 0xCC, 255), IM_COL32(0, 0xCC, 0xCC, 255), IM_COL32(0x88, 0, 0xCC, 255)};
const char* cue_name[8] = {"Intro", "Vocal", "Break", "Drop", "Break 2", "Drop 2", "Outro", "Loop out"};
}

void fill_sample(Library& lib, int n) {
    lib.tracks.clear();
    std::mt19937 rng(7);
    auto pick = [&](int m) { return int(rng() % unsigned(m)); };
    for (int i = 0; i < n; i++) {
        Track t;
        if (i < int(std::size(first))) { t.title = first[i].title; t.artist = first[i].artist; }
        else {
            t.title = std::string(words[pick(16)]) + " " + nouns[pick(14)] + (pick(3) ? "" : pick(2) ? " (Extended Mix)" : " (Dub)");
            t.artist = people[pick(11)];
        }
        t.length = float(228 + pick(260));
        const int cues = 3 + pick(6);
        for (int p = 0; p < 8; p++) if (p < cues) {
            Cue c;
            c.at = p ? t.length * (0.03f + 0.93f * float(p) / float(cues)) + float(pick(90)) / 10 - 4.5f : 0.4f + float(pick(30)) / 10;
            c.color = pad_color[p];
            c.name = i % 5 == 3 && p > 3 ? "" : cue_name[p];
            t.serato[size_t(p)] = c;
        }
        t.rekordbox = t.serato;
        const int kind = i < 16 ? "1140112510161301"[i] - '0' : pick(12) == 0 ? 1 + pick(6) : 0;
        if (kind == 1) { t.state = State::pending; for (int p = 0; p < 8; p++) if (i % 4 == 1 ? p > 1 : i % 3 != 2 || p == 2) t.rekordbox[size_t(p)].reset(); }
        if (kind == 2) { t.state = State::pending; t.to_serato = 0b110; t.serato[1].reset(); t.serato[2].reset(); }
        if (kind == 3) { t.state = State::pending; t.to_serato = 0b010; t.serato[1].reset(); t.rekordbox[0].reset(); }
        if (kind == 4) { t.state = State::conflict; t.rekordbox[2]->at += 11.5f; }
        if (kind == 5) { t.state = State::missing; t.rekordbox = {}; }
        if (kind == 6) { t.state = State::blocked; t.note = "Serato and rekordbox time this M4A differently. Set its cues by hand."; t.rekordbox = {}; }
        for (size_t p = 0; p < 8; p++) {
            const uint8_t bit = uint8_t(1 << p);
            if (t.serato[p] == t.rekordbox[p]) t.to_serato &= uint8_t(~bit);
            else if (t.state == State::conflict) { t.conflict |= bit; t.to_rekordbox |= bit; }
            else if (t.state == State::pending && !(t.to_serato & bit)) t.to_rekordbox |= bit;
        }
        // Notes for the next mix: in both, only in Serato so far, or another one typed in rekordbox.
        if (i % 7 == 3 && t.state != State::blocked) {
            t.comment = "into " + std::string(first[i % 5].title);
            if (t.state != State::missing) t.rekordbox_comment = i % 21 == 3 ? "" : i % 42 == 10 ? "warm up only" : t.comment;
            t.copy_comment = t.state != State::missing && t.rekordbox_comment.empty();
            if (t.copy_comment && t.state == State::synced) t.state = State::pending;
        }
        t.file = "D:\\Music\\House\\" + std::to_string(i) + ".mp3";
        lib.tracks.push_back(std::move(t));
    }
}

static std::string ago(int hours) { // a time in the way the engine stores it
    const time_t t = time(nullptr) - hours * 3600;
    tm u{};
    gmtime_s(&u, &t);
    char b[40];
    strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S.000 +00:00", &u);
    return b;
}
SampleBackend::SampleBackend(App& a) : app_(a) {
    a.backend = this;
    a.started = true;
    a.offer_desktop = true;
    a.version = "0.1.0";
    a.programs.serato_installed = true;
    a.programs.serato = {"C:\\Users\\Me\\AppData\\Local\\Serato\\Library\\master.sqlite", false, 2310};
    a.programs.rekordbox = {"C:\\Users\\Me\\AppData\\Roaming\\Pioneer\\rekordbox\\master.db", false, 1486};
    a.music = {{"Music", "D:\\Music", 2104, 1448}, {"House", "D:\\Music\\House", 1248, 1210}, {"Techno", "D:\\Music\\Techno", 634, 148}, {"Sets", "E:\\Sets", 0, 38}};
    a.music_known = true;
}
LibraryView& SampleBackend::add(const char* name, const char* folder, int tracks) {
    LibraryView& v = app_.add_view(int64_t(app_.folders.size()) + 1);
    fill_sample(v.lib, tracks);
    v.lib.name = name;
    v.lib.folder = folder;
    v.lib.synced = ago(2);
    v.changed();
    v.phase = Phase::ready;
    return v;
}
void SampleBackend::fill_lists() {
    auto& tracks = app_.folders[0]->lib.tracks;
    int n = 0;
    for (auto& t : tracks) {
        if (!t.conflict || n >= 14) continue;
        ConflictRow r;
        r.kind = n < 3 ? ConflictRow::open : n < 5 ? ConflictRow::chosen : ConflictRow::settled;
        r.id = ++n;
        r.title = t.title; r.artist = t.artist; r.file = t.file; r.slot = 2; r.when = ago(n * 9);
        r.serato = t.serato[2]; r.rekordbox = t.rekordbox[2];
        if (n == 7) r.rekordbox.reset();
        r.winner = Program(n % 3 == 1);
        app_.conflicts.push_back(r);
    }
    const HistoryRow h[] = {{"a", "House", ago(2), 3, 12, 1, 0, false, true, 5}, {"b", "House", ago(3), 14, 1, 0, 0, true, true}, {"c", "Techno and other long nights out", ago(5), 0, 1, 0, 2, false, true},
        {"d", "House", ago(27), 1, 0, 0, 0, false, true}, {"e", "House", ago(30), 41, 1208, 12, 19, false, true}, {"f", "Weddings", ago(24 * 9), 0, 0, 0, 0, false, true, 64}, {"g", "Weddings", ago(24 * 400), 12, 0, 0, 0, false, false}};
    app_.history.assign(std::begin(h), std::end(h));
}
void SampleBackend::fill_preview(App& a) {
    Library l;
    fill_sample(l, 1248);
    auto& p = a.setup;
    p.step = Preview::ready;
    p.folder = "D:\\Music\\House";
    p.chosen = true;
    p.tracks = 1248;
    for (auto& t : l.tracks) {
        if (t.state == State::missing && p.lists[2].size() % 3 == 1) t.serato = {};
        const std::string name = t.title + "  \xE2\x80\x93  " + t.artist;
        p.add(name, t, Program::serato);
        if (t.state == State::blocked || t.state == State::missing) continue;
        for (int k = 0; k < 8; k++) { p.to_serato += t.to_serato >> k & 1; p.to_rekordbox += t.to_rekordbox >> k & 1; }
        p.comments += t.copy_comment;
    }
    p.sort();
}
void SampleBackend::choose(const std::string& file, uint8_t, Program winner) {
    for (auto& c : app_.conflicts) if (c.file == file && c.kind == ConflictRow::open) { c.kind = ConflictRow::chosen; c.winner = winner; }
    for (auto& f : app_.folders) for (auto& t : f->lib.tracks) if (t.file == file && t.conflict) {
        const uint8_t pads = t.conflict;
        t.conflict = 0;
        t.to_serato = winner == Program::rekordbox ? pads : uint8_t(0);
        t.to_rekordbox = winner == Program::serato ? pads : uint8_t(0);
        t.state = State::pending;
    }
}
void SampleBackend::sync(int64_t folder, bool, const std::string&, bool) {
    LibraryView* v = app_.find(folder);
    Run r{folder, {}, 0, 0.35f};
    for (auto t : v->lib.tracks) {
        if (t.state != State::pending && t.state != State::conflict) continue;
        for (size_t p = 0; p < 8; p++) { if (t.to_serato >> p & 1) t.serato[p] = t.rekordbox[p]; else if (t.to_rekordbox >> p & 1) t.rekordbox[p] = t.serato[p]; }
        t.to_serato = t.to_rekordbox = t.conflict = 0;
        if (t.copy_comment) t.rekordbox_comment = t.comment;
        t.copy_comment = false;
        t.state = State::synced;
        r.queue.push_back(std::move(t));
    }
    std::reverse(r.queue.begin(), r.queue.end());
    r.total = v->total = int(r.queue.size());
    v->done = 0;
    v->part = 0;
    v->stage = "Writing Serato cues";
    v->phase = r.queue.empty() ? Phase::done : Phase::syncing;
    if (r.total) runs_.push_back(std::move(r));
}
void SampleBackend::stop(int64_t folder) { std::erase_if(runs_, [&](auto& r) { return r.folder == folder; }); app_.find(folder)->phase = Phase::ready; }
void SampleBackend::step(float dt) {
    for (auto& r : runs_) {
        ui::anim::keep_moving();
        LibraryView& v = *app_.find(r.folder);
        for (r.wait -= dt; r.wait <= 0 && !r.queue.empty(); r.wait += r.queue.size() > 80 ? 0.02f : 0.07f) {
            v.track_synced(std::move(r.queue.back()));
            r.queue.pop_back();
            v.part = float(++v.done) / float(r.total);
        }
        if (r.queue.empty() && r.wait <= -0.4f) { v.phase = Phase::done; r.total = 0; }
    }
    std::erase_if(runs_, [](auto& r) { return !r.total; });
}
