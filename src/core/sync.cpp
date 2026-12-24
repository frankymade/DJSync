#include "core/sync.hpp"
#include "core/library.hpp"
#include <algorithm>
#include <cstdlib>

namespace djsync {

static int32_t ms_to_rekordbox(int32_t ms, int offset) { return std::max(0, ms + offset); }
static int32_t ms_to_serato(int32_t ms, int offset) { return std::max(0, ms - offset); }
static uint32_t rgb_to_rekordbox(uint32_t rgb) { return rekordbox_rgb(nearest_rekordbox_color(rgb)); }

// Equal if converting either way gives the other. Both directions round, and positions stop at zero.
static bool same_ms(int32_t s, int32_t r, int offset) { return std::abs(ms_to_rekordbox(s, offset) - r) <= 1 || std::abs(ms_to_serato(r, offset) - s) <= 1; }
static bool same_rgb(uint32_t s, uint32_t r) { return rgb_to_rekordbox(s) == r || nearest_serato_color(r) == s; }

bool same_cue(const MaybeCue& s, const MaybeCue& r, int offset) {
    if (!s || !r) return !s && !r;
    return same_ms(s->ms, r->ms, offset) && same_rgb(s->rgb, r->rgb) && s->name == r->name;
}

// Parts that already match keep their exact value on the other side, so a rename never shifts a color or a position.
HotCue to_rekordbox(const HotCue& s, const MaybeCue& now, int offset) {
    HotCue r{s.slot, ms_to_rekordbox(s.ms, offset), rgb_to_rekordbox(s.rgb), s.name, false};
    if (now && same_ms(s.ms, now->ms, offset)) r.ms = now->ms;
    if (now && same_rgb(s.rgb, now->rgb)) r.rgb = now->rgb;
    return r;
}
HotCue to_serato(const HotCue& r, const MaybeCue& now, int offset) {
    HotCue s{r.slot, ms_to_serato(r.ms, offset), nearest_serato_color(r.rgb), r.name, false};
    if (now && same_ms(now->ms, r.ms, offset)) s.ms = now->ms;
    if (now && same_rgb(now->rgb, r.rgb)) s.rgb = now->rgb;
    return s;
}

SlotPlan plan_slot(const MaybeCue& s, const MaybeCue& r, const std::optional<Agreed>& agreed, int offset, Side primary) {
    SlotPlan p{{s, r}, false, false};
    if ((s && s->has_loop) || (r && r->has_loop)) { p.blocked = true; return p; }
    if (same_cue(s, r, offset)) return p;
    bool s_changed = agreed ? s != agreed->serato : s.has_value();
    bool r_changed = agreed ? r != agreed->rekordbox : r.has_value();
    if (!s_changed && !r_changed) return p;
    p.conflict = s_changed && r_changed;
    if (p.conflict ? primary == Side::serato : s_changed) p.want.rekordbox = s ? MaybeCue(to_rekordbox(*s, r, offset)) : std::nullopt;
    else p.want.serato = r ? MaybeCue(to_serato(*r, s, offset)) : std::nullopt;
    return p;
}

} // namespace djsync
