#include "labelplace.hpp"

#include <algorithm>
#include <cmath>

namespace ksphmi {

void LabelPlacer::reset(int grid, const Rect& bounds) {
    grid_ = std::max(1, grid);
    bounds_ = bounds;
    taken_.clear();
    weight_.clear();
}

namespace {
int floor_to(int v, int g) { return (v >= 0 ? v / g : -((-v + g - 1) / g)) * g; }
int ceil_to(int v, int g) { return -floor_to(-v, g); }
}  // namespace

Rect LabelPlacer::snap(const Rect& r) const {
    const int x0 = floor_to(r.x, grid_), y0 = floor_to(r.y, grid_);
    const int x1 = ceil_to(r.right(), grid_), y1 = ceil_to(r.bottom(), grid_);
    return Rect(x0, y0, x1 - x0, y1 - y0);
}

bool LabelPlacer::inside(const Rect& r) const {
    return bounds_.w <= 0 || bounds_.h <= 0 || bounds_.contains(r);
}

void LabelPlacer::reserve(const Rect& r, int weight) {
    if (r.w > 0 && r.h > 0) taken_.push_back(snap(r)), weight_.push_back(weight);
}

bool LabelPlacer::free(const Rect& r) const {
    if (!inside(r)) return false;
    const Rect s = snap(r);
    for (const Rect& o : taken_)
        if (o.collides(s)) return false;
    return true;
}

std::vector<Rect> LabelPlacer::candidates(const Rect& anchor, int w, int h, int gap) {
    const int cx = anchor.x + anchor.w / 2, cy = anchor.y + anchor.h / 2;
    return {Rect(anchor.right() + gap, cy - h / 2, w, h), Rect(anchor.x - gap - w, cy - h / 2, w, h),
            Rect(cx - w / 2, anchor.y - gap - h, w, h), Rect(cx - w / 2, anchor.bottom() + gap, w, h)};
}

long LabelPlacer::overlap(const Rect& r) const {
    const Rect s = snap(r);
    long area = 0;
    for (size_t i = 0; i < taken_.size(); ++i) {
        const Rect c = s.clip(taken_[i]);
        area += long(c.w) * long(c.h) * weight_[i];
    }
    return area;
}

Rect LabelPlacer::place(const Rect& anchor, int w, int h, int gap) {
    const std::vector<Rect> options = candidates(anchor, w, h, gap);
    // The four sides at the given gap, then twice more each a half label height farther out.
    const int step = std::max(grid_, h / 2);
    for (int ring = 0; ring < 3; ++ring)
        for (const Rect& r : candidates(anchor, w, h, gap + ring * step))
            if (free(r)) {
                reserve(r);
                return r;
            }
    // Never hidden: the side (at the given gap) inside the bounds that covers the least, in the fixed order on ties.
    const Rect* at = nullptr;
    long least = 0;
    for (const Rect& r : options)
        if (inside(r)) {
            const long a = overlap(r);
            if (!at || a < least) at = &r, least = a;
        }
    Rect chosen = at ? *at : options.front();
    if (!at && bounds_.w > 0 && bounds_.h > 0) {  // none inside: the right-hand one, pushed into the bounds
        chosen.x = std::max(bounds_.x, std::min(chosen.x, bounds_.right() - chosen.w));
        chosen.y = std::max(bounds_.y, std::min(chosen.y, bounds_.bottom() - chosen.h));
    }
    reserve(chosen);
    return chosen;
}

std::vector<std::vector<size_t>> cluster_points(const std::vector<Pt>& points, double radius, size_t min_size) {
    const size_t n = points.size();
    std::vector<size_t> parent(n);
    for (size_t i = 0; i < n; ++i) parent[i] = i;
    auto root = [&](size_t i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    for (size_t i = 0; i < n; ++i)
        for (size_t j = i + 1; j < n; ++j)
            if (std::hypot(double(points[i].x) - points[j].x, double(points[i].y) - points[j].y) <= radius) {
                const size_t a = root(i), b = root(j);
                if (a != b) parent[std::max(a, b)] = std::min(a, b);
            }
    std::vector<std::vector<size_t>> groups;
    std::vector<long> slot(n, -1);
    for (size_t i = 0; i < n; ++i) {
        const size_t r = root(i);
        if (slot[r] < 0) slot[r] = long(groups.size()), groups.emplace_back();
        groups[size_t(slot[r])].push_back(i);
    }
    groups.erase(std::remove_if(groups.begin(), groups.end(), [&](const auto& g) { return g.size() < std::max<size_t>(1, min_size); }),
                 groups.end());
    return groups;
}

}  // namespace ksphmi
