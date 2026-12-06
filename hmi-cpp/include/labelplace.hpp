// Pin label placement shared by ORBIT (INSTRUMENTS inset and ORBIT scene) and MAP VIEW (review R-023 / R-034).
//
// Pins are reserved first; each label then takes the first free position of right, left, above and below its
// pin, then of its four corners (above right, above left, below right, below left), in that order, every frame;
// twice more a half label height farther out. Collisions are tested on rectangles snapped outwards to a grid of a
// few pixels, so sub-pixel jitter of a pin cannot make a label hop between sides from one frame to the next. A
// label is never hidden: when no position is free it takes the one inside the bounds that covers the least (or
// right of the pin, pushed inside them). Pure geometry: no drawing, unit-tested in test_render.cpp and
// test_labels.cpp.
#pragma once
#include <cstddef>
#include <utility>
#include <vector>

#include "canvas.hpp"

namespace ksphmi {

class LabelPlacer {
public:
    /// `grid` in pixels (at least 1); `bounds` with zero size means unbounded.
    explicit LabelPlacer(int grid = 1, const Rect& bounds = Rect()) { reset(grid, bounds); }
    void reset(int grid, const Rect& bounds = Rect());
    /// Forget what was reserved; grid and bounds stay.
    void clear() { taken_.clear(), weight_.clear(); }
    /// An area labels must keep clear of (a pin, an icon, a label drawn by other means). `weight` ranks it for the
    /// never-hidden fallback: a label then covers what weighs least (a planet's disc: SOFT) rather than a pin or label.
    static constexpr int HARD = 100, SOFT = 1;
    void reserve(const Rect& r, int weight = HARD);
    /// Inside the bounds and clear of everything reserved (on the snapped grid).
    bool free(const Rect& r) const;
    /// A w x h rectangle `gap` pixels right of, left of, above or below `anchor` (the first free one), reserved.
    Rect place(const Rect& anchor, int w, int h, int gap);
    /// The four candidates in their fixed order: right, left, above, below.
    static std::vector<Rect> candidates(const Rect& anchor, int w, int h, int gap);
    /// The four corner candidates (tried after the sides): above right, above left, below right, below left.
    static std::vector<Rect> corners(const Rect& anchor, int w, int h, int gap);
    const std::vector<Rect>& taken() const { return taken_; }
    /// Area of r (snapped) over what is reserved, each piece times its weight (0: free of everything reserved).
    long overlap(const Rect& r) const;
    const Rect& bounds() const { return bounds_; }

private:
    Rect snap(const Rect& r) const;
    bool inside(const Rect& r) const;
    int grid_ = 1;
    Rect bounds_;
    std::vector<Rect> taken_;  // snapped
    std::vector<int> weight_;
};

/// Groups of at least `min_size` points chained within `radius` pixels of each other (single linkage), each in
/// ascending index order, groups ordered by their first index. Points outside every group are not listed.
std::vector<std::vector<size_t>> cluster_points(const std::vector<Pt>& points, double radius, size_t min_size = 3);

/// Whether the segment a-b passes through the rectangle r (its edges included).
bool segment_hits(Pt a, Pt b, const Rect& r);
/// Whether any segment of the open polyline passes through r (visual QA 2026-12-06: the trajectory through "T-2:32").
bool polyline_hits(const std::vector<Pt>& line, const Rect& r);
/// The pieces of the segment a-b outside every rectangle of `boxes`, in order from a to b: a leader line drawn
/// after the pins it passes must not strike through their legends (visual QA 2026-12-06: "DN" read "D|N").
std::vector<std::pair<Pt, Pt>> segment_outside(Pt a, Pt b, const std::vector<Rect>& boxes);

}  // namespace ksphmi
