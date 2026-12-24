#pragma once
#include "core/serato.hpp"

// The sync decisions, with no file or database access.
namespace djsync {

using serato::HotCue;
using MaybeCue = std::optional<HotCue>;

enum class Side { serato, rekordbox };

// What both programs held for one pad after the last sync. Each side keeps its own numbers, so rounding is never seen as a change.
struct Agreed {
    MaybeCue serato, rekordbox;
    bool operator==(const Agreed&) const = default;
};

struct SlotPlan {
    Agreed want;             // what both sides should hold now
    bool conflict = false;   // both sides changed; the primary program won
    bool blocked = false;    // a loop is involved: left alone
};

// `offset`: how many ms later rekordbox counts the same moment.
HotCue to_rekordbox(const HotCue& serato, const MaybeCue& current, int offset);
HotCue to_serato(const HotCue& rekordbox, const MaybeCue& current, int offset);
bool same_cue(const MaybeCue& serato, const MaybeCue& rekordbox, int offset);

// With no agreed version a missing cue is never read as a deletion.
SlotPlan plan_slot(const MaybeCue& serato, const MaybeCue& rekordbox, const std::optional<Agreed>& agreed, int offset, Side primary);

} // namespace djsync
