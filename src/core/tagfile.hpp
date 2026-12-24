#pragma once
#include "core/bytes.hpp"
#include <filesystem>
#include <optional>

namespace djsync {

struct SeratoTags {
    std::string container;              // mp3, aiff, wav, flac, m4a, ogg
    std::string id3_version;            // "2.3", "2.4", or empty
    std::optional<Bytes> markers1;      // decoded tag bytes, as an MP3 GEOB would hold them
    std::optional<Bytes> markers2;
    std::vector<std::string> names;     // every Serato tag found, in file order
    std::vector<std::string> notes;     // oddities worth reporting
    std::string title, artist;          // for showing the track; empty if the file does not say
    double seconds = 0;                 // not for MP3, which has to be counted
    uint64_t audio_offset = 0;          // MP3 only: first byte after the ID3v2 tag
};

// Opens the file read-only and never changes it. Throws on I/O or format errors.
SeratoTags read_serato_tags(const std::filesystem::path& file);

} // namespace djsync
