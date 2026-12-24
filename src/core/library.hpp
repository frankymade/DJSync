#pragma once
#include "core/journal.hpp"

namespace djsync {

// Hot cues as one DJ program stores them: its own positions, and its color turned into RGB.
struct LibTrack {
    std::filesystem::path file;
    std::vector<serato::HotCue> cues;
    std::string problem;              // why this track cannot be synced, in plain words; empty if it can
};
struct LibEdit {
    std::filesystem::path file;
    std::vector<serato::CueEdit> edits;
};
struct LibResult {
    std::filesystem::path file;
    bool changed = false;
    std::string error;
};

class LibraryProvider {
public:
    virtual ~LibraryProvider() = default;
    virtual const char* name() const = 0;
    // One entry per file, in the same order.
    virtual std::vector<LibTrack> read(const std::vector<std::filesystem::path>& files) = 0;
    virtual std::vector<LibResult> write(Snapshot& snapshot, const std::vector<LibEdit>& edits) = 0;
};

class SeratoProvider : public LibraryProvider {
public:
    const char* name() const override { return "Serato DJ Pro"; }
    std::vector<LibTrack> read(const std::vector<std::filesystem::path>& files) override;
    std::vector<LibResult> write(Snapshot& snapshot, const std::vector<LibEdit>& edits) override;
};

class RekordboxProvider : public LibraryProvider {
public:
    // `scratch` holds short-lived private copies of the database.
    RekordboxProvider(std::filesystem::path db, std::filesystem::path scratch) : db_(std::move(db)), scratch_(std::move(scratch)) {}
    const char* name() const override { return "rekordbox"; }
    std::vector<LibTrack> read(const std::vector<std::filesystem::path>& files) override;
    std::vector<LibResult> write(Snapshot& snapshot, const std::vector<LibEdit>& edits) override;
    // The library rekordbox itself is set to use, or empty if it is not installed.
    static std::filesystem::path find_database();

private:
    std::vector<RbTrack> tracks() const;
    std::filesystem::path db_, scratch_;
};

std::string path_key(const std::filesystem::path& p);       // equal for two spellings of one Windows path
uint32_t rekordbox_rgb(std::optional<int> color_table);     // no color of its own: rekordbox's default green
int nearest_rekordbox_color(uint32_t rgb);
uint32_t nearest_serato_color(uint32_t rgb);

} // namespace djsync
