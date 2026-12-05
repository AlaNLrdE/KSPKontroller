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
