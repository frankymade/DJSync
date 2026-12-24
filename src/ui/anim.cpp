#include "ui/anim.hpp"
#include <cmath>
#include <unordered_map>

namespace ui {

void Spring::step(float dt, float duration, float bounce) {
    const float w = 2 * IM_PI / duration, z = 1 - bounce, d = x - target;
    if (z < 0.999f) {
        const float wd = w * std::sqrt(1 - z * z), e = std::exp(-z * w * dt), c = std::cos(wd * dt), s = std::sin(wd * dt);
        const float b = (v + z * w * d) / wd;
        x = target + e * (d * c + b * s);
        v = e * ((b * wd - z * w * d) * c - (d * wd + z * w * b) * s);
    } else {
        const float e = std::exp(-w * dt), b = v + w * d;
        x = target + (d + b * dt) * e;
        v = (b - w * (d + b * dt)) * e;
    }
    if (!moving()) { x = target; v = 0; }
}
bool Spring::moving() const { return std::fabs(x - target) > 0.001f || std::fabs(v) > 0.01f; }

static float bezier(float t, float x1, float y1, float x2, float y2) {
    if (t <= 0) return 0;
    if (t >= 1) return 1;
    auto at = [](float u, float a, float b) { return ((1 - 3 * b + 3 * a) * u + (3 * b - 6 * a)) * u * u + 3 * a * u; };
    float lo = 0, hi = 1, u = t;
    for (int i = 0; i < 18; i++) { (at(u, x1, x2) < t ? lo : hi) = u; u = (lo + hi) / 2; }
    return at(u, y1, y2);
}
float ease_out(float t) { return bezier(t, 0.23f, 1, 0.32f, 1); }
float ease_in_out(float t) { return bezier(t, 0.77f, 0, 0.175f, 1); }

namespace anim {
namespace {
struct Value { float from = 0, target = 0, x = 0, left = 0; Spring s; int seen = 0; };
}
struct State {
    std::unordered_map<ImGuiID, Value> values;
    float dt = 0;
    double clock = 0;
    int frame = 0;
    bool moving = false;
};
static State first, *s = &first;
State* new_state() { return new State; }
void use(State* n) { s = n ? n : &first; }

static Value& find(ImGuiID id, float target) {
    auto [it, fresh] = s->values.try_emplace(id);
    Value& v = it->second;
    // Something that was off screen has no motion to continue.
    if (fresh || v.seen < s->frame - 1) { v = {}; v.from = v.target = v.x = v.s.x = v.s.target = target; }
    v.seen = s->frame;
    return v;
}
void new_frame(float dt) {
    s->dt = ImMin(dt, 0.1f);
    s->clock += s->dt;
    s->moving = false;
    if (++s->frame % 600 == 0) std::erase_if(s->values, [](auto& p) { return p.second.seen < s->frame - 1; });
}
void pass(float seconds) { new_frame(0); s->clock += seconds; }
bool active() { return s->moving; }
void keep_moving() { s->moving = true; }
bool known(ImGuiID id) { auto it = s->values.find(id); return it != s->values.end() && it->second.seen >= s->frame - 1; }
bool moving_now(ImGuiID id) { auto it = s->values.find(id); return it != s->values.end() && it->second.seen >= s->frame - 1 && it->second.s.moving(); }
float dt() { return s->dt; }
double now() { return s->clock; }

float to(ImGuiID id, float target, float seconds) {
    Value& v = find(id, target);
    if (v.target != target) { v.from = v.x; v.target = target; v.left = 1; }
    if (v.left > 0) {
        v.left = ImMax(0.0f, v.left - s->dt / seconds);
        v.x = v.target + (v.from - v.target) * (1 - ease_out(1 - v.left));
        s->moving |= v.left > 0;
    }
    return v.x;
}
float enter(ImGuiID id, float seconds) { find(id, 0); return to(id, 1, seconds); }
float spring(ImGuiID id, float target, float seconds, float bounce) {
    Value& v = find(id, target);
    v.s.target = target;
    if (reduced_motion) { v.s.x = target; v.s.v = 0; }
    else if (v.s.moving()) { v.s.step(s->dt, seconds, bounce); s->moving = true; }
    return v.s.x;
}
void jump(ImGuiID id, float value) { Value& v = find(id, value); v.s = {value, 0, value}; v.x = v.from = v.target = value; v.left = 0; }
}

} // namespace ui
