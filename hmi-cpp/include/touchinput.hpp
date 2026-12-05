// Touch screen input as the left mouse button: SDL finger events (normalized 0..1 positions) become the same
// press / drag / release the mouse path uses. No SDL here: main.cpp passes the event fields, so the mapping and the
// filtering are unit tested without a display.
//
// Why: under KMSDRM (the Pi) SDL's evdev touch has no window, so SDL synthesizes no mouse events from touch; the HMI
// reads the fingers itself. Everywhere SDL_HINT_TOUCH_MOUSE_EVENTS is "0", so SDL synthesizes none either, and a
// mouse event still marked as coming from touch (Windows' own emulation, which, like SDL's, carries
// SDL_TOUCH_MOUSEID) is dropped while a touch screen is known: one tap is one click on every platform.
#pragma once

#include <cstdint>
#include <utility>

namespace ksphmi {

/// SDL_TouchDeviceType without SDL: only Direct (a screen under the finger) drives the pointer. A macOS trackpad is
/// IndirectRelative and its pointer already arrives as real mouse events.
enum class TouchKind { Invalid, Direct, IndirectAbsolute, IndirectRelative };

/// What a finger event does to the pointer.
enum class PointerAct { None, Down, Move, Up };

/// A finger's normalized position (0..1, clamped) -> window coordinates (0..w-1, 0..h-1).
std::pair<int, int> finger_to_window(float nx, float ny, int w, int h);

/// Follows one primary finger per touch screen session: the first finger down presses, its motion drags, its lift
/// releases. Other fingers (a pinch's second one) do nothing here; SDL_MULTIGESTURE handles them.
class TouchPointer {
public:
    enum class Phase { Down, Motion, Up };

    /// The pointer action for one finger event from a device of this kind.
    PointerAct finger(Phase phase, int64_t touch_id, int64_t finger_id, TouchKind kind);

    /// True when a mouse event is a twin of a touch the fingers already handle: it comes from touch
    /// (from_touch: event.which == SDL_TOUCH_MOUSEID) and a direct touch screen is known.
    bool ignore_mouse(bool from_touch) const { return from_touch && screen_known_; }

    /// A direct touch screen exists (enumerated at start or on hotplug, or seen in a finger event).
    void note_screen() { screen_known_ = true; }
    bool screen_known() const { return screen_known_; }
    /// The primary finger is down.
    bool active() const { return active_; }
    /// Forget the primary finger (focus lost, app in background): no lift follows.
    void reset() { active_ = false; }

private:
    bool screen_known_ = false;
    bool active_ = false;
    int64_t touch_ = 0, finger_ = 0;
};

}  // namespace ksphmi
