#include "touchinput.hpp"

#include <algorithm>
#include <cmath>

namespace ksphmi {

std::pair<int, int> finger_to_window(float nx, float ny, int w, int h) {
    auto axis = [](float n, int size) {
        if (size <= 0) return 0;
        if (!(n == n)) n = 0;  // NaN
        const float c = std::clamp(n, 0.0f, 1.0f);
        return std::clamp(int(std::lround(double(c) * size)), 0, size - 1);
    };
    return {axis(nx, w), axis(ny, h)};
}

bool valid_rotation(int degrees) { return degrees == 0 || degrees == 90 || degrees == 270; }

std::pair<int, int> rotated_size(int pw, int ph, int rotation) {
    return rotation == 90 || rotation == 270 ? std::pair<int, int>{ph, pw} : std::pair<int, int>{pw, ph};
}

Point2 panel_to_canvas(double x, double y, int pw, int ph, int rotation) {
    // 90 clockwise: canvas (cx, cy) shows at panel (pw - cy, cx), so cx = y, cy = pw - x. 270 is the opposite turn.
    if (rotation == 90) return {y, pw - x};
    if (rotation == 270) return {ph - y, x};
    return {x, y};
}

Point2 canvas_to_panel(double x, double y, int pw, int ph, int rotation) {
    if (rotation == 90) return {pw - y, x};
    if (rotation == 270) return {y, ph - x};
    return {x, y};
}

std::pair<int, int> finger_to_canvas(float nx, float ny, int pw, int ph, int rotation) {
    auto unit = [](float n) {
        if (!(n == n)) n = 0;  // NaN
        return double(std::clamp(n, 0.0f, 1.0f));
    };
    const Point2 c = panel_to_canvas(unit(nx) * pw, unit(ny) * ph, pw, ph, rotation);
    const auto [cw, ch] = rotated_size(pw, ph, rotation);
    return {std::clamp(int(std::lround(c.first)), 0, std::max(0, cw - 1)),
            std::clamp(int(std::lround(c.second)), 0, std::max(0, ch - 1))};
}

PointerAct TouchPointer::finger(Phase phase, int64_t touch_id, int64_t finger_id, TouchKind kind) {
    if (kind != TouchKind::Direct) return PointerAct::None;
    screen_known_ = true;
    const bool primary = active_ && touch_id == touch_ && finger_id == finger_;
    switch (phase) {
        case Phase::Down:
            if (active_) return PointerAct::None;  // a second finger: the pinch's
            active_ = true, touch_ = touch_id, finger_ = finger_id;
            return PointerAct::Down;
        case Phase::Motion:
            return primary ? PointerAct::Move : PointerAct::None;
        case Phase::Up:
            if (!primary) return PointerAct::None;
            active_ = false;
            return PointerAct::Up;
    }
    return PointerAct::None;
}

}  // namespace ksphmi
