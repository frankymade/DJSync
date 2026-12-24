#pragma once
#include "core/engine.hpp"

namespace djsync {

// A rekordbox XML file with the hot cues of these tracks, for the user to import. rekordbox adds the tracks itself.
void export_rekordbox_xml(const std::filesystem::path& to, const std::vector<TrackView>& tracks);

} // namespace djsync
