#pragma once
#include "core/journal.hpp"

namespace djsync {

// Hot cues as one DJ program stores them: its own positions, and its color turned into RGB.
struct LibTrack {
    std::filesystem::path file;
    std::vector<serato::HotCue> cues;
    std::string problem;              // why this track cannot be synced, in plain words; empty if it can
    std::string id;                   // the program's own ID for the track, if it has one
    bool has_tags = true;             // Serato: false when the file holds no cue tags at all
    int offset = 0;                   // Serato: how many ms later rekordbox counts the same moment
    std::string title, artist;        // for showing the track
    double seconds = 0;
    std::string comment;
};
struct LibEdit {
    std::filesystem::path file;
    std::vector<serato::CueEdit> edits;
    std::optional<RbComment> comment; // rekordbox only: DJSync never writes one to a music file
};
struct LibResult {
    std::filesystem::path file;
    bool changed = false;
    std::string error;
    bool in_use = false;              // another program has the file open; worth another try
};

// A copy of a program's database, to read from. The real file is never opened: SQLite may create side files next to it.
class PrivateCopy {
public:
    PrivateCopy(const std::filesystem::path& db, const std::filesystem::path& scratch, const char* program);
    ~PrivateCopy() { clear(); }
    PrivateCopy(const PrivateCopy&) = delete;
    PrivateCopy& operator=(const PrivateCopy&) = delete;
    std::filesystem::path file;
    std::string state;

private:
    void clear();
    std::filesystem::path dir_;
};

class LibraryProvider {
public:
    virtual ~LibraryProvider() = default;
    virtual const char* name() const = 0;
    // One entry per file, in the same order.
    virtual std::vector<LibTrack> read(const std::vector<std::filesystem::path>& files) = 0;
    virtual std::vector<LibResult> write(Snapshot& snapshot, const std::vector<LibEdit>& edits, const Tick& tick = {}) = 0;
};

class SeratoProvider : public LibraryProvider {
public:
    const char* name() const override { return "Serato DJ Pro"; }
    std::vector<LibTrack> read(const std::vector<std::filesystem::path>& files) override;
    std::vector<LibResult> write(Snapshot& snapshot, const std::vector<LibEdit>& edits, const Tick& tick = {}) override;
};

class RekordboxProvider : public LibraryProvider {
public:
    // `scratch` holds short-lived private copies of the database.
    RekordboxProvider(std::filesystem::path db, std::filesystem::path scratch) : db_(std::move(db)), scratch_(std::move(scratch)) {}
    const char* name() const override { return "rekordbox"; }
    std::vector<LibTrack> read(const std::vector<std::filesystem::path>& files) override;
    std::vector<LibResult> write(Snapshot& snapshot, const std::vector<LibEdit>& edits, const Tick& tick = {}) override;
    // The library rekordbox itself is set to use, or empty if it is not installed.
    static std::filesystem::path find_database();
    std::vector<std::string> track_paths(); // of the whole collection, as rekordbox stores them
    // After either: why this database may only be read, or empty.
    const std::string& read_only() const { return read_only_; }

private:
    std::vector<RbTrack> tracks();
    std::filesystem::path db_, scratch_;
    std::string read_only_, state_;
};

inline const std::string kNotInCollection = "not in the rekordbox collection";
std::string quick_state(const std::filesystem::path& db);    // sizes and times of the database and its log
std::string path_key(const std::filesystem::path& p);       // equal for two spellings of one Windows path
uint32_t rekordbox_rgb(std::optional<int> color_table);     // no color of its own: rekordbox's default green
int nearest_rekordbox_color(uint32_t rgb);
uint32_t nearest_serato_color(uint32_t rgb);

} // namespace djsync
