#pragma once
#include <filesystem>
#include <string>
#include <vector>

// Finds what a new user would otherwise have to look for: the libraries of both programs, and the folders their music is in.
namespace djsync {

// Serato's own library, or empty. It is only read, to suggest folders: Serato keeps cues in the music files.
std::filesystem::path find_serato_library();
// Where the tracks of a Serato library are, as full paths. Reads a private copy made in `scratch`. Throws if it is not such a library.
std::vector<std::string> serato_track_paths(const std::filesystem::path& library, const std::filesystem::path& scratch);

struct FolderHint {
    std::filesystem::path folder;
    int serato = 0, rekordbox = 0; // tracks each library has in it and below
};
// The folders that hold these tracks: the ones that hold everything first, then the largest inside them. Only folders that exist now.
std::vector<FolderHint> suggest_folders(const std::vector<std::string>& serato, const std::vector<std::string>& rekordbox, size_t most);

} // namespace djsync
