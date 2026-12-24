#pragma once
#include "app/format.hpp"
#include "ui/draw.hpp"
#include <array>
#include <deque>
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
    float length = 0;      // seconds
    bool guessed = false;  // no length in the file: it only sets the scale and is not shown
    Pads serato, rekordbox;
    // One bit per pad: what the next sync writes, and pads that both programs changed.
    uint8_t to_serato = 0, to_rekordbox = 0, conflict = 0;
    std::string comment, rekordbox_comment;
    bool copy_comment = false; // Serato's goes to rekordbox
    State state = State::synced;
    std::string note;      // why it is blocked, in plain words
    std::string file;
    bool can_start_fresh = false;
};
enum class Program { serato, rekordbox };
enum class Phase { loading, unavailable, ready, syncing, done };
struct Library {
    int64_t id = 0;
    std::string name, folder, synced; // `synced`: when, in UTC, or empty
    std::vector<Track> tracks;
    std::string notice;               // something about the DJ programs the user should know
    bool notice_warns = false;
    bool queued = false;              // synced, but cues for rekordbox wait until it closes
    Work waiting;                     // what that is
};
struct Counts { int tracks = 0, to_sync = 0, conflicts = 0, skipped = 0, missing = 0; Work work; }; // `work`: still to write

class LibraryView {
public:
    Library lib;
    Phase phase = Phase::ready;
    std::string stage;                // what is being done, while loading or syncing
    int done = 0, total = 0;
    float part = 0;                   // of all the work
    struct Outcome { Work work; int conflicts = 0; bool stopped = false; };
    std::optional<Outcome> outcome;   // of the sync that just ended
    std::string held;                 // "34 tracks": the next sync would delete cues from so many, and waits for the user's yes
    Program primary = Program::serato;
    std::function<void()> on_sync, on_stop, on_retry, on_back, on_export;
    std::function<void(const Track&, Program)> on_choose;
    std::function<void(const Track&)> on_retry_track, on_start_fresh;

    void changed();                   // after `lib` was replaced by something else
    void replace(Library&& now);      // the same folder, read again: what is on screen stays where it is
    void track_synced(Track now);     // the engine wrote this track: its cues travel across
    void finish(Library&& now, bool synced); // once every cue has left
    float panel() const { return panel_; }
    void drop_notice(const std::string& text); // also from a result that is still waiting to be shown
    void tick(bool visible);          // every frame
    void select(int track, bool animate);
    bool escape(); // closes the details; false if there are none open
    void set_filter(int f);
    void draw(ImRect area);
    const Counts& counts() const { return count_; }
    bool settled() const { return queue_.empty() && !after_; }

private:
    struct Flight { ui::Spring pad[8]; uint8_t up = 0, down = 0; Pads before; double start = 0; int seen = 0; };
    std::vector<int> shown_;          // track indexes that pass the filter and the search
    std::unordered_map<int, Flight> flights_;
    std::unordered_map<std::string, int> index_; // by file
    std::deque<Track> queue_;         // written, but not shown yet
    std::optional<Library> after_;
    bool after_synced_ = false;
    Counts count_;
    int filter_ = 0, selected_ = -1, frame_ = 0, drawn_ = -10;
    char query_[128] = "";
    ui::Scroller scroll_;
    double glide_until_ = 0, reveal_until_ = 0;
    std::unordered_map<int, double> fresh_; // rows fading in, and since when
    struct Columns { float title, title_w, length, rail, rail_w, status, status_w; } col_{};

    void recount();
    void reindex();
    void apply(Track&& now, bool animate);
    void refilter(bool animate);
    void header(ImRect r);
    void notice(ImRect r, float open);
    void toolbar(ImRect r);
    void list(ImRect r);
    void row(ImDrawList* d, int track, float y, float hover, bool selected, float alpha);
    void rails(ImDrawList* d, int track, float x, float w, float cy, float alpha, bool active);
    void inspector(ImRect r);
    float panel_ = 0;                 // height of the details panel on screen
    bool says_ = false;               // the details panel has a comment to show
};

// An icon, a title, a line of text and one button in the middle of an empty area.
void message(ImRect r, const char* glyph, const char* title, const std::string& body, const char* action, const std::function<void()>& run);
void progress_line(ImGuiID id, float x0, float x1, float y, bool busy, float part);
void divider(float x0, float x1, float y);
std::string changes(const Track& t); // "2 to rekordbox"

} // namespace app
