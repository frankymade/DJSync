#pragma once
#include "core/serato.hpp"
#include "core/tagfile.hpp"
#include "core/win.hpp"
#include <functional>

namespace djsync {

// Replaces `remove` bytes at offset `at` of the file being changed.
struct Splice {
    uint64_t at = 0, remove = 0;
    Bytes insert;
};

// What must stay the same when cues change.
struct Fingerprint {
    std::string container;
    Sha audio{};                       // the audio payload
    Sha others{};                      // every other tag, picture and chunk, in order
    std::vector<int64_t> chunk_offsets; // M4A: audio chunk positions relative to the audio data
    bool operator==(const Fingerprint&) const = default;
};
Fingerprint fingerprint(const std::filesystem::path& file);

// Works out the byte changes. Throws FormatError for any layout DJSync does not recognise.
std::vector<Splice> plan_tags(const std::filesystem::path& file, const serato::MarkerTags& want);

Sha hash_spliced(const std::filesystem::path& file, const std::vector<Splice>& splices);
std::vector<Splice> invert(const std::filesystem::path& file, const std::vector<Splice>& splices);

struct FileChange {
    std::filesystem::path path;
    Sha before{}, after{};
    std::vector<Splice> undo;           // turns the new file back into the old one
    serato::MarkerTags old_tags, new_tags;
};

// Called with the full change before the file is touched. Throwing cancels the write.
using BeforeWrite = std::function<void(const FileChange&)>;

// Temp file, flush, verify, swap, verify again. On any failure the original stays or is put back.
// Returns nothing when the tags already match.
std::optional<FileChange> write_tags(const std::filesystem::path& file, const serato::MarkerTags& want, const BeforeWrite& before);
// Undoes a change exactly. The file must still be what that change left behind.
FileChange undo_change(const FileChange& change, const BeforeWrite& before);

// How much later rekordbox counts the same moment. Throws for the kinds of M4A that have not been measured.
int m4a_offset_ms(const std::filesystem::path& file);

serato::MarkerTags marker_tags(const SeratoTags& t);

} // namespace djsync
