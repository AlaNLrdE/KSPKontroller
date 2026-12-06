// Label placement geometry (labelplace.hpp) for the visual QA of 2026-12-06: corner candidates, segments through
// label boxes, leader lines broken around pins. Pure geometry, no SDL window.
#include "check.hpp"
#include "labelplace.hpp"
#include "log.hpp"

using namespace ksphmi;

TEST(label_placer_tries_the_corners_before_moving_out) {
    // Every side of the pin taken at the first gap: the label goes to a corner, still next to its pin.
    LabelPlacer p(1, Rect(0, 0, 400, 400));
    const Rect pin(190, 190, 20, 20);
    p.reserve(pin);
    for (const Rect& r : {Rect(215, 195, 5, 10), Rect(180, 195, 5, 10), Rect(198, 180, 4, 5), Rect(198, 215, 4, 5)})
        p.reserve(r);  // a small blocker on each side's spot
    const Rect a = p.place(pin, 40, 10, 5);
    CHECK(a.x == 215 && a.bottom() == 185);  // above right
    CHECK(p.place(pin, 40, 10, 5).right() == 185);  // above left
}

TEST(label_placer_fallback_takes_the_least_covered_position_of_every_ring) {
    // Nothing free: every near position covers a pin (hard), one farther corner only the planet (soft).
    LabelPlacer p(1, Rect(0, 0, 200, 200));
    const Rect anchor(90, 90, 20, 20);
    p.reserve(Rect(0, 0, 200, 200), LabelPlacer::SOFT);
    p.reserve(Rect(80, 80, 40, 40));  // the pins all around the anchor
    const Rect r = p.place(anchor, 20, 10, 2);
    CHECK(r.w == 20 && r.h == 10);
    CHECK(!r.collides(Rect(80, 80, 40, 40)));  // not on the pins: the farther ring was considered
}

TEST(segment_hits_rectangles_it_crosses_only) {
    const Rect r(10, 10, 10, 10);
    CHECK(segment_hits({0, 0}, {30, 30}, r));   // through the middle
    CHECK(segment_hits({15, 15}, {16, 16}, r)); // inside
    CHECK(!segment_hits({0, 0}, {30, 0}, r));   // above it
    CHECK(!segment_hits({0, 30}, {30, 25}, r)); // below it
    CHECK(!segment_hits({0, 0}, {5, 5}, r));    // stops short
    CHECK(!segment_hits({0, 0}, {30, 30}, Rect(10, 10, 0, 10)));  // an empty box
    CHECK(polyline_hits({{0, 0}, {5, 30}, {30, 0}}, r));
    CHECK(!polyline_hits({{0, 0}, {5, 30}}, r));
}

TEST(segment_outside_breaks_a_leader_around_pins) {
    // A vertical leader from (50, 100) up to (50, 0) through two pins.
    const std::vector<Rect> pins{Rect(40, 60, 20, 10), Rect(40, 20, 20, 10), Rect(200, 0, 10, 10)};
    const auto parts = segment_outside({50, 100}, {50, 0}, pins);
    CHECK(parts.size() == 3);
    if (parts.size() == 3) {
        CHECK(parts[0].first.y == 100 && parts[0].second.y == 70);
        CHECK(parts[1].first.y == 60 && parts[1].second.y == 30);
        CHECK(parts[2].first.y == 20 && parts[2].second.y == 0);
    }
    for (const auto& [a, b] : parts)
        for (const Rect& r : pins) CHECK(!segment_hits({a.x, (a.y + b.y) / 2}, {b.x, (a.y + b.y) / 2}, r));
    CHECK(segment_outside({0, 0}, {10, 0}, {}).size() == 1);                      // nothing in the way
    CHECK(segment_outside({5, 5}, {6, 6}, {Rect(0, 0, 10, 10)}).empty());          // wholly inside a pin
}

int main(int argc, char** argv) {
    log::set_quiet(true);
    return RUN_TESTS(argc, argv);
}
