#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <vector>

namespace djsync {

// Tells when something changed in a set of folders, once it has been quiet there for a moment.
// It sleeps in between: Windows wakes it up. It never keeps a drive from being ejected.
class Watcher {
public:
    struct Place {
        int64_t id = 0;
        std::filesystem::path folder;
        bool music = true;  // music files here and below; otherwise only a rekordbox library right here
        bool operator==(const Place&) const = default;
    };
    // `changed` runs on the watcher's own thread, with the ID of one place.
    Watcher(std::function<void(int64_t)> changed, int quiet_ms);
    ~Watcher();
    void set(std::vector<Place> places); // folders that are missing right now are skipped: call it again when they are back

private:
    struct Inside;
    std::unique_ptr<Inside> in_;
};

} // namespace djsync
