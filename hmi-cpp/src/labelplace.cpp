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

std::vector<Rect> LabelPlacer::corners(const Rect& anchor, int w, int h, int gap) {
    return {Rect(anchor.right() + gap, anchor.y - gap - h, w, h), Rect(anchor.x - gap - w, anchor.y - gap - h, w, h),
            Rect(anchor.right() + gap, anchor.bottom() + gap, w, h), Rect(anchor.x - gap - w, anchor.bottom() + gap, w, h)};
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
    // The four sides, then the four corners, at the given gap, then twice more each a half label height farther out.
    const int step = std::max(grid_, h / 2);
    std::vector<Rect> options;
    for (int ring = 0; ring < 3; ++ring) {
        for (const Rect& r : candidates(anchor, w, h, gap + ring * step)) options.push_back(r);
        for (const Rect& r : corners(anchor, w, h, gap + ring * step)) options.push_back(r);
    }
    for (const Rect& r : options)
        if (free(r)) {
            reserve(r);
            return r;
        }
    // Never hidden: the position inside the bounds that covers the least, the nearest (fixed order) on ties.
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

namespace {
// Liang-Barsky: the parameter range [t0, t1] of a + t (b - a), 0 <= t <= 1, inside r (false: none).
bool clip_segment(Pt a, Pt b, const Rect& r, double& t0, double& t1) {
    if (r.w <= 0 || r.h <= 0) return false;
    const double dx = double(b.x) - a.x, dy = double(b.y) - a.y;
    const double p[4] = {-dx, dx, -dy, dy};
    const double q[4] = {a.x - double(r.x), double(r.right()) - a.x, a.y - double(r.y), double(r.bottom()) - a.y};
    t0 = 0, t1 = 1;
    for (int i = 0; i < 4; ++i) {
        if (p[i] == 0) {
            if (q[i] < 0) return false;
            continue;
        }
        const double t = q[i] / p[i];
        if (p[i] < 0) t0 = std::max(t0, t);
        else t1 = std::min(t1, t);
        if (t0 > t1) return false;
    }
    return true;
}
Pt lerp(Pt a, Pt b, double t) { return Pt{float(a.x + (b.x - a.x) * t), float(a.y + (b.y - a.y) * t)}; }
}  // namespace

bool segment_hits(Pt a, Pt b, const Rect& r) {
    double t0, t1;
    return clip_segment(a, b, r, t0, t1);
}

bool polyline_hits(const std::vector<Pt>& line, const Rect& r) {
    if (line.size() == 1) return segment_hits(line[0], line[0], r);
    for (size_t i = 1; i < line.size(); ++i)
        if (segment_hits(line[i - 1], line[i], r)) return true;
    return false;
}

std::vector<std::pair<Pt, Pt>> segment_outside(Pt a, Pt b, const std::vector<Rect>& boxes) {
    std::vector<std::pair<double, double>> cut;  // parameter ranges inside a box
    for (const Rect& r : boxes) {
        double t0, t1;
        if (clip_segment(a, b, r, t0, t1)) cut.push_back({t0, t1});
    }
    std::sort(cut.begin(), cut.end());
    std::vector<std::pair<Pt, Pt>> out;
    double from = 0;
    for (const auto& [t0, t1] : cut) {
        if (t0 > from) out.push_back({lerp(a, b, from), lerp(a, b, t0)});
        from = std::max(from, t1);
    }
    if (from < 1) out.push_back({lerp(a, b, from), b});
    return out;
}

}  // namespace ksphmi
