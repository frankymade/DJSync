#pragma once
#include "ui/theme.hpp"

// Motion that depends only on elapsed time, so it is the same at 60, 144 and 240 Hz, and can change target at any moment.
namespace ui {

// A spring solved exactly for any step. Retargeting keeps its speed. `bounce` 0 settles without overshoot.
struct Spring {
    float x = 0, v = 0, target = 0;
    void step(float dt, float duration, float bounce);
    bool moving() const;
};

// Strong ease-out for things that appear or change; ease-in-out for things that move across the screen.
float ease_out(float t);
float ease_in_out(float t);

namespace anim {
struct State;                // each window has its own
State* new_state();
void use(State* s);
void new_frame(float dt);
void pass(float seconds);   // time that went by while nothing was drawn
bool active();              // something is still moving: draw another frame
void keep_moving();         // for motion kept outside this file
float dt();
double now();

// Values that follow a target, kept by ID. The first call starts at the target.
float to(ImGuiID id, float target, float seconds);                       // eased
float spring(ImGuiID id, float target, float seconds, float bounce = 0); // for movement; jumps under reduced motion
float enter(ImGuiID id, float seconds);                                  // 0 to 1 from the first time it is drawn
bool known(ImGuiID id);                                                  // was drawn on the last frame
bool moving_now(ImGuiID id);
void jump(ImGuiID id, float value);                                      // no animation, for keyboard use
}

} // namespace ui
