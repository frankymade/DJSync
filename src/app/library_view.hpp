#pragma once
#include "ui/draw.hpp"
#include <array>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// One synced folder: its tracks, with what each program has on every pad.
namespace app {

struct Cue {
    float at = 0; // seconds
    ImU32 color = 0;
    std::string name;
    bool operator==(const Cue&) const = default;
};
using Pads = std::array<std::optional<Cue>, 8>;

enum class State : uint8_t { synced, pending, waiting, conflict, missing, blocked };
struct Track {
    std::string title, artist;
    float length = 0;
    Pads serato, rekordbox;
    uint8_t to_serato = 0; // pads whose newer version is in rekordbox
    State state = State::synced;
    std::string note;      // why it is blocked, in plain words
};
enum class Phase { loading, unavailable, ready, syncing, done };
struct Library { std::string name, folder, synced; std::vector<Track> tracks; };

class LibraryView {
public:
    Library lib;
    Phase phase = Phase::ready;
    int done = 0, total = 0;          // tracks, while loading or syncing
    bool rekordbox_open = false;
    std::function<void()> on_sync, on_stop, on_retry, on_back;

    void changed();                   // after `lib` was replaced
    void track_synced(size_t i);      // the engine finished this track: its cues travel across
    void select(int track, bool animate);
    void set_filter(int f);
    void draw(ImRect area);

private:
    struct Flight { ui::Spring pad[8]; uint8_t mask = 0, to_serato = 0; Pads before; double start = 0; int seen = 0; };
    std::vector<int> shown_;          // track indexes that pass the filter and the search
    std::unordered_map<int, Flight> flights_;
    std::array<int, 4> count_{};
    int cues_ = 0;                    // still to write
    int filter_ = 0, selected_ = -1, frame_ = 0;
    char query_[128] = "";
    ui::Spring scroll_;
    float grab_ = -1;
    bool scroll_jump_ = true;
    double glide_until_ = 0;
    std::unordered_map<int, double> fresh_; // rows fading in, and since when
    struct Columns { float title, title_w, length, rail, rail_w, status, status_w; } col_{};

    void recount();
    void refilter(bool animate);
    void header(ImRect r);
    void notice(ImRect r, float open);
    void toolbar(ImRect r);
    void list(ImRect r);
    void row(ImDrawList* d, int track, float y, float hover, bool selected, float alpha);
    void rails(ImDrawList* d, int track, float x, float w, float cy, float alpha, bool active);
    void inspector(ImRect r);
    void message(ImRect r, const char* glyph, const char* title, const char* body, const char* action, const std::function<void()>& run);
};

std::string clock(float seconds, bool tenths);
std::string number(int n);

} // namespace app
