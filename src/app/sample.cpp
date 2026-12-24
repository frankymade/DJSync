#include "app/app.hpp"
#include <random>

namespace app {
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
    lib = {"House 2026", "D:\\Music\\House 2026", "Synced 2 hours ago", {}};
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
        if (kind == 6) { t.state = State::blocked; t.note = "This kind of M4A is not supported yet."; t.rekordbox = {}; }
        lib.tracks.push_back(std::move(t));
    }
}

SampleSync::SampleSync(LibraryView& v) : view_(v) {
    v.on_sync = [this] {
        queue_.clear();
        for (size_t i = 0; i < view_.lib.tracks.size(); i++) if (view_.lib.tracks[i].state == State::pending) queue_.push_back(i);
        std::reverse(queue_.begin(), queue_.end());
        view_.done = 0;
        view_.total = int(queue_.size());
        view_.phase = queue_.empty() ? Phase::done : Phase::syncing;
        wait_ = 0.35f;
    };
    v.on_stop = [this] { queue_.clear(); view_.phase = Phase::ready; };
}
void SampleSync::step(float dt) {
    if (view_.phase != Phase::syncing) return;
    ui::anim::keep_moving();
    for (wait_ -= dt; wait_ <= 0 && !queue_.empty(); wait_ += queue_.size() > 80 ? 0.02f : 0.07f) {
        view_.track_synced(queue_.back());
        queue_.pop_back();
        view_.done++;
    }
    if (queue_.empty() && wait_ <= -0.4f) view_.phase = Phase::done;
}

} // namespace app
