#pragma once
#include "core/bytes.hpp"
#include <array>
#include <optional>

namespace djsync::serato {

std::string base64_encode(View data);              // no padding, no linefeeds
std::string base64_wrapped(View data, bool pad);   // a linefeed after every 72 characters
Bytes base64_decode(std::string_view text);        // ignores linefeeds; accepts Serato's invalid lengths

// One Markers2 entry. The payload stays raw so unknown types survive unchanged.
struct Entry {
    std::string type;
    Bytes data;
};

struct Cue {
    uint8_t index = 0;
    int32_t ms = 0;                 // signed: Serato 5 stores small negative positions on M4A
    uint32_t rgb = 0;
    std::string name;
    std::optional<int32_t> loop_end; // set for a CUELOOP entry (Serato 5)
};

struct Loop {
    uint8_t index = 0;
    int32_t start = 0, end = 0;
    uint32_t argb = 0;
    bool locked = false;
    std::string name;
};

struct Markers2 {
    std::vector<Entry> entries;
    Bytes tail;            // bytes after the last entry, normally a single 00
    std::string text;      // the base64 exactly as stored, linefeeds included
    size_t tag_size = 0;   // full size of the tag including null padding

    std::vector<Cue> cues() const;
    std::vector<Loop> loops() const;
};

Markers2 parse_markers2(View tag);
Bytes encode_markers2(const Markers2& m);          // keeps the padding style and size the tag had; new tags use Serato 5's

uint32_t serato32_decode(View four);
std::array<uint8_t, 4> serato32_encode(uint32_t v24);

struct OldMarker {
    std::optional<int32_t> start, end;
    uint32_t rgb = 0;
    uint8_t type = 0;      // 0 empty cue slot, 1 cue, 3 loop
    uint8_t locked = 0;
    Bytes raw;             // the whole entry
};

struct Markers1 {
    uint8_t v0 = 0, v1 = 0;
    std::vector<OldMarker> markers;
    Bytes footer;
};

Markers1 parse_markers1(View tag);
Markers1 parse_markers1_mp4(View tag);             // 19-byte entries with plain integers
Bytes encode_markers1(const Markers1& m);          // raw entries, either size

struct HotCue {
    int slot = 0;          // pad number from 0
    int32_t ms = 0;
    uint32_t rgb = 0;
    std::string name;
    bool has_loop = false; // a CUELOOP slot: readable, not writable yet
    bool operator==(const HotCue&) const = default;
};
struct CueEdit {
    int slot = 0;
    std::optional<HotCue> to; // empty means delete
};
struct MarkerTags {
    std::optional<Bytes> markers1, markers2;
    bool operator==(const MarkerTags&) const = default;
};

constexpr int kSlots = 8;
// Both tags combined; Markers_ wins for the first five slots. Throws if the tags disagree about which slots are used.
std::vector<HotCue> hot_cues(const MarkerTags& t, bool mp4);
// The container decides whether a file without tags gets a Markers_ tag. Returns the input unchanged when nothing differs.
MarkerTags apply_edits(const MarkerTags& t, const std::string& container, const std::vector<CueEdit>& edits);
} // namespace djsync::serato
