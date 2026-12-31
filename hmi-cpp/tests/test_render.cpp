// Layout and clipping regressions, drawn off-screen with SDL's software renderer.
// Needs the TTF font (fonts-freefont-ttf, or KSPHMI_FONT).
#include <SDL.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <iterator>
#include <map>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <regex>
#include <set>
#include <sstream>

#include "apollo.hpp"
#include "buildinfo.hpp"
#include "gameskin.hpp"
#include "pixfont.hpp"
#include "retro_bit16.hpp"
#include "retro_pixel.hpp"
#include "retroskin.hpp"
#include "bootstate.hpp"
#include "cautions.hpp"
#include "check.hpp"
#include "cockpit.hpp"
#include "config.hpp"
#include "display.hpp"
#include "keyboard.hpp"
#include "contractpopup.hpp"
#include "camerafeed.hpp"
#include "camerascene.hpp"
#include "contractscene.hpp"
#include "controlstrip.hpp"
#include "dualscreen.hpp"
#include "dockingscene.hpp"
#include "flightdeck.hpp"
#include "theme.hpp"
#include "scansatscene.hpp"
#include "touchsheet.hpp"
#include "touchstatus.hpp"
#include "touchinput.hpp"
#include "vesselscene.hpp"
#include "mapscene.hpp"
#include "waitglobe.hpp"
#include "orbitscene.hpp"
#include "log.hpp"
#include "mechjebpage.hpp"
#include "events.hpp"
#include "fmt.hpp"
#include "png.hpp"
#include "redux_source.hpp"
#include "orbitart.hpp"
#include "navball.hpp"
#include "scenes.hpp"
#include "tracking.hpp"
#include "facilitytouch.hpp"
#include "steampunk.hpp"
#include "segments.hpp"
#include "steamdials.hpp"
#include "shipreport.hpp"
#include "splash.hpp"
#include "gputextures.hpp"
#include "labelplace.hpp"
#include "telemetry.hpp"
#include "theme.hpp"

using namespace ksphmi;

namespace {

Config repo_config() {
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/config.toml");
    std::stringstream buf;
    buf << in.rdbuf();
    Config cfg;
    apply_toml(cfg, parse_toml(buf.str()));
    return cfg;
}

struct Screen {
    /// `antialias`: the Canvas as on a GPU renderer (feathered edges, no opaque-batch shortcut).
    Screen(int w, int h, const std::string& skin = "classic", Config cfg = Config(), bool antialias = false) {
        surface = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
        renderer = SDL_CreateSoftwareRenderer(surface);
        canvas = std::make_unique<Canvas>(renderer, w, h, antialias);
        cfg.display.skin = skin;
        // A pixel skin (bit8): the logical canvas from the start, so layouts taken before the first frame are the
        // frame's own. pixel() and every rect of these tests are in canvas pixels (one logical pixel = k x k real).
        canvas->set_pixels(pixel_scale_of(skin, w, h));
        display = std::make_unique<Display>(cfg, *canvas);
        display->hold_vessel_spin(30);  // frames drawn at different times stay comparable
        display->set_vessel_render_thread(false);  // the 3D view's renders finish within their draw()
    }
    ~Screen() {
        display.reset();
        canvas.reset();
        SDL_DestroyRenderer(renderer);
        SDL_FreeSurface(surface);
    }
    uint32_t pixel(int x, int y) const {
        const int k = canvas->pixels();
        return static_cast<const uint32_t*>(surface->pixels)[y * k * (surface->pitch / 4) + x * k] & 0xFFFFFF;
    }
    /// A pixel of the surface itself (real screen pixels, whatever the skin's pixel size).
    uint32_t real_pixel(int x, int y) const {
        return static_cast<const uint32_t*>(surface->pixels)[y * (surface->pitch / 4) + x] & 0xFFFFFF;
    }
    /// Every pixel outside `allowed` still has the fill colour.
    bool untouched_outside(const Rect& allowed, uint32_t fill) const {
        for (int y = 0; y < canvas->h; ++y)
            for (int x = 0; x < canvas->w; ++x) {
                bool inside = x >= allowed.x && x < allowed.right() && y >= allowed.y && y < allowed.bottom();
                if (!inside && pixel(x, y) != fill) return false;
            }
        return true;
    }
    void fill(Color c) { canvas->clear(c); }

    SDL_Surface* surface;
    SDL_Renderer* renderer;
    std::unique_ptr<Canvas> canvas;
    std::unique_ptr<Display> display;
};

/// bit8 (a pixel skin, retro_pixel.hpp) is fitted for the Pi's two portrait screens (420x630 and 270x480 logical
/// pixels). In a landscape window (480x270 for 1920x1080) it draws in its palette and on whole blocks
/// (bit8_frames_use_only_the_palette_on_whole_pixel_blocks), but its lettering is not fitted there yet, and it has by
/// design no 3D model, no textures and no unit-sized lettering (four bitmap faces): the tests of those skip it where
/// marked "pixel skin".
bool pixel_skin(const std::string& skin) { return pixel_scale_of(skin) > 1; }
struct Screen;
/// One more pixel of rounding on a pixel skin's logical canvas: a rect's y and h are rounded separately, and at
/// u = 2.7 (the touch screen) or 4.2 the two roundings add up to 2 logical pixels where a real screen loses 1.
int logical_slack(const Screen& s);

const std::pair<int, int> SIZES[] = {{1260, 840}, {1920, 1080}, {2520, 1680}};
constexpr Color FILL{1, 2, 3};
constexpr uint32_t FILL_PIXEL = 0x010203;

Rect orbit_panel(const Screen& s) { return flight_layout(*s.canvas).orbit; }

Snapshot demo(double ut = 0) { return DemoSource().sample(ut); }

/// The live game of 2026-11-16: a 79 km orbit of Duna, Ike targeted, a 284 m/s node 1819 s ahead raising Ap to
/// 2.6 Mm and entering Ike's sphere of influence. `encounter` false: the same plan just misses Ike (closest
/// approach markers instead of the encounter).
Snapshot duna_ike(bool encounter) {
    const double MU = 3.0136321e11, R = 320000, MI = 1.8568369e10, RI = 130000, SI = 1049598.5, RO = 3.2e6;
    Snapshot s = demo(1200);
    s.body = "Duna", s.body_radius = R, s.atmosphere_depth = 50000, s.apoapsis = s.periapsis = 79000;
    s.encounters.clear();
    const double r = R + 79000, v = std::sqrt(MU / r);
    auto around = [](double angle, double radius) { return Vec3{std::cos(angle), 0, std::sin(angle)} * radius; };
    auto ahead = [](double angle, double speed) { return Vec3{-std::sin(angle), 0, std::cos(angle)} * speed; };
    const Axes axes{{1, 0, 0}, {0, 0, 1}};
    s.orbit_state = OrbitState{around(0, r), ahead(0, v), MU, axes};
    // The post-burn ellipse from the node: Pe 79,354 m, Ap 2,599,287 m.
    const double node = 1819 * std::sqrt(MU / (r * r * r)), rp = R + 79354, ra = R + 2599287;
    const double vp = std::sqrt(MU * 2 * ra / (rp * (rp + ra)));
    s.maneuver_orbit = ManeuverOrbit{around(node, rp), ahead(node, vp), s.ut + 1819, 47921949};
    // Ike where the planned path meets its sphere (true anomaly 2.66 on the ellipse), and where it is now.
    const double e = (ra - rp) / (ra + rp), p = rp * (1 + e), nu = 2.6625, h = std::sqrt(MU * p);
    const double re = p / (1 + e * std::cos(nu));
    Vec3 entry = around(node + nu, re);
    Vec3 velocity = (around(node + nu, 1) * (MU / h * e * std::sin(nu))) + ahead(node + nu, MU / h * (1 + e * std::cos(nu)));
    const double psi = node + nu - std::acos((RO * RO + re * re - SI * SI) / (2 * RO * re));
    const double vi = std::sqrt(MU / RO), n = std::sqrt(MU / (RO * RO * RO)), te = 6580.8;
    TargetOrbit ike;
    ike.name = "Ike", ike.body = true, ike.radius = RI;
    ike.position = around(psi - n * te, RO), ike.velocity = ahead(psi - n * te, vi);
    s.target_orbit = ike;
    if (encounter) {
        Encounter x;
        x.body = "Ike", x.radius = RI, x.mu = MI, x.soi = SI, x.ut = s.ut + te, x.planned = true;
        x.center = around(psi, RO), x.position = entry - x.center, x.velocity = velocity - ahead(psi, vi);
        s.encounters.push_back(x);
        s.approach.reset();
    } else {  // the plan 0.4 rad earlier: Ike passes 1.6 Mm ahead of the apoapsis
        Vec3 ap = around(node + PI, ra);
        s.approach = ClosestApproach{s.ut + 1819 + 2 * 3600, true, ap, around(node + PI + .45, RO)};
    }
    return s;
}

}  // namespace

TEST(label_placer_tries_right_left_above_below_and_never_hides) {
    LabelPlacer p(4, Rect(0, 0, 400, 400));
    const Rect pin(190, 190, 20, 20);
    p.reserve(pin);
    const Rect a = p.place(pin, 40, 10, 5);
    CHECK(a.x == 215 && a.y == 195);  // right
    const Rect b = p.place(pin, 40, 10, 5);
    CHECK(b.right() == 185 && b.y == 195);  // left
    const Rect c = p.place(pin, 40, 10, 5);
    CHECK(c.bottom() == 185 && c.x == 180);  // above
    const Rect d = p.place(pin, 40, 10, 5);
    CHECK(d.y == 215 && d.x == 180);  // below
    const Rect e = p.place(pin, 40, 10, 5);  // nothing free: still placed, with its size
    CHECK(e.w == 40 && e.h == 10);
    // Something right against every side: one step farther out, on the right.
    LabelPlacer ring(4, Rect(0, 0, 400, 400));
    for (const Rect& r : {Rect(212, 190, 4, 30), Rect(184, 190, 4, 30), Rect(180, 184, 40, 4), Rect(180, 212, 40, 4)})
        ring.reserve(r);
    CHECK(ring.place(pin, 40, 10, 5).x == 220);
    // Nothing free: cover a soft area (a planet) rather than a label.
    LabelPlacer soft(1, Rect(0, 0, 400, 400));
    soft.reserve(Rect(0, 0, 200, 400), LabelPlacer::SOFT);  // the planet: the left half
    soft.reserve(Rect(200, 0, 200, 400));                    // labels everywhere on the right
    CHECK(soft.place(Rect(195, 195, 10, 10), 40, 10, 2).right() <= 200);
    // Nothing free anywhere: the side that covers the least, never hidden.
    LabelPlacer full(1, Rect(0, 0, 100, 100));
    full.reserve(Rect(0, 0, 100, 100));
    const Rect f = full.place(Rect(45, 45, 10, 10), 20, 10, 2);
    CHECK(f.w == 20 && f.h == 10);
    // Near the right edge: the right side leaves the bounds, so the label goes left.
    LabelPlacer edge(1, Rect(0, 0, 100, 100));
    const Rect l = edge.place(Rect(80, 40, 10, 10), 30, 10, 2);
    CHECK(l.right() == 78);
    // No side inside the bounds: pushed inside them.
    LabelPlacer tight(1, Rect(0, 0, 30, 30));
    const Rect t = tight.place(Rect(10, 10, 10, 10), 40, 40, 2);
    CHECK(t.x >= 0 && t.y >= 0);
}

TEST(label_placer_ignores_sub_pixel_jitter) {
    // A pin moving by a pixel or two must not flip its label between sides: tests run on a snapped grid.
    for (int dx = 0; dx < 3; ++dx) {
        LabelPlacer p(8);
        p.reserve(Rect(100, 100, 16, 16));
        p.reserve(Rect(141 + dx, 100, 16, 16));  // a neighbour just right of the gap
        const Rect a = p.place(Rect(100, 100, 16, 16), 20, 10, 4);
        CHECK(a.x < 100);  // always the left side, whatever the jitter
    }
}

TEST(cluster_points_groups_three_or_more_within_radius) {
    const std::vector<Pt> pts{{0, 0}, {3, 0}, {6, 1}, {100, 100}, {102, 100}, {50, 50}};
    const auto g = cluster_points(pts, 4);
    CHECK(g.size() == 1);
    CHECK(g[0] == std::vector<size_t>({0, 1, 2}));
    CHECK(cluster_points(pts, 4, 2).size() == 2);
    CHECK(cluster_points({}, 4).empty());
}

TEST(out_of_range_clock_telemetry_renders_in_both_skins) {
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        Screen s(1260, 840, skin);
        Snapshot snap = demo();
        snap.ut = 1e100;
        s.display->draw(snap, monotonic());
        s.canvas->flush();
    }
}

TEST(compact_metrics_leave_space_for_resources_and_staging) {
    for (const auto& size : SIZES) {
        const int w = size.first, h = size.second;
        Screen s(w, h);
        Display& d = *s.display;
        std::vector<Rect> tiles, active;
        d.on_tile_begin = [&](const Rect& r) { tiles.push_back(r), active.push_back(r); };
        d.on_tile_end = [&](const Rect&) { active.pop_back(); };
        s.canvas->on_text = [&](const std::string& label, const Rect& r) {
            Rect bounds = active.empty() ? Rect(0, 0, w, h) : active.back();
            if (!bounds.contains(r)) check::fail(__FILE__, __LINE__, "text outside its tile: " + label);
        };
        Snapshot base = demo();
        Systems all;
        all.current_stage = 3;
        for (const char* name : RESOURCE_NAMES) all.resources.push_back({name, 7.5, 100.0});
        for (int n : {3, 2, 1, 0}) all.stages.push_back({n, 10, 1234.0});
        Systems empty;
        empty.current_stage = 0;
        for (const std::optional<Systems>& systems : {base.systems, std::optional<Systems>{}, std::optional<Systems>{empty},
                                                      std::optional<Systems>{all}}) {
            tiles.clear();
            Snapshot snap = base;
            snap.systems = systems;
            d.draw(snap, monotonic());
            CHECK_EQ(tiles.size(), size_t(10));
            int top = h, bottom = 0;
            for (const Rect& r : tiles) top = std::min(top, r.y), bottom = std::max(bottom, r.bottom());
            CHECK(bottom - top < h * .40);
            CHECK(bottom < h * .54);
        }
    }
}

TEST(resource_dials_and_their_text_stay_inside_the_panel) {
    for (const auto& size : SIZES) {
        const int w = size.first, h = size.second;
        Screen s(w, h);
        Display& d = *s.display;
        double u = s.canvas->u;
        Rect panel = Rect::f(2.5 * u, 54 * u, w * .44 - 2.5 * u, 25 * u);
        std::vector<std::pair<std::string, Rect>> texts;
        int dials = 0;
        d.on_gauge = [&](const std::string& label, const Rect& r) {
            ++dials;
            if (!panel.contains(r)) check::fail(__FILE__, __LINE__, "dial outside the panel: " + label);
        };
        s.canvas->on_text = [&](const std::string& t, const Rect& r) {
            if (panel.collides(r)) texts.emplace_back(t, r);
        };
        Snapshot snap = demo();
        Systems mixed;
        mixed.current_stage = 0;
        mixed.resources = {{"ElectricCharge", 4.0, 200.0}, {"LiquidFuel", 300.0, 1440.0}, {"Oxidizer", std::nullopt, std::nullopt},
                           {"MonoPropellant", 0.0, 0.0}, {"SolidFuel", 12345.6, 12345.6}, {"XenonGas", 0.0, 5700.0}};
        for (const Systems& systems : {*snap.systems, mixed}) {
            texts.clear();
            dials = 0;
            snap.systems = systems;
            d.draw(snap, monotonic());
            CHECK(dials >= 4);
            CHECK(texts.size() > 6);
            for (const auto& [t, r] : texts)
                if (!panel.contains(r)) check::fail(__FILE__, __LINE__, "text outside the resources panel: " + t);
            for (const auto& [ta, ra] : texts)
                for (const auto& [tb, rb] : texts)
                    if (&ta != &tb && (ta == "ELECTRICITY" || ta == "MONOPROPELLANT" || ta == "XENON GAS") &&
                        (tb == "ELECTRICITY" || tb == "MONOPROPELLANT" || tb == "XENON GAS") && ra.collides(rb))
                        check::fail(__FILE__, __LINE__, "dial labels overlap: " + ta + " / " + tb);
        }
    }
}

TEST(flight_layout_panels_tile_the_right_column) {
    for (bool deck : {false, true})
    for (const auto& size : SIZES) {
        Screen s(size.first, size.second);
        const FlightLayout l = flight_layout(*s.canvas, deck);
        CHECK(!l.orbit.collides(l.vessel) && !l.orbit.collides(l.navball) && !l.vessel.collides(l.navball));
        CHECK_EQ(l.orbit.y, l.vessel.y);
        CHECK(l.vessel.w < l.orbit.w);
        if (!deck) CHECK(l.vessel.h > l.vessel.w);  // classic profile keeps a narrow, tall rocket panel
        CHECK(l.navball.right() <= s.canvas->w && l.navball.bottom() <= s.canvas->h);
        CHECK(l.navball.h > l.orbit.h);
    }
}

TEST(vessel_panel_draws_both_views_inside_its_panel) {
    for (const auto& size : SIZES) {
        Screen s(size.first, size.second);
        const Rect panel = flight_layout(*s.canvas).vessel;
        Snapshot snap = demo();
        for (int mode = 0; mode < VESSEL_MODES; ++mode) {
            s.display->set_vessel_mode(static_cast<VesselMode>(mode));
            for (int variant = 0; variant < 5; ++variant) {
                if (variant == 1) snap.vessel_wire.reset();  // plugin before 0.19.10.0: the side view
                if (variant == 2) snap.vessel_view.reset();  // no KSPHMIFlight: "NO VESSEL DATA"
                if (variant == 3) {                          // one huge part far from the origin still fits
                    VesselView v;
                    v.parts.push_back(VesselPart{{{1e5, 1e5}, {1e5 + 300, 1e5}, {1e5 + 150, 1e5 + 900}}, 0, 50, 99});
                    snap.vessel_view = std::make_shared<const VesselView>(v);
                }
                if (variant == 4) {  // a wireframe 100 km away with a firing engine still fits
                    auto w = parse_vessel_wire("v=1 rev=1 parts=1 stages=1\np=0,1\nx=10000000:10000000:0,"
                                               "10030000:10000000:0,10015000:10090000:5000\ne=0:1,1:2,2:0\n"
                                               "g=10015000:10000000:0:0:-1000:0:L\n");
                    CHECK(w && apply_vessel_wire_state(*w, "v=1 rev=1 parts=1 engines=1\ns=500:900:a\ng=1000:300\n"
                                                           "c=10015000:10040000:0\n"));
                    if (w) snap.vessel_wire = std::make_shared<const VesselWire>(*w);
                }
                s.fill(FILL);
                const Rect before = s.canvas->clip();
                s.display->vessel(panel, snap);
                s.canvas->flush();
                CHECK(s.canvas->clip() == before);
                CHECK(s.untouched_outside(panel, FILL_PIXEL));
            }
            snap = demo();
        }
    }
}

TEST(escape_orbit_and_far_vessel_never_draw_outside_panel) {
    for (const auto& size : SIZES) {
        const int w = size.first, h = size.second;
        Screen s(w, h);
        Rect panel = orbit_panel(s);
        Snapshot snap;
        for (double e : {1.001, 1.5, 8.0}) {
            snap = demo();
            snap.body = "Mun", snap.body_radius = 200000, snap.atmosphere_depth = 0;
            snap.eccentricity = e, snap.semi_major_axis = -1e6;
            snap.true_anomaly = std::acos(-1 / e) - .00001;  // near an asymptote, far beyond the view
            snap.orbit_state.reset();
            s.fill(FILL);
            Rect before = s.canvas->clip();
            s.display->orbit(panel, snap);
            s.canvas->flush();
            CHECK(s.canvas->clip() == before);
            CHECK(s.untouched_outside(panel, FILL_PIXEL));
        }
        Rect custom = panel.inflate(-4, -4);  // a caller's tighter clip survives too
        s.canvas->set_clip(custom);
        s.display->orbit(panel, snap);
        CHECK(s.canvas->clip() == custom);
        s.canvas->set_clip(Rect(0, 0, w, h));
    }
}

TEST(inertial_marker_stays_put_and_inertial_escape_stays_clipped) {
    double mu = 3.5316e12, radius = 700000, speed = std::sqrt(mu / radius);
    Axes axes = view_axes({radius, 0, 0}, {0, 0, speed});
    for (const auto& size : SIZES) {
        const int w = size.first, h = size.second;
        Screen s(w, h);
        Rect panel = orbit_panel(s);
        std::vector<Pt> positions;
        for (auto [delta, anomaly] : {std::pair<double, double>{.05, 0}, {-.05, PI}}) {
            Snapshot snap = demo();
            snap.orbit_state = OrbitState{{radius, 0, 0}, {0, 0, speed + delta}, mu, axes};
            snap.true_anomaly = anomaly;  // deliberately flipped: the marker must use the Cartesian position
            s.display->orbit(panel, snap);
            CHECK(s.display->last_vessel_marker.has_value());
            if (s.display->last_vessel_marker) positions.push_back(*s.display->last_vessel_marker);
        }
        if (positions.size() == 2) CHECK(std::hypot(positions[0].x - positions[1].x, positions[0].y - positions[1].y) < 1);

        // Far out on an actual inertial hyperbola: neither curve nor marker may leak.
        double peri = 280000, gm = 6.5e10;
        OrbitState state{{peri, 0, 0}, {0, 0, std::sqrt(gm * 2.5 / peri)}, gm, axes};
        Conic conic = *state.conic();
        double anomaly = std::acos(-1 / conic.eccentricity) - .00001;
        state.position = *conic.position(anomaly);
        double k = std::sqrt(gm / conic.p);
        state.velocity = (conic.peri_direction * -std::sin(anomaly) + conic.transverse * (conic.eccentricity + std::cos(anomaly))) * k;
        Snapshot snap = demo();
        snap.body = "Mun", snap.body_radius = 200000, snap.atmosphere_depth = 0, snap.orbit_state = state;
        s.fill(FILL);
        s.display->orbit(panel, snap);
        s.canvas->flush();
        CHECK(s.untouched_outside(panel, FILL_PIXEL));
    }
}

TEST(nearly_parabolic_apoapsis_is_omitted_when_its_position_is_unavailable) {
    const double mu = KERBIN_MU, radius = KERBIN_RADIUS + 100000, e = .9999995;
    const Vec3 position{radius, 0, 0}, velocity{0, 0, std::sqrt(mu * (1 + e) / radius)};
    OrbitState state{position, velocity, mu, view_axes(position, velocity)};
    auto conic = state.conic();
    CHECK(conic.has_value());
    CHECK(conic->apoapsis().has_value());
    CHECK(!conic->position(PI));
    for (const char* skin : {"classic", "apollo", "steampunk"}) {
        Screen screen(1260, 840, skin);
        Rect panel = orbit_panel(screen);
        for (bool maneuver : {false, true}) {
            Snapshot snap = demo();
            snap.orbit_state = maneuver ? demo().orbit_state : std::optional<OrbitState>{state};
            if (maneuver) snap.maneuver_orbit = ManeuverOrbit{position, velocity, 0};
            else snap.maneuver_orbit.reset();
            int ap_labels = 0;
            screen.canvas->on_text = [&](const std::string& label, const Rect&) {
                if (label == "Ap") ++ap_labels;
            };
            screen.fill(FILL);
            screen.display->orbit(panel, snap);
            screen.canvas->flush();
            CHECK_EQ(ap_labels, maneuver ? 1 : 0);  // only the ordinary vessel orbit has a drawable apoapsis
            CHECK(screen.display->last_vessel_marker.has_value());
            CHECK(screen.untouched_outside(panel, FILL_PIXEL));
        }
    }
}

TEST(navball_labels_fit_and_globe_never_leaks_into_other_panels) {
    for (const auto& size : SIZES) {
        const int w = size.first, h = size.second;
        Screen s(w, h);
        double u = s.canvas->u;
        Rect panel = flight_layout(*s.canvas).navball;
        (void)u;
        std::map<std::string, Rect> labels;
        s.canvas->on_text = [&](const std::string& label, const Rect& r) {
            if (!panel.contains(r)) check::fail(__FILE__, __LINE__, "navball text outside its panel: " + label);
            labels[label] = r;
        };
        Snapshot snap = demo();
        const double attitudes[][3] = {{0, 0, 0}, {90, 0, 90}, {-90, 270, -90}, {10, 125, 180}};
        for (const auto& a : attitudes) {
            s.fill(FILL);
            Navigation nav = *snap.nav;
            nav.rotation = attitude(a[0], a[1], a[2]);
            nav.pitch = a[0], nav.heading = a[1], nav.roll = a[2];
            labels.clear();
            s.display->navball().draw(*s.canvas, panel, nav);
            s.canvas->flush();
            char hdg[32];
            std::snprintf(hdg, sizeof hdg, "HDG %03d\xC2\xB0", static_cast<int>(a[1]));
            CHECK(labels.count(hdg));
            for (const char* label : {"HOLD", "PRO", "RET", "N+", "N-", "R+", "R-", "TGT", "ANTI", "NODE"}) {
                CHECK(labels.count(label));
                if (labels.count(hdg) && labels.count(label)) {
                    CHECK(!labels[hdg].collides(labels[label]));
                    CHECK(labels[label].y - labels[hdg].bottom() >= 1.2 * u);  // a visible gap, not touching
                }
            }
            CHECK_EQ(s.pixel(panel.x - 1, panel.centery()), FILL_PIXEL);
        }
        s.display->navball().draw(*s.canvas, panel, Navigation{});
        s.display->navball().draw(*s.canvas, panel, std::nullopt);
        Navigation broken;
        broken.rotation = {0, 0, 0, 0};  // a zero quaternion must not take the screen down
        s.display->navball().draw(*s.canvas, panel, broken);
    }
}

TEST(target_approach_and_encounter_draw_inside_the_orbit_panel) {
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : SIZES) {
            if (pixel_skin(skin)) continue;  // pixel skin: orbit() outside a frame draws on the logical canvas, never presented
            Screen s(size.first, size.second, skin);
            for (bool encounter : {false, true}) {
                Snapshot snap = duna_ike(encounter);
                s.display->draw(snap, monotonic());
                s.canvas->flush();
                CHECK(s.display->last_target_marker.has_value());
                CHECK(s.display->last_encounter_marker.has_value() == encounter);
                CHECK(s.display->last_approach_marker.has_value() == !encounter);  // KSP shows one or the other
                Rect panel = orbit_panel(s);
                s.fill(FILL);
                s.display->orbit(panel, snap);
                s.canvas->flush();
                CHECK(s.untouched_outside(panel, FILL_PIXEL));
                for (const auto& marker : {s.display->last_target_marker, s.display->last_encounter_marker})
                    if (marker) CHECK(panel.contains(Rect::f(marker->x, marker->y, 1, 1)));
            }
            // A target vessel around another body never reaches the snapshot (the source checks the parent), and
            // broken values draw nothing rather than garbage.
            Snapshot broken = duna_ike(true);
            broken.target_orbit->position = {NAN, 0, 0};
            broken.encounters.front().mu = 0;
            broken.approach = ClosestApproach{0, false, {NAN, 0, 0}, {0, 0, 0}};
            s.display->draw(broken, monotonic());
            s.canvas->flush();
            CHECK(!s.display->last_target_marker && !s.display->last_encounter_marker && !s.display->last_approach_marker);
        }
}

TEST(orbit_scale_holds_while_optional_data_flickers) {
    Screen s(1920, 1080, "classic");
    Rect panel = orbit_panel(s);
    Snapshot full = duna_ike(true), bare = duna_ike(true);
    bare.maneuver_orbit.reset(), bare.target_orbit.reset(), bare.encounters.clear(), bare.approach.reset();
    auto scale_at = [&](Snapshot snap, double t) {
        snap.received = t;
        s.display->orbit(panel, snap);
        return s.display->last_orbit_scale;
    };
    const double wide = scale_at(full, 100);
    double low = wide, high = wide;
    for (int i = 1; i <= 40; ++i) {  // 4 s of a node / target that comes and goes at every sample
        double k = scale_at(i % 2 ? bare : full, 100 + .1 * i);
        low = std::min(low, k), high = std::max(high, k);
    }
    CHECK(high / low < 1.03);
    double held = scale_at(bare, 104.5);
    CHECK(held / wide < 1.03);  // the bare orbit alone, but only 0.5 s after the plan vanished
    double later = scale_at(bare, 107);
    CHECK(later > 2 * wide);  // gone for over 2 s: the view closes in on the current orbit
    // Content that appears grows the view at once, so the target never draws outside it.
    double grown = scale_at(full, 107.1);
    CHECK_NEAR(grown, wide, wide * .03);
    CHECK(s.display->last_target_marker.has_value());
}

namespace {

/// The KSP2ORB1 golden report (Redux's Zup body-inertial frame, unconverted) with every vector mapped by `frame`,
/// a post-burn orbit added and the encounter optional, through the Redux source's tracker as in flight.
Snapshot redux_report(const std::function<Vec3(const Vec3&)>& frame, bool encounter) {
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/redux_orb1_v1.txt", std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    std::string body = text.str();
    while (!body.empty() && (body.back() == '\n' || body.back() == '\r')) body.pop_back();
    ReduxOrbit report = *parse_redux_orbit(body);
    // A prograde burn at the vessel: Ap rises towards the Mun (dashed orbit and node marker).
    report.maneuver = ManeuverOrbit{report.position, report.velocity * 1.3, report.ut + 60, 84159286};
    if (!encounter) report.encounters.clear();  // the closest approach markers instead
    auto map = [&](Vec3& v) { v = frame(v); };
    map(report.position), map(report.velocity);
    map(report.maneuver->position), map(report.maneuver->velocity);
    map(report.target->position), map(report.target->velocity);
    map(report.approach->vessel), map(report.approach->target);
    for (Encounter& e : report.encounters) map(e.center), map(e.position), map(e.velocity);
    Snapshot s = demo(report.ut);
    s.vessel = "Redux", s.body = report.body, s.body_radius = 600000, s.atmosphere_depth = 70000;
    s.game = "ksp2", s.satellites.clear(), s.sun_direction.reset();  // Redux sends neither
    s.received = 100;
    ReduxOrbitTracker tracker;
    tracker.received(report, s.vessel, 100);
    tracker.apply(s, 100);
    return s;
}

struct OrbitPicture {
    std::vector<uint32_t> pixels;
    double scale = 0;
    std::vector<std::optional<Pt>> markers;  ///< vessel, node, target, approach, encounter
};

OrbitPicture draw_orbit(const Snapshot& snap) {
    Screen s(1920, 1080, "classic");
    Rect panel = orbit_panel(s);
    s.fill(FILL);
    s.display->orbit(panel, snap);
    s.canvas->flush();
    OrbitPicture p;
    for (int y = int(panel.y); y < int(panel.bottom()); ++y)
        for (int x = int(panel.x); x < int(panel.right()); ++x) p.pixels.push_back(s.pixel(x, y));
    p.scale = s.display->last_orbit_scale;
    p.markers = {s.display->last_vessel_marker, s.display->last_node_marker, s.display->last_target_marker,
                 s.display->last_approach_marker, s.display->last_encounter_marker};
    return p;
}

}  // namespace

TEST(redux_orbit_report_draws_congruently_in_a_reflected_frame) {
    // KSP2ORB1 sends Redux's Zup frame unconverted (spin axis +z, handedness unverified). ORBIT projects on view axes
    // from n = r x v, and a reflection M gives (Mr) x (Mv) = -M n: the axes follow the mirror, so the projected
    // picture is unchanged. Reflections that keep the reference axis (1, 0, 0) draw the same pixels; the others
    // turn the view plane in itself, so every marker keeps its distances in metres.
    using Frame = std::function<Vec3(const Vec3&)>;
    const Frame same = [](const Vec3& v) { return v; };
    const Frame pixel_equal[] = {
        [](const Vec3& v) { return Vec3{v.x, v.y, -v.z}; },  // mirror z
        [](const Vec3& v) { return Vec3{v.x, -v.y, v.z}; },  // mirror y
        [](const Vec3& v) { return Vec3{v.x, v.z, v.y}; },   // Zup <-> Yup (kRPC's left-handed y-up)
    };
    const Frame congruent[] = {
        [](const Vec3& v) { return Vec3{-v.x, v.y, v.z}; },  // mirror x
        [](const Vec3& v) { return Vec3{v.y, v.x, v.z}; },   // swap x and y
    };
    for (bool encounter : {true, false}) {
        const OrbitPicture reference = draw_orbit(redux_report(same, encounter));
        CHECK(reference.scale > 0);
        CHECK(reference.markers[0] && reference.markers[1] && reference.markers[2]);
        CHECK(reference.markers[3].has_value() == !encounter && reference.markers[4].has_value() == encounter);
        for (const Frame& f : pixel_equal) {
            const OrbitPicture p = draw_orbit(redux_report(f, encounter));
            CHECK(p.pixels == reference.pixels);
            CHECK_EQ(p.scale, reference.scale);
        }
        // Marker pairs in metres (pixels / scale): equal pairwise distances = the same figure up to an isometry.
        auto distances = [](const OrbitPicture& p) {
            std::vector<double> d;
            for (size_t i = 0; i < p.markers.size(); ++i)
                for (size_t j = i + 1; j < p.markers.size(); ++j)
                    if (p.markers[i] && p.markers[j])
                        d.push_back(std::hypot(p.markers[i]->x - p.markers[j]->x, p.markers[i]->y - p.markers[j]->y) / p.scale);
            return d;
        };
        const std::vector<double> expected = distances(reference);
        CHECK(expected.size() >= 6);
        for (const Frame& f : congruent) {
            const OrbitPicture p = draw_orbit(redux_report(f, encounter));
            for (size_t i = 0; i < p.markers.size(); ++i) CHECK(p.markers[i].has_value() == reference.markers[i].has_value());
            const std::vector<double> got = distances(p);
            CHECK_EQ(got.size(), expected.size());
            for (size_t i = 0; i < got.size() && i < expected.size(); ++i)
                CHECK_NEAR(got[i], expected[i], 2.5 / std::min(p.scale, reference.scale));  // marker pixel rounding
        }
    }
}

TEST(orbit_scene_views_and_relative_nodes) {
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        Screen screen(1920, 1080, skin);
        std::vector<std::string> text;
        screen.canvas->on_text = [&](const std::string& v, const Rect&) { text.push_back(v); };
        auto has = [&](const std::string& v) { return std::find(text.begin(), text.end(), v) != text.end(); };
        screen.display->set_flight_scene(FlightScene::Orbit);
        Snapshot snap = demo(600);
        screen.display->draw(snap, 0);
        CHECK(screen.display->orbit_scene_shown());
        CHECK(screen.display->last_vessel_marker.has_value() && screen.display->last_sun_marker.has_value());
        const bool lettered = std::string(skin) == "apollo" || std::string(skin) == "steampunk";  // letter by letter
        CHECK(lettered || (has("APOAPSIS") && has("MANEUVER NODE (PLAN)")));
        // The buttons and tabs answer clicks only while the scene is shown.
        const OrbitSceneLayout l = orbit_scene_layout(*screen.canvas);
        auto hit = screen.display->orbit_hit(l.side.centerx(), l.side.centery());
        CHECK(hit && hit->kind == OrbitHit::Side);
        hit = screen.display->orbit_hit(l.system.centerx(), l.system.centery());
        CHECK(hit && hit->kind == OrbitHit::System);
        hit = screen.display->orbit_hit(l.ribbon.tabs[0].centerx(), l.ribbon.tabs[0].centery());
        CHECK(hit && hit->kind == OrbitHit::Tab && hit->index == 0);
        // System zoom frames the moons; the side view still draws the vessel.
        screen.display->orbit_system = true;
        text.clear();
        screen.display->draw(snap, 0);
        CHECK(lettered || has("Mun"));
        screen.display->orbit_system = false, screen.display->orbit_side = true;
        screen.display->draw(snap, 0);
        CHECK(screen.display->last_vessel_marker.has_value());
        screen.display->set_flight_scene(FlightScene::Instruments);
        screen.display->orbit_side = false;
        screen.display->draw(snap, 0);
        CHECK(!screen.display->orbit_scene_shown());
        CHECK(!screen.display->orbit_hit(l.side.centerx(), l.side.centery()));
    }
    // A target vessel on a 10 degree inclined orbit: AN and DN on the vessel's orbit (KSP 1), none for KSP 2.
    Screen s(1920, 1080, "classic");
    Snapshot snap = demo(600);
    const OrbitState& st = *snap.orbit_state;
    const double inc = 10 * PI / 180, r = 900000, v = std::sqrt(st.mu / r);
    snap.target_orbit = TargetOrbit{"Station", false, Vec3{r, 0, 0}, Vec3{0, v * std::sin(inc), v * std::cos(inc)}, 0};
    s.display->orbit(orbit_panel(s), snap);
    CHECK(s.display->last_an_marker.has_value() && s.display->last_dn_marker.has_value());
    snap.game = "ksp2";
    s.display->orbit(orbit_panel(s), snap);
    CHECK(!s.display->last_an_marker && !s.display->last_dn_marker);
    // Ctrl+8 / Ctrl+9 toggle the views.
    Keyboard kb{true};  // the HMI shortcuts on ([input] hmi_shortcuts = true)
    CHECK(kb.down(KeyEvent{Key::Digit, 8, true}, 0).orbit_side);
    CHECK(kb.down(KeyEvent{Key::Digit, 9, true}, 0).orbit_system);
}

TEST(apsis_labels_stay_inside_orbit_panel_as_orbit_grows) {
    for (const auto& size : SIZES) {
        const int w = size.first, h = size.second;
        Screen s(w, h);
        double u = s.canvas->u;
        Rect panel = orbit_panel(s);
        std::vector<std::string> seen;
        s.canvas->on_text = [&](const std::string& label, const Rect& r) {
            if (label != "Ap" && label != "Pe") return;
            if (!panel.inflate(-2 * u, -2 * u).contains(r)) check::fail(__FILE__, __LINE__, "apsis label outside: " + label);
            seen.push_back(label);
        };
        for (double apoapsis : {90e3, 250e3, 2e6, 50e6, 1e12}) {
            Snapshot snap = DemoSource(20, 10, 80000, apoapsis).sample(0);
            snap.maneuver_orbit.reset();  // the current orbit's labels (the dashed orbit has its own test)
            s.display->orbit(panel, snap);
            snap.orbit_state.reset();  // the fallback view without the inertial state
            s.display->orbit(panel, snap);
        }
        CHECK_EQ(seen.size(), size_t(20));
        Snapshot hyperbolic = demo();
        hyperbolic.eccentricity = 1.5, hyperbolic.semi_major_axis = -1e6;
        hyperbolic.orbit_state.reset();
        s.display->orbit(panel, hyperbolic);
        CHECK(!seen.empty() && seen.back() == "Pe");
    }
}

namespace {
int maneuver_pixels(const Screen& s, const Rect& r) {
    int n = 0;
    for (int y = r.y; y < r.bottom(); ++y)
        for (int x = r.x; x < r.right(); ++x)
            if (s.pixel(x, y) == (uint32_t(theme::PLANNED.r) << 16 | theme::PLANNED.g << 8 | theme::PLANNED.b)) ++n;
    return n;
}
}  // namespace

TEST(maneuver_orbit_is_dashed_cached_and_clipped) {
    for (const auto& size : SIZES) {
        const int w = size.first, h = size.second;
        Screen s(w, h);
        double u = s.canvas->u;
        Rect panel = orbit_panel(s);
        std::vector<Rect> labels;
        s.canvas->on_text = [&](const std::string& label, const Rect& r) {
            if (label == "Ap" || label == "Pe") labels.push_back(r);
        };
        Snapshot snap = demo();
        CHECK(snap.maneuver_orbit.has_value());
        s.fill(FILL);
        s.display->orbit(panel, snap);
        s.canvas->flush();
        CHECK(s.display->last_node_marker.has_value());
        CHECK_EQ(s.display->maneuver_builds, 1);
        CHECK(maneuver_pixels(s, panel) > 50);
        CHECK(s.untouched_outside(panel, FILL_PIXEL));
        CHECK_EQ(labels.size(), size_t(4));  // current Ap/Pe and the planned orbit's own Ap/Pe
        for (const Rect& r : labels) CHECK(panel.inflate(-2 * u, -2 * u).contains(r));
        if (s.display->last_node_marker) {  // the diamond sits on the burn point
            Pt node = *s.display->last_node_marker;
            CHECK(s.pixel(int(node.x + .7 * u), int(node.y)) != FILL_PIXEL);
        }
        Snapshot later = snap;
        later.ut += 1, later.altitude += 1;  // a new sample, same node: no rebuild
        s.display->orbit(panel, later);
        s.display->orbit(panel, snap);
        CHECK_EQ(s.display->maneuver_builds, 1);
        snap.maneuver_orbit->velocity = snap.maneuver_orbit->velocity * 1.01;  // node edited: rebuilt once
        s.display->orbit(panel, snap);
        s.display->orbit(panel, snap);
        CHECK_EQ(s.display->maneuver_builds, 2);

        // Escape burns and a post-burn ellipse beyond the sphere of influence: drawn up to it, never outside.
        for (double prograde : {1200.0, 3000.0, 30000.0}) {
            Snapshot escape = demo();
            escape.maneuver_orbit = demo_maneuver(escape.semi_major_axis, escape.eccentricity, KERBIN_MU, .4, prograde);
            s.fill(FILL);
            s.display->orbit(panel, escape);
            s.canvas->flush();
            CHECK(s.untouched_outside(panel, FILL_PIXEL));
            CHECK(maneuver_pixels(s, panel) > 20);
            escape.maneuver_orbit->soi = 1.2e6;  // a small sphere of influence cuts the patch
            s.display->orbit(panel, escape);
        }
        Snapshot broken = demo();
        broken.maneuver_orbit->velocity = {NAN, 0, 0};
        s.display->orbit(panel, broken);
        CHECK(!s.display->last_node_marker);
        broken.maneuver_orbit.reset();
        s.display->orbit(panel, broken);
        CHECK(!s.display->last_node_marker);
        s.canvas->on_text = nullptr;
    }
}

TEST(orbit_fills_the_panel_and_navball_stays_dominant) {
    for (const auto& size : SIZES) {
        const int w = size.first, h = size.second;
        Screen s(w, h);
        double u = s.canvas->u;
        Rect panel = orbit_panel(s);
        s.fill(FILL);
        s.display->orbit(panel, demo());
        s.canvas->flush();
        int top = h, bottom = -1;
        for (int y = panel.y; y < panel.bottom(); ++y)
            for (int x = panel.x; x < panel.right(); ++x) {
                uint32_t p = s.pixel(x, y);
                bool curve = p == (uint32_t(theme::ACCENT.r) << 16 | theme::ACCENT.g << 8 | theme::ACCENT.b) ||
                             p == (uint32_t(theme::PLANNED.r) << 16 | theme::PLANNED.g << 8 | theme::PLANNED.b);
                if (curve) top = std::min(top, y), bottom = std::max(bottom, y);
            }
        // The conics span most of the drawable height (panel minus title and label margins).
        CHECK(bottom - top >= .85 * (panel.h - 9.3 * u));
        // The NavBall gave height to the ORBIT / VESSEL row (user, 2026-11-16); its globe, in both skins, still
        // spans at least 80 % of that row's height.
        const Rect nav = flight_layout(*s.canvas).navball;
        for (bool classic : {false, true})
            CHECK(2 * Navball::globe_geometry(*s.canvas, nav, classic).r >= .8 * panel.h);
    }
}

TEST(all_views_render_within_screen) {
    for (const auto& size : {std::pair<int, int>{1260, 840}, {1920, 1080}}) {
        const int w = size.first, h = size.second;
        Screen s(w, h);
        s.canvas->on_text = [&](const std::string& label, const Rect& r) {
            if (!Rect(0, 0, w, h).contains(r)) check::fail(__FILE__, __LINE__, "text off screen: " + label);
        };
        for (const auto& v : views()) {
            Snapshot snap;
            snap.state = State::NoVessel;
            snap.scene = v.key;
            s.display->draw(snap, monotonic());
        }
        Snapshot waiting;
        waiting.detail = "connecting to kRPC at 192.168.1.2:50000";
        s.display->draw(waiting, monotonic());
        Snapshot no_vessel;
        no_vessel.state = State::NoVessel;
        s.display->draw(no_vessel, monotonic());
        Snapshot old = demo();
        old.received = monotonic() - 10;  // stale: NO DATA header
        s.display->draw(old, monotonic());
    }
}

TEST(full_frame_software_render_time) {
    Screen s(2520, 1680);
    DemoSource src;
    s.display->draw(src.sample(0), monotonic());  // warm-up: fonts, label atlas, lighting
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 1; i <= 5; ++i) s.display->draw(src.sample(i), monotonic());
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 5;
    std::printf("     software flight frame at 2520x1680: %.1f ms\n", ms);
    auto time = [&](const char* what, const std::function<void()>& f) {
        auto a = std::chrono::steady_clock::now();
        for (int i = 0; i < 5; ++i) f(), s.canvas->flush();
        std::printf("       %-8s %.1f ms\n", what,
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count() / 5);
    };
    Snapshot snap = src.sample(3);
    double u = s.canvas->u;
    time("clear", [&] { s.canvas->clear(theme::BG); });
    time("navball", [&] { s.display->navball().draw(*s.canvas, Rect::f(2520 * .44 + 1.6 * u, 36.6 * u, 2520 * .56 - 4.1 * u, 60.9 * u), snap.nav); });
    time("orbit", [&] { s.display->orbit(Rect::f(2520 * .44 + 1.6 * u, 13 * u, 2520 * .56 - 4.1 * u, 27 * u), snap); });
    time("header", [&] { s.display->header(snap, monotonic()); });
    time("tile", [&] { s.display->tile(Rect::f(40, 200, 500, 117), "ALTITUDE", "123.4 km", theme::VALUE); });
    time("panel", [&] { theme::panel(*s.canvas, Rect::f(40, 200, 500, 117)); });
    time("text", [&] { s.canvas->text("123.4 km", 4.0, theme::VALUE, 50, 220); });
    time("resource", [&] { s.display->resources(Rect::f(42, 54 * u, 1067, 25 * u), snap); });
    time("staging", [&] { s.display->staging(Rect::f(42, 80.6 * u, 1067, 15 * u), snap); });
    CHECK(ms < 1000);
}

// ------------------------------------------------------------------------------------- apollo skin

TEST(segment_text_aligns_right_with_decimal_points_and_separators) {
    auto lit = seg::assign("8888888", "12.40");
    CHECK_EQ(int(lit[3].segments), int(seg::bits('1')));
    CHECK(lit[4].dp && !lit[5].dp);
    CHECK_EQ(int(lit[6].segments), int(seg::bits('0')));
    CHECK_EQ(int(lit[0].segments), 0);
    auto ut = seg::assign("88 888 88:88:88", "1 001 05:23:11");
    CHECK_EQ(int(ut[1].segments), int(seg::bits('1')));
    CHECK_EQ(int(ut[3].segments), int(seg::bits('0')));
    CHECK(ut[9].colon && ut[12].colon);
    auto over = seg::assign("888", "12345");  // too long: the left characters are dropped
    CHECK_EQ(int(over[0].segments), int(seg::bits('3')));
    auto l = seg::layout("888:88:88", 40);
    CHECK(l.w > 0 && l.h > 40);
}

// S-001: text sizes are nominal sizes, not cap heights. Every face that letters the shared type ramp must give each
// tier its cap height (within 8 %) at the Pi's 2520x1680. Crimson Pro (Steampunk figures) has small capitals
// (0.40 of the size) and is held to its own measured ratio until the owner sets its per-face sizes.
TEST(data_columns_split_numbers_from_units_and_align_the_decimal_point) {
    std::string n, unit;
    CHECK(split_number("250.0 km", n, unit) && n == "250.0" && unit == "km");
    CHECK(split_number("0.1111", n, unit) && n == "0.1111" && unit.empty());
    CHECK(split_number("2.50°", n, unit) && n == "2.50" && unit == "°");
    CHECK(split_number("-12 m/s", n, unit) && n == "-12" && unit == "m/s");
    CHECK(!split_number("37m 17s", n, unit) && !split_number("--", n, unit) && !split_number("3 of 4", n, unit));
    // The decimal points of "250.0 km" and "2400.6 m/s" land on one x.
    Screen screen(1920, 1080, "classic");
    Canvas& c = *screen.canvas;
    ClassicCockpitPainter p;
    std::vector<std::pair<std::string, Rect>> drawn;
    c.on_text = [&](const std::string& v, const Rect& r) { drawn.push_back({v, r}); };
    const DataColumns col{10 * c.u, 30 * c.u, 70 * c.u};
    data_value(c, p, col, 20 * c.u, "250.0 km", theme::VALUE, "T-1:00", theme::VALUE);
    data_value(c, p, col, 30 * c.u, "2400.6 m/s", theme::VALUE);
    std::vector<int> points;
    for (const auto& d : drawn)
        if (d.first == ".") points.push_back(d.second.x);
    CHECK(points.size() == 2 && points[0] == points[1]);
    c.on_text = nullptr;
}

TEST(type_ramp_cap_heights_meet_their_targets) {
    Screen s(2520, 1680);
    Canvas& c = *s.canvas;
    const std::string fonts = std::string(KSPHMI_SOURCE_DIR) + "/assets/fonts/";
    const std::string shared[] = {c.font_path(), fonts + "BarlowCondensed-SemiBold.ttf",
                                  fonts + "RobotoCondensed-SemiBold.ttf", fonts + "ChakraPetch-SemiBold.ttf",
                                  fonts + "Cinzel.ttf"};
    auto cap_units = [&](const std::string& face, float size) {
        const std::string previous = c.use_font(face);
        s.fill(Color{0, 0, 0});
        c.text("H", size, Color{255, 255, 255}, 20, 20);
        c.flush();
        c.use_font(previous);
        int top = -1, bottom = -1;
        for (int y = 0; y < 300; ++y)
            for (int x = 0; x < 300; ++x)
                if ((s.pixel(x, y) & 0xFF) >= 128) {
                    if (top < 0) top = y;
                    bottom = y;
                }
        return top < 0 ? 0.0 : (bottom - top + 1) / c.u;
    };
    for (const std::string& face : shared)
        for (const TypeTier& tier : type_ramp::ALL) {
            const double cap = cap_units(face, tier.size);
            if (std::fabs(cap - tier.cap) > .08 * tier.cap) std::printf("  %s size %.1f\n", face.c_str(), tier.size);
            CHECK_NEAR(cap, tier.cap, .08 * tier.cap);
        }
    for (const TypeTier& tier : type_ramp::ALL) {
        const double ratio = cap_units(fonts + "CrimsonPro.ttf", tier.size) / tier.size;
        CHECK_NEAR(ratio, .40, .03);
    }
}

TEST(instrument_skins_keep_the_layout_zones_and_text_inside_their_tiles) {
    for (const char* skin : {"apollo", "steampunk"})
    for (const auto& size : SIZES) {
        const int w = size.first, h = size.second;
        Screen s(w, h, skin);
        Display& d = *s.display;
        CHECK_EQ(d.skin(), std::string(skin));
        std::vector<Rect> tiles, active;
        d.on_tile_begin = [&](const Rect& r) { tiles.push_back(r), active.push_back(r); };
        d.on_tile_end = [&](const Rect&) { active.pop_back(); };
        double u = s.canvas->u;
        Rect res = std::string(skin) == "steampunk" ? Rect::f(2.5 * u, 46 * u, w * .44 - 2.5 * u, 18 * u) :
                   Rect::f(1.4 * u, 34 * u, w * .5 - 2.9 * u, 22 * u);
        int meters = 0;
        d.on_gauge = [&](const std::string& label, const Rect& r) {
            ++meters;
            if (!res.contains(r)) check::fail(__FILE__, __LINE__, "meter outside the resources panel: " + label);
        };
        s.canvas->on_text = [&](const std::string& t, const Rect& r) {
            Rect bounds = active.empty() ? Rect(0, 0, w, h) : active.back();
            if (!bounds.contains(r)) check::fail(__FILE__, __LINE__, "text outside its tile: " + t);
        };
        Snapshot base = demo();
        Systems all;
        all.current_stage = 3;
        for (const char* name : RESOURCE_NAMES) all.resources.push_back({name, 7.5, 100.0});
        for (int n : {3, 2, 1, 0}) all.stages.push_back({n, 10, 1234.0});
        Systems mixed;
        mixed.current_stage = 0;
        mixed.resources = {{"ElectricCharge", 4.0, 200.0}, {"LiquidFuel", 300.0, 1440.0}, {"Oxidizer", std::nullopt, std::nullopt},
                           {"MonoPropellant", 0.0, 0.0}, {"SolidFuel", 12345.6, 12345.6}, {"XenonGas", 0.0, 5700.0}};
        for (const std::optional<Systems>& systems : {base.systems, std::optional<Systems>{}, std::optional<Systems>{all},
                                                      std::optional<Systems>{mixed}}) {
            tiles.clear();
            meters = 0;
            Snapshot snap = base;
            snap.systems = systems;
            d.draw(snap, monotonic());
            CHECK_EQ(tiles.size(), size_t(10));
            int top = h, bottom = 0;
            for (const Rect& r : tiles) top = std::min(top, r.y), bottom = std::max(bottom, r.bottom());
            CHECK(bottom - top < h * .40);
            if (systems) CHECK(meters >= 4);
        }
        // escape trajectory and a huge periapsis countdown still fit their windows' tiles
        Snapshot escape = base;
        escape.eccentricity = 1.4, escape.periapsis = -2e6, escape.time_to_periapsis = 9e7;
        d.draw(escape, monotonic());
    }
}

TEST(apollo_panel_art_is_built_once_per_screen_kind) {
    Screen s(1260, 840, "apollo");
    DemoSource src;
    for (int i = 0; i < 4; ++i) s.display->draw(src.sample(i), monotonic());
    CHECK_EQ(s.display->apollo()->builds, 1);
    Snapshot waiting;
    s.display->draw(waiting, monotonic());
    s.display->draw(waiting, monotonic());
    CHECK_EQ(s.display->apollo()->builds, 2);
    // the classic skin is untouched by the option
    Screen classic(1260, 840);
    CHECK(classic.display->apollo() == nullptr);
}

TEST(skin_switches_at_runtime_from_the_context_and_keeps_its_cache) {
    Screen s(1260, 840);  // config: classic
    Snapshot snap = demo();
    s.display->draw(snap, monotonic());
    CHECK_EQ(s.display->skin(), std::string("classic"));
    CHECK(s.display->apollo() == nullptr);  // built lazily, only when first shown
    snap.skin = "apollo";  // the simulator asks for it on the context reply
    s.display->draw(snap, monotonic());
    CHECK_EQ(s.display->skin(), std::string("apollo"));
    CHECK_EQ(s.display->apollo()->builds, 1);
    snap.skin = "classic";
    s.display->draw(snap, monotonic());
    CHECK_EQ(s.display->skin(), std::string("classic"));
    snap.skin = "apollo";
    s.display->draw(snap, monotonic());
    CHECK_EQ(s.display->apollo()->builds, 1);  // its panel art survived the switch: no rebuild, no new texture
    snap.skin = "chrome";  // unknown: back to the [display] setting
    s.display->draw(snap, monotonic());
    CHECK_EQ(s.display->skin(), std::string("classic"));
    snap.skin = "";
    Screen a(1260, 840, "apollo");
    a.display->draw(snap, monotonic());
    CHECK_EQ(a.display->skin(), std::string("apollo"));
}

TEST(instrument_views_render_within_screen) {
    for (const char* skin : {"apollo", "steampunk"})
    for (const auto& size : {std::pair<int, int>{1260, 840}, {1920, 1080}, {2520, 1680}}) {
        const int w = size.first, h = size.second;
        Screen s(w, h, skin);
        s.canvas->on_text = [&](const std::string& label, const Rect& r) {
            if (!Rect(0, 0, w, h).contains(r)) check::fail(__FILE__, __LINE__, "text off screen: " + label);
        };
        for (const auto& v : views()) {
            Snapshot snap;
            snap.state = State::NoVessel;
            snap.scene = v.key;
            s.display->draw(snap, monotonic());
        }
        Snapshot waiting;
        waiting.detail = "connecting to kRPC at 192.168.1.2:50000";
        s.display->draw(waiting, monotonic());
        Snapshot no_vessel;
        no_vessel.state = State::NoVessel;
        s.display->draw(no_vessel, monotonic());
        Snapshot old = demo();
        old.vessel = "A very long vessel name that never fits on the name plate at all";
        old.received = monotonic() - 10;  // stale: NO DATA lamp
        s.display->draw(old, monotonic());
    }
}

TEST(apollo_full_frame_software_render_time) {
    Screen s(2520, 1680, "apollo");
    DemoSource src;
    auto t0 = std::chrono::steady_clock::now();
    s.display->draw(src.sample(0), monotonic());  // builds the panel art
    double build = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    t0 = std::chrono::steady_clock::now();
    for (int i = 1; i <= 5; ++i) s.display->draw(src.sample(i), monotonic());
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 5;
    std::printf("     apollo flight frame at 2520x1680: %.1f ms (panel art built once in %.0f ms)\n", ms, build);
    CHECK(ms < 1000);
}

// [display] skin = "auto" (the default): the KSP1 Stock look for KSP 1 and before any game, KSP2 Redux for Redux;
// the keyboard and the simulator's context reply still win (user, 2026-11-16), the later of the two requests.
TEST(auto_skin_follows_the_game) {
    Screen s(1280, 800, "auto");
    CHECK_EQ(s.display->skin(), std::string("ksp1"));
    Snapshot waiting;
    s.display->draw(waiting, 100.2);
    CHECK_EQ(s.display->skin(), std::string("ksp1"));
    Snapshot redux = demo(0);
    redux.game = "ksp2";
    s.display->draw(redux, monotonic());
    CHECK_EQ(s.display->skin(), std::string("ksp2"));
    Snapshot ksp1 = demo(0);
    ksp1.game = "ksp1";
    s.display->draw(ksp1, monotonic());
    CHECK_EQ(s.display->skin(), std::string("ksp1"));
    ksp1.skin = "steampunk";  // the simulator's context reply
    s.display->draw(ksp1, monotonic());
    CHECK_EQ(s.display->skin(), std::string("steampunk"));
    s.display->choose_skin("classic");  // Ctrl+1
    redux.skin = "steampunk";  // the context field repeats its value: the key holds (a change would release it)
    s.display->draw(redux, monotonic());
    CHECK_EQ(s.display->skin(), std::string("classic"));
    CHECK_EQ(Config().display.skin, std::string("auto"));
}

// The latest request wins (user, 2026-12-06; SkinChoice): a key holds while the context skin field repeats its
// value, a change of the field (also to none) releases the key. On the Pi a numpad skin key had made kspsim's
// terminal / bit8 / bit16 / config buttons do nothing ("context skin: terminal" logged, apollo "keyboard" shown).
TEST(skin_latest_request_wins_between_key_and_context) {
    Screen s(1280, 800, "steampunk");
    Snapshot snap = demo(0);
    auto shown = [&](const std::string& context) {
        snap.skin = context;
        s.display->draw(snap, monotonic());
        return s.display->skin();
    };
    CHECK_EQ(shown(""), std::string("steampunk"));  // no field (the game's plugin): the [display] setting
    s.display->choose_skin("apollo");  // a key, no context field at all: holds, as before
    CHECK_EQ(shown(""), std::string("apollo"));
    CHECK_EQ(shown(""), std::string("apollo"));
    CHECK_EQ(shown("terminal"), std::string("terminal"));  // the field changes: the context wins
    CHECK_EQ(shown("terminal"), std::string("terminal"));
    s.display->choose_skin("ksp1");  // a later key wins again...
    CHECK_EQ(shown("terminal"), std::string("ksp1"));
    CHECK_EQ(shown("terminal"), std::string("ksp1"));  // ...while the field only repeats its value
    CHECK_EQ(shown("classic"), std::string("classic"));  // until it changes again
    s.display->choose_skin("apollo");
    CHECK_EQ(shown("classic"), std::string("apollo"));
    CHECK_EQ(shown(""), std::string("steampunk"));  // the field goes away ("config"): the [display] setting
    CHECK_EQ(shown(""), std::string("steampunk"));
    CHECK_EQ(shown("chrome"), std::string("steampunk"));  // an unknown name is no skin, the setting stays

    // A display built later (new screen size) keeps the choice and what it was weighed against (main.cpp build_view).
    s.display->choose_skin("ksp2");
    CHECK_EQ(shown("classic"), std::string("classic"));
    s.display->choose_skin("apollo");
    Screen later(1280, 800, "steampunk");
    later.display->restore_skin_choice(s.display->skin_choice());
    snap.skin = "classic";
    later.display->draw(snap, monotonic());
    CHECK_EQ(later.display->skin(), std::string("apollo"));

    // A non-empty first value applies even after an earlier key; a key pressed after it wins.
    Screen first(1280, 800, "steampunk");
    first.display->choose_skin("apollo");
    snap.skin = "bit8";
    first.display->draw(snap, monotonic());
    CHECK_EQ(first.display->skin(), std::string("bit8"));
    first.display->choose_skin("apollo");
    first.display->draw(snap, monotonic());
    CHECK_EQ(first.display->skin(), std::string("apollo"));
}

// The touch screen's header and control strip stayed in a pixel skin (bit16) after another skin was chosen
// (user, 2026-12-06): the overlay key was the bar's text alone (no skin) and was taken before draw() resolved the
// new skin. Now main.cpp resolves the skin first and the key carries it.
TEST(touch_overlay_repaints_on_a_skin_change) {
    Screen s(1280, 800, "bit16");
    Snapshot snap = demo(0);
    snap.skin = "";
    s.display->draw(snap, monotonic());
    CHECK_EQ(s.display->skin(), std::string("bit16"));
    const double now = monotonic();
    const TouchStatus before = touch_status(snap, now, s.display->skin(), nullptr);
    const std::string drawn = touch_overlay_key(s.display->skin(), &before);
    s.display->choose_skin("ksp1");  // the numpad key, between two frames
    s.display->resolve_skin(snap);   // what main.cpp does before keying the overlay
    CHECK_EQ(s.display->skin(), std::string("ksp1"));
    const TouchStatus after = touch_status(snap, now, s.display->skin(), nullptr);
    CHECK(touch_overlay_key(s.display->skin(), &after) != drawn);  // the chrome is repainted in ksp1
    CHECK(touch_overlay_key("bit16", nullptr) != touch_overlay_key("classic", nullptr));
    s.display->resolve_skin(snap);  // idempotent: draw() resolving again keeps the choice
    s.display->draw(snap, monotonic());
    CHECK_EQ(s.display->skin(), std::string("ksp1"));
}

// KSPHMI_SHOTS=DIR saves the apollo screens that --demo --screenshot cannot reach (facility, no vessel, stale).
TEST(eva_flight_screen_shows_the_kerbal_and_no_craft_controls_in_every_skin) {
    // A kerbal on EVA (user, 2026-12-01: VESSEL "looked weird", the NavBall "made no sense"): what a kerbal does not
    // have (stages, side view, SAS, RCS, throttle, maneuver node) is not shown at all, not as placeholders.
    const std::set<std::string> never = {"NO VESSEL DATA", "FUEL", "HEAT", "EMPTY", "RCS", "SAS", "THR", "HOLD",
                                         "NO MANEUVER NODE", "PE SURFACE", "PE SURF", "PE ATMO", "Stage data unavailable",
                                         "STAGE DATA UNAVAILABLE", "No pending activation stages", "CURRENT --",
                                         "APOAPSIS (PLAN)", "NOT INSTALLED", "N/A", "UNKNOWN", "ABSENT"};
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : SIZES) {
            const int w = size.first, h = size.second;
            Screen s(w, h, skin);
            const bool deck = std::string(skin) != "classic" && std::string(skin) != "steampunk";
            Rect card = flight_layout(*s.canvas, deck).vessel;
            // S-022: every skin with NEXT EVENTS moves the card to the left column when nothing is coming up (the list
            // collapses to one line); Classic has no such list.
            const std::string sk = skin;
            const double u = s.canvas->u;
            CHECK(eva_card_left(demo_eva(0)));
            if (sk == "ksp1" || sk == "ksp2" || is_retro_skin(sk)) card = Rect::f(1.1 * u, 63.5 * u, w * .48 - 1.1 * u, 35 * u);
            if (sk == "apollo") card = Rect::f(1.4 * u, 69 * u, w * .5 - 2.9 * u, h - 70 * u);
            if (sk == "steampunk") card = Rect::f(2.5 * u, 67.2 * u, w * .44 - 2.5 * u, h - 67.2 * u);
            std::map<std::string, Rect> seen;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                seen[t] = r;
                if (!Rect(0, 0, w, h).contains(r)) check::fail(__FILE__, __LINE__, std::string(skin) + ": off screen: " + t);
                if (never.count(t)) check::fail(__FILE__, __LINE__, std::string(skin) + ": shown on EVA: " + t);
            };
            std::vector<std::string> meters;
            s.display->on_gauge = [&](const std::string& label, const Rect&) { meters.push_back(label); };
            for (double ut : {0.0, 1.0}) s.display->draw(demo_eva(ut), monotonic());
            for (const char* text : {"ALAN KERMAN", "PILOT", "LEVEL 4"}) {
                auto it = seen.find(text);
                CHECK(it != seen.end());
                if (it != seen.end() && !card.contains(it->second))
                    check::fail(__FILE__, __LINE__, std::string(skin) + ": outside the kerbal card: " + text);
            }
            CHECK(!meters.empty());
            for (const auto& m : meters)
                if (m != "EVA PROPELLANT" && m != "EVA Propellant")
                    check::fail(__FILE__, __LINE__, std::string(skin) + ": EVA meter " + m);
            // Back to a ship: the craft panels return (the cached art follows).
            seen.clear();
            s.canvas->on_text = [&](const std::string& t, const Rect& r) { seen[t] = r; };
            s.display->draw(demo(), monotonic());
            CHECK(!seen.count("PILOT"));
        }
}

TEST(glance_scene_shows_hero_values_in_every_skin) {
    // S-031 (owner Q2): GLANCE is the last scene (the 11th since SCANSAT); "<" on INSTRUMENTS wraps to it. Its values
    // are drawn at HERO / CRITICAL sizes, inside the screen, and its ribbon tabs are hit.
    CHECK_EQ(FLIGHT_SCENES, 11);
    CHECK(step_scene(FlightScene::Instruments, -1) == FlightScene::Glance);
    CHECK(step_scene(FlightScene::Glance, 1) == FlightScene::Instruments);
    CHECK(parse_flight_scene("glance") == FlightScene::Glance);
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : SIZES) {
            const int w = size.first, h = size.second;
            Screen s(w, h, skin);
            std::map<std::string, Rect> seen;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                if (!seen.count(t) || seen[t].h < r.h) seen[t] = r;  // the tallest of equal strings
                if (!Rect(0, 0, w, h).contains(r)) check::fail(__FILE__, __LINE__, std::string(skin) + ": off screen: " + t);
            };
            s.display->set_flight_scene(FlightScene::Glance);
            const Snapshot snap = demo(0);
            for (int i = 0; i < 2; ++i) s.display->draw(snap, monotonic());
            CHECK(s.display->glance_shown());
            const bool lettered = std::string(skin) == "apollo" || std::string(skin) == "steampunk";
            if (!lettered) {
                const auto events = flight_events(snap);
                CHECK(!events.empty());
                auto it = events.empty() ? seen.end() : seen.find("T-" + fmt::mmss(events.front().seconds));
                CHECK(it != seen.end());
                // the countdown at HERO size or larger (cap >= 3.1u): its line is at least 6u tall
                if (it != seen.end()) CHECK(it->second.h >= 6 * s.canvas->u * .77);
            }
            const GlanceSceneLayout l = glance_scene_layout(*s.canvas);
            for (int i = 0; i < FLIGHT_SCENES; ++i) {
                const Rect& t = l.ribbon.tabs[size_t(i)];
                const auto hit = s.display->glance_hit(t.centerx(), t.centery());
                CHECK(hit && hit->index == i);
            }
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                if (w == 2520) CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_glance.png"));
        }
}

TEST(facility_screens_show_the_space_program_strip_in_every_skin) {
    // S-029: the Tracking Station's SPACE PROGRAM strip on every facility screen, from the same fleet report; without
    // one, a dim line and no values (owner Q3: only what is received).
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const char* scene : {"mission_control", "astronaut_complex", "space_center"}) {
            Screen s(1920, 1080, skin);
            std::set<std::string> seen;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                seen.insert(t);
                if (!Rect(0, 0, 1920, 1080).contains(r)) check::fail(__FILE__, __LINE__, std::string(skin) + ": off screen: " + t);
            };
            Snapshot snap = demo_tracking(0);
            snap.scene = scene;
            for (int i = 0; i < 2; ++i) s.display->draw(snap, monotonic());
            const bool lettered = std::string(skin) == "apollo" || std::string(skin) == "steampunk";
            if (!lettered)
                for (const char* text : {"FUNDS", "2,087,801", "CREW IN FLIGHT"})
                    if (!seen.count(text)) check::fail(__FILE__, __LINE__, std::string(skin) + " " + scene + ": missing " + text);
            snap.fleet.reset();
            seen.clear();
            s.display->draw(snap, monotonic());
            CHECK(!seen.count("2,087,801"));
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                if (std::string(scene) == "mission_control") {
                    snap = demo_tracking(0), snap.scene = scene;
                    s.display->draw(snap, monotonic());
                    CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_mission_control_program.png"));
                }
        }
}

TEST(facility_screens_show_the_buildings_own_data_in_every_skin) {
    // S-029: the left half under the strip holds the building's own data from the fleet report (Mission Control the
    // contract titles, the Astronaut Complex the crewed vessels, ...); the checklist moves to the right half. Without
    // a report one dim line and no values. KSPHMI_SHOTS=DIR saves <skin>_<scene>_<WxH>.png.
    const std::pair<int, int> sizes[] = {{2520, 1680}, {1920, 1080}, {1600, 1200}};
    const char* scenes[] = {"space_center", "mission_control", "astronaut_complex", "research", "administration", "sph", "vab"};
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& [w, h] : sizes)
            for (const char* scene : scenes) {
                Screen s(w, h, skin);
                std::map<std::string, Rect> seen;
                const std::string where = std::string(skin) + " " + scene + " " + std::to_string(w) + ": ";
                s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                    seen[t] = r;
                    if (!Rect(0, 0, w, h).contains(r)) check::fail(__FILE__, __LINE__, where + "off screen: " + t);
                };
                Snapshot snap = demo_tracking(0);
                snap.scene = scene;
                for (int i = 0; i < 2; ++i) s.display->draw(snap, monotonic());
                const bool lettered = std::string(skin) == "apollo" || std::string(skin) == "steampunk";
                std::vector<std::string> expect;
                if (std::string(scene) == "mission_control") expect = {"Explore the Mun", "ACTIVE"};
                if (std::string(scene) == "astronaut_complex") expect = {"KERBALS IN FLIGHT", "Elios 1", "Mun Lander"};
                if (std::string(scene) == "space_center") expect = {"KERBIN", "MUN", "VESSELS (DEBRIS AND FLAGS LEFT OUT)"};
                if (std::string(scene) == "research") expect = {"SCIENCE TO SPEND", "179"};
                if (!lettered)
                    for (const std::string& text : expect) {
                        auto it = seen.find(text);
                        if (it == seen.end()) check::fail(__FILE__, __LINE__, where + "missing " + text);
                        else if (it->second.right() > w / 2) check::fail(__FILE__, __LINE__, where + "not in the left half: " + text);
                    }
                if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                    CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_" + scene + "_" + std::to_string(w) + "x" +
                                                  std::to_string(h) + ".png"));
                snap.fleet.reset();
                seen.clear();
                s.display->draw(snap, monotonic());
                CHECK(!seen.count("Explore the Mun") && !seen.count("Elios 1"));
            }
}

TEST(tracking_station_shows_the_fleet_in_every_skin) {
    // The Tracking Station "felt empty" (user, 2026-12-02): the program strip, the system scope and the fleet list.
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : SIZES) {
            const int w = size.first, h = size.second;
            Screen s(w, h, skin);
            std::set<std::string> seen;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                seen.insert(t);
                if (!Rect(0, 0, w, h).contains(r)) check::fail(__FILE__, __LINE__, std::string(skin) + ": off screen: " + t);
            };
            for (double now : {0.0, 9.0}) s.display->draw(demo_tracking(now), monotonic());
            auto has = [&](const std::string& part) {
                for (std::string t : seen) {
                    for (char& ch : t) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                    if (t.find(part) != std::string::npos) return true;
                }
                return false;
            };
            // Apollo and Steampunk letter-space their painter text glyph by glyph: only the plain skins are read back.
            const bool lettered = std::string(skin) == "apollo" || std::string(skin) == "steampunk";
            CHECK(!seen.empty());
            for (const char* text : {"FUNDS", "2,087,801", "KERBOL", "COMING DOWN", "STATION DEBRIS", "ELIOS 1"})
                if (!lettered && !has(text)) check::fail(__FILE__, __LINE__, std::string(skin) + ": missing " + text);
            if (has("ACTIVE MISSIONS")) check::fail(__FILE__, __LINE__, std::string(skin) + ": static cards drawn too");
            // Without a fleet (KSP 2, an older kRPC answer) the static cards stay.
            Snapshot bare = demo_tracking(0);
            bare.fleet.reset();
            seen.clear();
            s.display->draw(bare, monotonic());
            if (!has("ACTIVE MISSIONS") && std::string(skin) == "classic")  // the others bake the cards into cached art
                check::fail(__FILE__, __LINE__, std::string(skin) + ": no static cards without a fleet");
        }
}

TEST(translucent_shapes_stay_translucent_whatever_blend_mode_was_left_on_the_renderer) {
    // The Pi, 2026-12-04: after the VESSEL 3D view (or a MAP VIEW sphere cache) cleared its render target with the
    // draw blend mode NONE and left it set, every translucent shape on the GPU renderer was drawn opaque (a solid
    // green Tracking Station sweep over the planets). The software path reset it on its next opaque batch; an
    // anti-aliased Canvas (the GPU path) never did. Each batch now sets the mode itself.
    for (bool antialias : {false, true}) {
        SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, 64, 64, 32, SDL_PIXELFORMAT_ARGB8888);
        SDL_Renderer* renderer = SDL_CreateSoftwareRenderer(surface);
        {
            Canvas c(renderer, 64, 64, antialias);
            for (int frame = 0; frame < 60; ++frame) {
                c.clear(Color{0, 0, 0});
                SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);  // as a raw render-target clear leaves it
                c.polygon({{8, 8}, {56, 8}, {56, 56}, {8, 56}}, Color{theme::GOOD.r, theme::GOOD.g, theme::GOOD.b, 56}, false);
                c.fill_rect(0, 0, 4, 4, Color{theme::GOOD.r, theme::GOOD.g, theme::GOOD.b, 56});
                c.flush();
            }
            auto at = [&](int x, int y) { return static_cast<const uint32_t*>(surface->pixels)[y * (surface->pitch / 4) + x]; };
            for (uint32_t px : {at(32, 32), at(2, 2)}) {
                const int g = int((px >> 8) & 0xFF);
                if (std::abs(g - theme::GOOD.g * 56 / 255) > 3)
                    check::fail(__FILE__, __LINE__, std::string(antialias ? "anti-aliased" : "plain") +
                                                        ": not blended, green " + std::to_string(g));
            }
        }
        SDL_DestroyRenderer(renderer);
        SDL_FreeSurface(surface);
    }
    // The whole chain: the VESSEL 3D view, then the Tracking Station, matches the same after the wireframe view.
    for (const char* skin : {"classic", "ksp1"}) {
        const int W = 1260, H = 840;
        Screen fresh(W, H, skin, Config(), true), after(W, H, skin, Config(), true);
        after.display->set_vessel_3d_allowed(true);
        Snapshot flight = demo(0);
        flight.contract_events.reset();
        const Snapshot tracking = demo_tracking(0);
        for (Screen* s : {&fresh, &after}) {
            s->display->set_flight_scene(FlightScene::Vessel);
            s->display->draw(flight, 1);
            CHECK(s->display->vessel_model_drawn() == (s == &after));
            s->display->draw(tracking, 2);
        }
        long differ = 0;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) differ += after.pixel(x, y) != fresh.pixel(x, y);
        if (differ > 0) check::fail(__FILE__, __LINE__, std::string(skin) + ": " + std::to_string(differ) + " pixels differ");
    }
}

TEST(the_games_body_look_replaces_the_illustration) {
    // Duna with BodyThemes' "Duna is alive" (user, 2026-12-02: the HMI kept it red): an all-blue look must turn the
    // ORBIT planet blue in every skin that draws in colour.
    BodyLook ocean;
    ocean.width = 32, ocean.height = 16, ocean.hash = "0cea0001";
    for (int i = 0; i < 32 * 16; ++i) ocean.rgb.insert(ocean.rgb.end(), {20, 90, 230});
    ocean.average[0] = 20, ocean.average[1] = 90, ocean.average[2] = 230;
    auto looks = std::make_shared<BodyLooks>();
    (*looks)["Duna"] = std::make_shared<const BodyLook>(ocean);
    for (const char* skin : {"classic", "ksp1"}) {
        Screen s(1280, 800, skin);
        Snapshot duna = demo(500);
        duna.body = "Duna", duna.body_radius = 320000, duna.atmosphere_depth = 50000;
        auto bluish = [&] {
            long red = 0, blue = 0;
            const auto* px = static_cast<const uint8_t*>(s.surface->pixels);
            for (int y = 0; y < s.surface->h; ++y)
                for (int x = 0; x < s.surface->w; ++x) {
                    const uint32_t p = *reinterpret_cast<const uint32_t*>(px + y * s.surface->pitch + x * 4);
                    const int r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
                    if (b > 150 && b > r + 80 && g > 50 && g < 140) ++blue;
                    if (r > 150 && r > b + 80 && g < 120) ++red;
                }
            return std::make_pair(red, blue);
        };
        OrbitArt::set_looks(nullptr);
        s.display->draw(duna, monotonic());
        const auto stock = bluish();
        duna.body_looks = looks;
        s.display->draw(duna, monotonic());
        const auto themed = bluish();
        if (!(themed.second > stock.second + 50 && themed.first <= stock.first))
            check::fail(__FILE__, __LINE__, std::string(skin) + ": the look did not replace Duna's illustration");
        if (const char* dir = std::getenv("KSPHMI_SHOTS")) {
            if (const char* file = std::getenv("KSPHMI_LOOK_DUNA")) {  // a real capture, 256 x 128 RGB
                FILE* f = std::fopen(file, "rb");
                BodyLook real = ocean;
                real.width = 256, real.height = 128, real.hash = "real0001", real.rgb.assign(256 * 128 * 3, 0);
                if (f && std::fread(real.rgb.data(), 1, real.rgb.size(), f) == real.rgb.size()) {
                    (*looks)["Duna"] = std::make_shared<const BodyLook>(real);
                    s.display->draw(duna, monotonic());
                }
                if (f) std::fclose(f);
            }
            CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_duna_look.png"));
        }
    }
    OrbitArt::set_looks(nullptr);
}

// KSPHMI_SHOTS=DIR: INSTRUMENTS with several cautions at once, in every skin, to review which one the single
// caution window shows (Apollo lamp, Steampunk jewel, KSP1/KSP2 status button, Classic header word), the "+N" count
// of the others and the value colours (PERIAPSIS, resource readouts; MonoPropellant 5 % = red, fuel 18 % = amber).
// a: PE SURF + LOW FUEL + ESCAPE (an impact on a hyperbolic arc); b: LOW FUEL + ESCAPE, periapsis above the air;
// c: a stale sample, NO DATA + PE ATMO + LOW FUEL + ESCAPE.
TEST(caution_order_screenshots_on_request) {
    const char* dir = std::getenv("KSPHMI_SHOTS");
    if (!dir) return;
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        Screen s(2520, 1680, skin);
        for (const char* state : {"a", "b", "c"}) {
            Snapshot snap = demo(1200);
            snap.eccentricity = 1.2, snap.vertical_speed = -200;  // falling: PE SURF warns only then
            snap.periapsis = state[0] == 'a' ? -50000 : state[0] == 'b' ? 250000 : 40000;
            for (auto& r : snap.systems->resources)
                if (r.name == "LiquidFuel" || r.name == "Oxidizer") r.amount = *r.capacity * .18;
                else if (r.name == "MonoPropellant") r.amount = *r.capacity * .05;
            const double now = monotonic();
            snap.received = state[0] == 'c' ? now - 10 : now;
            s.display->draw(snap, now);
            CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_caution_order_" + state + ".png"));
        }
    }
}

// The shared caution order (owner, 2026-12-05): PE SURF is reported red in Apollo and Steampunk, LOW FUEL and
// ESCAPE amber; Steampunk's UPLINK, SAS and RCS jewels are green (R-003).
TEST(apollo_and_steampunk_report_pe_surf_red_and_status_lamps_green) {
    for (const char* skin : {"apollo", "steampunk"}) {
        Screen s(1260, 840, skin);
        Snapshot snap = demo(1200);
        snap.eccentricity = 1.2, snap.periapsis = -50000, snap.vertical_speed = -200;
        for (auto& r : snap.systems->resources)
            if (r.name == "LiquidFuel") r.amount = *r.capacity * .18;
        double now = monotonic();
        snap.received = now;
        s.display->draw(snap, now);  // creates the skin
        std::map<std::string, std::optional<Color>> seen;
        ApolloSkin* look = std::string(skin) == "apollo" ? s.display->apollo() : s.display->steampunk();
        CHECK(look != nullptr);
        if (!look) continue;
        look->on_lamp = [&](const std::string& legend, const Color* lit) {
            seen[legend] = lit ? std::optional<Color>(*lit) : std::nullopt;
        };
        now = monotonic();
        snap.received = now;
        s.display->draw(snap, now);
        auto red = [](const Color& c) { return c.r > 200 && c.g < 110 && c.b < 110; };
        auto amber = [](const Color& c) { return c.r > 200 && c.g > 150 && c.b < 100; };
        auto green = [](const Color& c) { return c.g > 200 && c.r < 180 && c.b < 180; };
        CHECK(seen["PE SURF"] && red(*seen["PE SURF"]));
        CHECK(seen["LOW FUEL"] && amber(*seen["LOW FUEL"]));
        CHECK(seen["ESCAPE"] && amber(*seen["ESCAPE"]));
        CHECK(seen.count("PE ATMO") && !seen["PE ATMO"]);
        CHECK(seen["UPLINK"] && green(*seen["UPLINK"]));
        if (snap.nav && snap.nav->sas) CHECK(seen["SAS"] && green(*seen["SAS"]));
        // The approved hex values (F1, R-003): Apollo #F64E3A / #F6BE3E, status lamps #9BF28B; Steampunk
        // #F64230 / #FFB22A, status jewels #7CE878.
        const bool apollo = std::string(skin) == "apollo";
        CHECK(seen["PE SURF"] && *seen["PE SURF"] == (apollo ? Color{246, 78, 58} : Color{246, 66, 48}));
        CHECK(seen["LOW FUEL"] && *seen["LOW FUEL"] == (apollo ? Color{246, 190, 62} : Color{255, 178, 42}));
        CHECK(seen["UPLINK"] && *seen["UPLINK"] == (apollo ? Color{155, 242, 139} : Color{124, 232, 120}));
    }
}

namespace {
// A demo vessel on an escape trajectory (ESCAPE) with LiquidFuel and Oxidizer at `fuel` and ElectricCharge at
// `power`; `stale` makes the sample 10 s old (NO DATA).
Snapshot caution_snapshot(double now, bool stale_sample, double periapsis, double power, double fuel) {
    Snapshot snap = demo(1200);
    snap.eccentricity = 1.2, snap.periapsis = periapsis, snap.vertical_speed = -200;
    for (auto& r : snap.systems->resources)
        if (r.name == "ElectricCharge") r.amount = *r.capacity * power;
        else if (r.name == "LiquidFuel" || r.name == "Oxidizer") r.amount = *r.capacity * fuel;
    snap.received = stale_sample ? now - 10 : now;
    return snap;
}
}  // namespace

// R-001b (owner, 2026-12-05): the single caution window holds the shown legend and the " +N" count of the others at
// the longest combinations, shrunk to fit and never cut or spilled, in every skin and at the HMI's screen sizes:
// Apollo's fourth lamp (lamp width - 1.2u), Steampunk's CAUTION jewel (the room right of the jewel), the KSP1/KSP2
// status button (width - 0.7u) and Classic's header word (3.4u, right-aligned at w - 2.5u, clear of the vessel name).
TEST(the_caution_legend_and_its_count_fit_the_window_in_every_skin) {
    struct Case {
        bool stale;
        double periapsis, power, fuel;
        const char *instrument, *game, *classic;
    };
    const Case cases[] = {
        {true, 40000, .05, .18, "NO DATA +4", "NO DATA 10s +4", "NO DATA 10s +4"},  // + PE ATMO, LOW PWR, LOW FUEL, ESCAPE
        {false, -50000, .05, .18, "PE SURF +3", "PE SURFACE +3", "PE SURF +3"},
        {false, 250000, .05, .18, "LOW PWR +2", "LOW POWER +2", "LOW PWR +2"},
        {false, 250000, 1, .18, "LOW FUEL +1", "LOW FUEL +1", "LOW FUEL +1"},
    };
    const std::pair<int, int> sizes[] = {{2520, 1680}, {1920, 1080}, {1260, 840}, {1024, 600}};
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        const std::string name = skin;
        for (const auto& [width, height] : sizes) {
            Screen s(width, height, skin);
            const double u = s.canvas->u, w = s.canvas->w;
            std::vector<std::pair<std::string, Rect>> texts;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                if (r.y < 7 * u) texts.emplace_back(t, r);  // the header band
            };
            for (const Case& k : cases) {
                const double now = monotonic();
                const Snapshot snap = caution_snapshot(now, k.stale, k.periapsis, k.power, k.fuel);
                texts.clear();
                s.display->draw(snap, now);
                const std::string want =
                    name == "classic" ? k.classic : name == "ksp1" || name == "ksp2" || is_retro_skin(name) ? k.game : k.instrument;
                const std::string where =
                    name + " " + std::to_string(width) + "x" + std::to_string(height) + " " + want;
                if (name == "steampunk") {
                    // label() draws one glyph at a time: gather the jewel's glyphs left to right.
                    const Rect jewel = Rect::f(w * .60 + 3 * w * .10, .9 * u, w * .10 - 1.2 * u, 5.2 * u);
                    std::vector<std::pair<std::string, Rect>> glyphs;
                    for (const auto& t : texts)
                        if (t.second.x >= jewel.x && t.second.centery() < jewel.bottom()) glyphs.push_back(t);
                    std::sort(glyphs.begin(), glyphs.end(),
                              [](const auto& a, const auto& b) { return a.second.x < b.second.x; });
                    std::string shown, expected;
                    int right = 0;
                    for (const auto& g : glyphs) shown += g.first, right = std::max(right, g.second.right());
                    for (char ch : want)
                        if (ch != ' ') expected += ch;
                    if (shown != expected || right > jewel.right() - .2 * u + 1)
                        std::fprintf(stderr, "  %s: shown '%s', right %d of %d\n", where.c_str(), shown.c_str(), right,
                                     jewel.right());
                    CHECK(shown == expected);
                    CHECK(right <= jewel.right() - .2 * u + 1);
                    continue;
                }
                const Rect* found = nullptr;
                for (const auto& t : texts)
                    if (t.first == want) found = &t.second;
                if (!found) std::fprintf(stderr, "  %s: legend not drawn whole\n", where.c_str());
                CHECK(found != nullptr);
                if (!found) continue;
                const Rect r = *found;
                Rect room;
                if (name == "apollo") {
                    const Rect lamp = Rect::f(w * .79 + 3 * (w * .205 / 4), 1.2 * u, w * .205 / 4 - .55 * u, 3.7 * u);
                    room = Rect::f(lamp.x + .6 * u, lamp.y, lamp.w - 1.2 * u, lamp.h);
                } else if (name == "ksp1" || name == "ksp2" || is_retro_skin(name)) {
                    const Rect button = Rect::f(w * .86, 1.0 * u, w * .13 - 1.2 * u, 4.3 * u);
                    room = Rect::f(button.x + .35 * u, button.y, button.w - .7 * u, button.h);
                } else {
                    // Classic: the dot (0.9u, 1.6u left of the word) stays clear of the vessel name.
                    int name_right = 0;
                    for (const auto& t : texts)
                        if (t.first == snap.vessel) name_right = t.second.right();
                    CHECK(name_right > 0);
                    room = Rect::f(name_right + 2.5 * u + u, 0, w - 2.5 * u - (name_right + 3.5 * u), 7 * u);
                }
                const bool inside = r.x >= room.x - 1 && r.right() <= room.right() + 1;
                if (!inside)
                    std::fprintf(stderr, "  %s: text %d..%d, room %d..%d\n", where.c_str(), r.x, r.right(), room.x,
                                 room.right());
                CHECK(inside);
            }
        }
    }
}

// R-021 (owner, 2026-12-05): Apollo's fourth annunciator is a master caution. Unlit, its engraved legend (cached
// art) reads CAUTION in the dim ink #778F75 and the live layer leaves it alone; lit, the live face shows the top
// caution and covers the engraving.
TEST(apollo_unlit_caution_lamp_reads_caution) {
    Screen s(1260, 840, "apollo");
    const double u = s.canvas->u, w = s.canvas->w;
    const Rect lamp = Rect::f(w * .79 + 3 * (w * .205 / 4), 1.2 * u, w * .205 / 4 - .55 * u, 3.7 * u);
    double now = monotonic();
    Snapshot calm = caution_snapshot(now, false, 250000, 1, 1);
    calm.eccentricity = .1;
    CHECK(top_caution(caution_flags(calm, now, resource_fraction(calm, "LiquidFuel"))) == Caution::None);
    std::vector<std::string> texts;
    s.canvas->on_text = [&](const std::string& t, const Rect& r) {
        if (r.centerx() > lamp.x && r.centerx() < lamp.right() && r.centery() < lamp.bottom()) texts.push_back(t);
    };
    {
        FlightDeck deck(*s.display);
        deck.draw(*s.canvas, true, calm, 0);  // the panel art, as ApolloSkin caches it
        CHECK(texts.size() == 1 && texts[0] == "CAUTION");
        texts.clear();
        deck.draw(*s.canvas, false, calm, now);  // unlit: nothing over the engraving
        CHECK(texts.empty());
        Snapshot low = caution_snapshot(now, false, 250000, 1, .18);
        low.eccentricity = .1;
        texts.clear();
        deck.draw(*s.canvas, false, low, now);
        CHECK(texts.size() == 1 && texts[0] == "LOW FUEL");
    }
    s.canvas->on_text = nullptr;
    auto dim_pixels = [&](const Rect& r) {
        int n = 0;
        for (int y = r.y; y < r.bottom(); ++y)
            for (int x = r.x; x < r.right(); ++x) n += s.pixel(x, y) == 0x778F75;
        return n;
    };
    now = monotonic(), calm.received = now;
    s.display->draw(calm, now);
    CHECK(dim_pixels(lamp) > 0);
    Snapshot low = caution_snapshot(now, false, 250000, 1, .18);
    low.eccentricity = .1;
    s.display->draw(low, now);
    CHECK(dim_pixels(lamp.inflate(-.5 * u, -.5 * u)) == 0);
}

// F1 (owner, 2026-12-05): Classic's header word shows the top caution in flight with fresh data (WARN #FFBA48, PE
// SURF BAD #FF5C5C), LIVE in GOOD #60DE8C when none; NO DATA stays WARN. KSP1/KSP2 keep their words (PE SURFACE,
// LOW POWER) on the status button, amber #F8C72F / red #F85543. The colour is read from the Classic dot's centre and
// from the left edge of the KSP button.
// S-003 / S-004 / S-018: text tokens keep WCAG AA (4.5:1) on the surfaces they are drawn on.
TEST(text_tokens_reach_aa_contrast_on_their_surfaces) {
    auto lin = [](uint8_t v) {
        const double c = v / 255.0;
        return c <= .03928 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4);
    };
    auto lum = [&](Color c) { return .2126 * lin(c.r) + .7152 * lin(c.g) + .0722 * lin(c.b); };
    auto ratio = [&](Color a, Color b) {
        const double x = lum(a) + .05, y = lum(b) + .05;
        return std::max(x, y) / std::min(x, y);
    };
    const Color apollo_plate{177, 180, 175}, apollo_light_plate{188, 191, 185};  // #B1B4AF darkest, #BCBFB9
    for (Color ink : {theme::PLATE_GOOD, theme::PLATE_CAUTION, theme::PLATE_WARNING}) {
        CHECK(ratio(ink, apollo_plate) >= 4.6);
        CHECK(ratio(ink, apollo_light_plate) >= 4.6);
    }
    CHECK(ratio(theme::MUTED, theme::PANEL) >= 4.5);
    CHECK(ratio(theme::MUTED, theme::BG) >= 4.5);
    CHECK(lum(theme::MUTED) < lum(theme::LABEL));  // the hierarchy holds
    CHECK(ratio(Color{124, 134, 160}, Color{14, 19, 29}) >= 4.5);  // KSP2 caption on its well
    CHECK(ratio(Color{124, 134, 160}, Color{26, 29, 30}) >= 4.5);  // KSP1's
    CHECK(ratio(theme::BAND_INK, Color{248, 199, 47}) >= 4.5);
    CHECK(ratio(theme::BAND_INK, Color{248, 85, 67}) >= 4.5);
    CHECK(ratio(theme::BAND_INK, theme::WARN) >= 4.5);
    CHECK(ratio(theme::BAND_INK, theme::BAD) >= 4.5);
}

// S-019: Apollo letters its data columns on the charcoal module of ORBIT DATA (#0D1010); Steampunk keeps its plate.
TEST(apollo_data_columns_sit_on_the_charcoal_module) {
    for (const char* skin : {"apollo", "steampunk"}) {
        const bool apollo = std::string(skin) == "apollo";
        Screen s(2520, 1680, skin);
        const double u = s.canvas->u;
        auto module_at = [&](const Rect& frame) {  // a pixel inside the module, clear of any lettering
            return s.pixel(int(frame.right() - 1.4 * u), int(frame.bottom() - 1.4 * u)) == 0x0D1010;
        };
        const double now = monotonic();
        s.display->set_flight_scene(FlightScene::Docking);
        s.display->draw(demo(), now);
        const DockingSceneLayout dl = docking_scene_layout(*s.canvas);
        CHECK(module_at(dl.approach) == apollo);
        CHECK(module_at(dl.alignment) == apollo);
        s.display->set_flight_scene(FlightScene::Vessel);
        s.display->draw(demo(), now);
        CHECK(module_at(vessel_scene_layout(*s.canvas).data) == apollo);
    }
}

// S-004: a caution / warning tile value also fills its title row with the state colour and a dark mark (triangle /
// square), so amber among green tiles does not rest on hue alone.
TEST(caution_tiles_fill_their_title_row_with_a_mark_in_classic_and_game_skins) {
    struct Case {
        double periapsis;
        uint32_t classic, game;
    };
    const Case cases[] = {{40000, 0xFFBA48, 0xF8C72F}, {-50000, 0xFF5C5C, 0xF85543}, {250000, 0, 0}};
    for (const char* skin : {"classic", "ksp1", "ksp2"}) {
        const bool classic = std::string(skin) == "classic";
        Screen s(2520, 1680, skin);
        const double u = s.canvas->u;
        for (const Case& k : cases) {
            std::optional<Rect> label;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                if (t == "PERIAPSIS" && r.y < 40 * u) label = r;
            };
            const double now = monotonic();
            s.display->draw(caution_snapshot(now, false, k.periapsis, 1, 1), now);
            const uint32_t fill = classic ? k.classic : k.game;
            CHECK(label.has_value() || (!fill && !classic));  // game skins letter a plain title in their cached art
            if (!label) continue;
            const int y = label->centery();
            const uint32_t gap = s.pixel(int(label->x - .3 * u), y);
            int marks = 0;
            for (int x = int(label->x - 2.4 * u); x < int(label->x - .4 * u); ++x) marks += s.pixel(x, y) == 0x1A1D1E;
            if (fill) {
                if (gap != fill) std::fprintf(stderr, "  %s pe %.0f: band %06X, want %06X\n", skin, k.periapsis, gap, fill);
                CHECK(gap == fill);
                CHECK(marks > int(.4 * u));
            } else {
                CHECK(marks == 0);
            }
        }
    }
}

TEST(classic_and_game_skins_show_the_top_caution_in_their_words_and_colours) {
    struct Case {
        bool stale;
        double periapsis, power, fuel, eccentricity;
        const char *classic, *game;
        uint32_t classic_color, game_color;
    };
    const Case cases[] = {
        {false, 250000, 1, 1, .1, "LIVE", nullptr, 0x60DE8C, 0},
        {false, -50000, .05, .18, 1.2, "PE SURF +3", "PE SURFACE +3", 0xFF5C5C, 0xF85543},
        {false, 40000, 1, 1, .1, "PE ATMO", "PE ATMO", 0xFFBA48, 0xF8C72F},
        {false, 250000, .05, 1, .1, "LOW PWR", "LOW POWER", 0xFFBA48, 0xF8C72F},
        {false, 250000, 1, 1, 1.2, "ESCAPE", "ESCAPE", 0xFFBA48, 0xF8C72F},
        {true, 250000, 1, 1, .1, "NO DATA 10s", "NO DATA 10s", 0xFFBA48, 0xF8C72F},
    };
    for (const char* skin : {"classic", "ksp1", "ksp2"}) {
        const bool classic = std::string(skin) == "classic";
        Screen s(2520, 1680, skin);
        const double u = s.canvas->u, w = s.canvas->w;
        std::map<std::string, Rect> texts;
        s.canvas->on_text = [&](const std::string& t, const Rect& r) {
            if (r.y < 7 * u) texts[t] = r;
        };
        for (const Case& k : cases) {
            if (!classic && !k.game) continue;
            const double now = monotonic();
            Snapshot snap = caution_snapshot(now, k.stale, k.periapsis, k.power, k.fuel);
            snap.eccentricity = k.eccentricity;
            texts.clear();
            s.display->draw(snap, now);
            const std::string want = classic ? k.classic : k.game;
            CHECK(texts.count(want) == 1);
            if (!texts.count(want)) {
                std::fprintf(stderr, "  %s: '%s' not drawn\n", skin, want.c_str());
                continue;
            }
            const Rect r = texts[want];
            const uint32_t got =
                classic ? s.pixel(int(r.x - 1.6 * u), r.centery())
                        : s.pixel(int(Rect::f(w * .86, 1.0 * u, w * .13 - 1.2 * u, 4.3 * u).x + .1 * u),
                                  Rect::f(w * .86, 1.0 * u, w * .13 - 1.2 * u, 4.3 * u).centery());
            const uint32_t expected = classic ? k.classic_color : k.game_color;
            if (got != expected)
                std::fprintf(stderr, "  %s '%s': colour %06X, want %06X\n", skin, want.c_str(), got, expected);
            CHECK(got == expected);
        }
    }
}

TEST(instrument_review_screenshots_on_request) {
    const char* dir = std::getenv("KSPHMI_SHOTS");
    if (!dir) return;
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
    Screen s(2520, 1680, skin);
    const std::string prefix = std::string(dir) + "/" + skin;
    Snapshot connecting;
    connecting.detail = "Waiting for the telemetry service";
    s.display->draw(connecting, 100.2);
    CHECK(save_png(s.surface, prefix + "_waiting.png"));
    connecting.link_lost = true;  // R-007: the same screen after a link dropped
    s.display->draw(connecting, 100.2);
    CHECK(save_png(s.surface, prefix + "_waiting_lost.png"));
    for (const auto& view : views()) {
        Snapshot facility;
        facility.state = State::NoVessel;
        facility.scene = view.key;
        s.display->draw(facility, 100.2);
        CHECK(save_png(s.surface, prefix + "_" + view.key + ".png"));
    }
    Snapshot no_vessel;
    no_vessel.state = State::NoVessel;
    s.display->draw(no_vessel, 100.2);
    CHECK(save_png(s.surface, prefix + "_no_vessel.png"));
    Snapshot warn = demo(1200);
    warn.periapsis = 40000, warn.received = monotonic() - 10;
    for (auto& r : warn.systems->resources)
        if (r.name == "ElectricCharge") r.amount = *r.capacity * .06;
        else if (r.name == "LiquidFuel") r.amount = *r.capacity * .18;
        else if (r.name == "Oxidizer") r.amount.reset();
    s.display->draw(warn, monotonic());
    CHECK(save_png(s.surface, prefix + "_cautions.png"));
    // On the launch pad, nose straight up (user photos 2026-11-16): the NavBall shows its zenith pole.
    Snapshot pad = demo(0);
    pad.nav->pitch = 90, pad.nav->heading = 270, pad.nav->roll = -90, pad.nav->rotation = attitude(90, 270, -90);
    s.display->navball().hold = pad.nav->rotation;
    s.display->draw(pad, monotonic());
    CHECK(save_png(s.surface, prefix + "_zenith.png"));
    s.display->navball().hold.reset();
    // A game-like maneuver node: kilometres per second, hours away, a long burn.
    Snapshot node = demo(1200);
    node.nav->node_dv = 1834.6, node.nav->node_remaining = 1834.6, node.nav->node_time = 3 * 3600 + 25 * 60 + 7;
    node.nav->burn_seconds = 312;
    s.display->draw(node, monotonic());
    CHECK(save_png(s.surface, prefix + "_node.png"));
    // Around the Sun (user, 2026-11-16): a 17 Gm orbit drew Kerbol as a 2-3 px dot; the disc keeps a visible size.
    Snapshot sun = demo(1200);
    if (sun.orbit_state) {
        OrbitState o = *sun.orbit_state;
        const double k = 1.686e10 / std::sqrt(dot(o.position, o.position)), mu = 1.1723328e18;
        const double v = std::sqrt(mu / o.mu / k);
        o.position = o.position * k, o.velocity = o.velocity * v, o.mu = mu;
        sun.orbit_state = o;
    }
    sun.body = "Kerbol", sun.body_radius = 261600000, sun.atmosphere_depth = 0, sun.maneuver_orbit.reset();
    s.display->draw(sun, monotonic());
    CHECK(save_png(s.surface, prefix + "_sun.png"));
    // Duna with Ike targeted (live game 2026-11-16): the closest approach markers, then the planned encounter.
    s.display->draw(duna_ike(false), monotonic());
    CHECK(save_png(s.surface, prefix + "_target.png"));
    s.display->draw(duna_ike(true), monotonic());
    CHECK(save_png(s.surface, prefix + "_encounter.png"));
    // Alan Kerman on EVA on Duna: the kerbal card, the jetpack's propellant, no craft controls.
    s.display->draw(demo_eva(4), monotonic());
    CHECK(save_png(s.surface, prefix + "_eva.png"));
    }
}

// ------------------------------------------------------------------------------------------- VAB ship report
namespace {
std::shared_ptr<const ShipReport> sample_ship(const std::string& variant = "") {
    // kerbalx / duna: the live stock Kerbal X with KSP's app on Kerbin sea level / Duna vacuum
    // checked / failing: the pre-launch checklist fixture (plugin 0.19.40.0+); failing turns every check and limit bad
    const std::string file = variant == "kerbalx"                              ? "ship_report_kerbal_x.txt"
                             : variant == "duna"                               ? "ship_report_kerbal_x_duna.txt"
                             : variant == "checked" || variant == "failing" ? "ship_report_checklist.txt"
                                                                               : "ship_report_v1.txt";
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/" + file);
    std::stringstream buf;
    buf << in.rdbuf();
    auto r = parse_ship_report(buf.str());
    if (!r) return nullptr;
    if (variant == "pending") r->delta_v_pending = true, r->stages.clear();
    if (variant == "empty") r->delta_v_pending = true, r->stages.clear(), r->parts = 0, r->crew = 0, r->seats = 0;
    if (variant == "many") {  // more stages than rows, a long name, a big ship: everything must still fit
        r->name = "An extremely long ship name that is never going to fit on any header at all, really";
        for (int i = 3; i < 14; ++i) r->stages.push_back({i, 12345, 23456, 12.34, 9999, {{"engines", 12}, {"decouplers", 4}, {"chutes", 8}}, std::numeric_limits<double>::quiet_NaN(), {}});
        r->mass = 12345.67, r->cost = 98765432, r->funds = 1234;
    }
    if (variant == "heavy") r->stages.front().twr = .74;  // cannot leave the pad
    if (variant == "failing") {  // every check fails with KSP's longest reasons, every limit is passed
        for (ShipCheck& check : r->checks) check.level = CheckLevel::Bad, check.reason = "decoupler_facing_the_wrong_way";
        for (ShipLimit& limit : r->limits) limit.limit = limit.used / 2;
        r->stages.front().twr = .74;
    }
    return std::make_shared<const ShipReport>(std::move(*r));
}

Snapshot vab(std::shared_ptr<const ShipReport> ship) {
    Snapshot s;
    s.state = State::NoVessel;
    s.scene = "vab";
    s.ship = std::move(ship);
    return s;
}
}  // namespace

TEST(vab_report_renders_inside_its_panels_in_both_skins) {
    for (const char* skin : {"classic", "apollo", "steampunk"})
        for (const auto& size : SIZES) {
            const int w = size.first, h = size.second;
            Screen s(w, h, skin, repo_config());
            std::vector<std::pair<std::string, Rect>> panels;
            s.display->on_vab_panel = [&](const std::string& name, const Rect& r) { panels.emplace_back(name, r); };
            std::vector<std::pair<std::string, Rect>> texts;
            s.canvas->on_text = [&](const std::string& label, const Rect& r) { texts.emplace_back(label, r); };
            for (const char* variant : {"", "pending", "many", "heavy", "kerbalx", "duna", "empty", "checked", "failing"}) {
                panels.clear(), texts.clear();
                s.display->draw(vab(sample_ship(variant)), monotonic());
                CHECK(!panels.empty());
                for (const auto& [label, r] : texts)
                    if (!Rect(0, 0, w, h).contains(r))
                        check::fail(__FILE__, __LINE__, std::string(skin) + " " + variant + ": text off screen: " + label);
                for (size_t i = 0; i < panels.size(); ++i) {
                    if (!Rect(0, 0, w, h).contains(panels[i].second))
                        check::fail(__FILE__, __LINE__, std::string(skin) + ": panel off screen: " + panels[i].first);
                    for (size_t j = i + 1; j < panels.size(); ++j)
                        if (panels[i].second.collides(panels[j].second))
                            check::fail(__FILE__, __LINE__, std::string(skin) + ": panels overlap: " + panels[i].first +
                                                                " / " + panels[j].first);
                }
                // text that starts in a panel stays in it (the table's events column must shrink to fit)
                for (const auto& [label, r] : texts)
                    for (const auto& [name, p] : panels)
                        if (p.contains(Rect(r.x, r.y, 1, 1)) && !p.inflate(1, 1).contains(r))
                            check::fail(__FILE__, __LINE__, std::string(skin) + " " + variant + " " + std::to_string(w) +
                                                                ": text '" + label + "' leaves " + name);
            }
        }
}

TEST(vab_without_a_report_keeps_the_static_cards) {
    for (const char* skin : {"classic", "apollo", "steampunk"}) {
        Screen s(1260, 840, skin, repo_config());
        std::vector<std::string> texts;
        s.canvas->on_text = [&](const std::string& label, const Rect&) { texts.push_back(label); };
        int panels = 0;
        s.display->on_vab_panel = [&](const std::string&, const Rect&) { ++panels; };
        s.display->draw(vab(nullptr), monotonic());
        CHECK_EQ(panels, 0);
        bool card = false;
        for (const auto& t : texts) card = card || t.find("Propulsion") != std::string::npos || t == "P";
        CHECK(card || std::string(skin) != "classic");  // apollo paints its cards into the cached art (no on_text)
        // a report for another facility does not take over its screen
        Snapshot sph = vab(sample_ship());
        sph.scene = "sph";
        s.display->draw(sph, monotonic());
        CHECK_EQ(panels, 0);
    }
}

TEST(apollo_vab_header_shows_link_twr_and_check_lamps) {
    Screen s(1920, 1080, "apollo", repo_config());
    s.display->draw(vab(sample_ship()), monotonic());  // creates the skin
    std::map<std::string, const Color*> seen;
    std::map<std::string, Color> colors;
    s.display->apollo()->on_lamp = [&](const std::string& legend, const Color* lit) {
        seen[legend] = lit;
        if (lit) colors[legend] = *lit;
    };
    s.display->draw(vab(sample_ship("heavy")), monotonic());
    std::set<std::string> legends;
    for (const auto& kv : seen) legends.insert(kv.first);
    CHECK(legends == (std::set<std::string>{"UPLINK", "NO DATA", "NO LINK", "LAUNCH TWR", "UPPER TWR", "NO CONTROL",
                                            "NO POWER", "NO CHUTE", "STAGING", "LIMITS"}));
    for (const char* check : {"NO CONTROL", "NO POWER", "NO CHUTE", "STAGING", "LIMITS"})
        CHECK(seen[check] == nullptr);  // an older plugin: no checks, the check lamps stay dark
    CHECK(seen["UPLINK"] != nullptr);
    CHECK(seen["LAUNCH TWR"] != nullptr && colors["LAUNCH TWR"] == Color({246, 66, 48}));  // 0.74 < 1.0: red
    CHECK(seen["UPPER TWR"] != nullptr && colors["UPPER TWR"] == Color({255, 178, 42}));   // 0.62 < 0.8: amber
    seen.clear();
    s.display->draw(vab(sample_ship("pending")), monotonic());
    CHECK(seen.count("LAUNCH TWR") && seen["LAUNCH TWR"] == nullptr && seen["UPPER TWR"] == nullptr);
    // phase 2: the checklist fixture lights STAGING red (decoupler facing) and NO POWER amber (no generator)
    seen.clear(), colors.clear();
    s.display->draw(vab(sample_ship("checked")), monotonic());
    CHECK(seen["STAGING"] != nullptr && colors["STAGING"] == Color({246, 66, 48}));
    CHECK(seen["NO POWER"] != nullptr && colors["NO POWER"] == Color({255, 178, 42}));
    CHECK(seen.count("NO CHUTE") && seen["NO CHUTE"] == nullptr && seen["NO CONTROL"] == nullptr &&
          seen["LIMITS"] == nullptr);
    // flight keeps its annunciators
    seen.clear();
    s.display->draw(demo(), monotonic());
    CHECK(seen.count("SAS") && seen.count("PE ATMO") && seen.count("ESCAPE") && !seen.count("LAUNCH TWR"));
}

TEST(vab_report_software_render_time) {
    for (const char* skin : {"classic", "apollo", "steampunk"}) {
        Screen s(2520, 1680, skin, repo_config());
        Snapshot snap = vab(sample_ship());
        s.display->draw(snap, monotonic());  // apollo: builds the panel art
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 5; ++i) s.display->draw(snap, monotonic());
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 5;
        std::printf("     %s VAB report frame at 2520x1680: %.1f ms\n", skin, ms);
        CHECK(ms < 1000);
    }
}

// KSPHMI_SHOTS=DIR saves the VAB report screens (sample data, not the game) in both skins.
TEST(vab_review_screenshots_on_request) {
    const char* dir = std::getenv("KSPHMI_SHOTS");
    if (!dir) return;
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        Screen s(2520, 1680, skin, repo_config());
        for (const char* variant : {"", "pending", "many", "heavy", "kerbalx", "duna", "empty"}) {
            s.display->draw(vab(sample_ship(variant)), monotonic());
            std::string name = std::string(dir) + "/" + skin + "_vab" + (*variant ? std::string("_") + variant : "") + ".png";
            CHECK(save_png(s.surface, name));
        }
    }
}

namespace {
/// The VAB report of the Kerbal X right after an edit (docs/hmi.rst "Change readout"): a bigger upper tank, +212 m/s
/// mission delta-v, 1.2 t and three parts more, the launch stage's TWR from 1.95 to 1.88.
Snapshot vab_after_an_edit(double now) {
    auto after = sample_ship("kerbalx");
    auto before = std::make_shared<ShipReport>(*after);
    before->stages.at(5).delta_v_vac -= 212, before->stages.at(0).twr = 1.95;
    before->mass = *after->mass - 1.2, before->parts = *after->parts - 3;
    Snapshot s = vab(after);
    s.received = now, s.ut = 1234567;  // the game clock in the header (slot C)
    s.ship_change = std::make_shared<const ShipChange>(ShipChange{before, after, now});
    return s;
}
}  // namespace

TEST(editor_modes_keep_real_skin_geometry_and_cache_stable) {
    const char* shots = std::getenv("KSPHMI_SHOTS");
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : SIZES) {
            Screen screen(size.first, size.second, skin, repo_config());
            std::ifstream file(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/editor_report_v1.txt");
            std::stringstream text;
            text << file.rdbuf();
            auto parsed = parse_ship_report(text.str());
            CHECK(parsed.has_value());
            std::vector<std::pair<std::string, Rect>> labels;
            screen.canvas->on_text = [&](const std::string& s, const Rect& box) { labels.emplace_back(s, box); };
            for (const char* mode : {"construction", "actions", "crew", "cargo"}) {
                auto data = *parsed;
                data.editor_mode = mode;
                Snapshot snap = vab(std::make_shared<const ShipReport>(data));
                snap.received = 0;
                labels.clear();
                screen.display->draw(snap, 0);
                for (const auto& entry : labels)
                    if (!Rect(0, 0, size.first, size.second).contains(entry.second))
                        check::fail(__FILE__, __LINE__, std::string(skin) + " " + mode + ": off-screen " + entry.first);
                if (shots && size.first == 2520) CHECK(save_png(screen.surface, std::string(shots) + "/" + skin + "_editor_" + mode + ".png"));
                // Live group labels and manifests must not invalidate Apollo's static art.
                data.selected_group = "custom2";
                data.manifest[0].name = "A different kerbal";
                snap.ship = std::make_shared<const ShipReport>(data);
                auto apollo = screen.display->apollo();
                int before = apollo ? apollo->builds : 0;
                screen.display->draw(snap, 0);
                CHECK(!apollo || apollo->builds == before);
            }
        }
}

namespace {
const char* const SPLASH_STAGES[] = {"system", "network", "offline", "hmi", "ready", "failed"};
SplashAnim splash_anim(const BootView& v, double pulse = 1.0) { return {v.progress, v.done ? 0.9 : 0.0, pulse}; }
}  // namespace

TEST(boot_splash_fills_the_screen_and_fits_at_every_size) {
    for (const auto& size : SIZES)
        for (const char* stage : SPLASH_STAGES) {
            const int w = size.first, h = size.second;
            Screen s(w, h);
            s.fill(FILL);
            std::vector<std::pair<std::string, Rect>> texts;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) { texts.emplace_back(t, r); };
            const BootView view = boot_view(boot_demo_inputs(stage, w, h));
            draw_splash(*s.canvas, view, splash_anim(view));
            const uint32_t bg = (theme::BG.r << 16) | (theme::BG.g << 8) | theme::BG.b;
            // Every corner is the HMI background: no console black or stale pixels survive the splash.
            CHECK_EQ(s.pixel(0, 0), bg);
            CHECK_EQ(s.pixel(w - 1, h - 1), bg);
            std::map<std::string, int> seen;
            for (auto& [t, r] : texts) ++seen[t];
            for (const char* t : {"KSPKontroller", "SINCE POWER-ON", "BOOT SEQUENCE", "KERNEL", "DISPLAY", "SYSTEM",
                                  "NETWORK", "HMI", "Arduino panel works without this display"})
                CHECK(seen.count(t));
            CHECK(seen.count(view.clock));
            CHECK(seen.count(view.message));
            CHECK(seen.count(view.footer));
            for (const auto& row : view.rows) CHECK(seen.count(row.detail));
            CHECK(seen.count(view.failed ? std::string("HMI FAILED")
                                         : std::to_string(static_cast<int>(std::lround(view.progress * 100))) + "%"));
            // Everything on the screen, nothing on top of anything else.
            Rect screen(0, 0, w, h);
            for (size_t i = 0; i < texts.size(); ++i) {
                if (!screen.contains(texts[i].second)) std::fprintf(stderr, "outside: %s\n", texts[i].first.c_str());
                CHECK(screen.contains(texts[i].second));
                for (size_t j = i + 1; j < texts.size(); ++j) {
                    bool hit = texts[i].second.collides(texts[j].second);
                    if (hit)
                        std::fprintf(stderr, "%dx%d %s: '%s' overlaps '%s'\n", w, h, stage, texts[i].first.c_str(),
                                     texts[j].first.c_str());
                    CHECK(!hit);
                }
            }
        }
}

TEST(boot_splash_partial_frames_match_a_full_redraw) {
    // SplashPainter restores only the animated regions from its static copy: the result must be the same picture.
    for (const auto& size : {std::pair<int, int>{1260, 840}, {1920, 1080}, {2520, 1680}}) {
        const int w = size.first, h = size.second;
        SDL_Surface* target = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
        {
            SplashPainter painter(target);
            const char* order[] = {"system", "failed", "network", "ready", "offline", "hmi"};
            for (size_t i = 0; i + 1 < std::size(order); ++i) {
                const BootView a = boot_view(boot_demo_inputs(order[i], w, h));
                const BootView b = boot_view(boot_demo_inputs(order[i + 1], w, h));
                painter.draw(a, splash_anim(a, 0.2));
                painter.draw(b, splash_anim(b, 0.7));
                Screen ref(w, h);
                draw_splash(*ref.canvas, b, splash_anim(b, 0.7));
                int differ = 0;
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                        differ += (static_cast<const uint32_t*>(target->pixels)[y * (target->pitch / 4) + x] &
                                   0xFFFFFF) != ref.pixel(x, y);
                if (differ) std::fprintf(stderr, "%dx%d %s -> %s: %d pixels differ\n", w, h, order[i], order[i + 1],
                                         differ);
                CHECK_EQ(differ, 0);
            }
        }
        SDL_FreeSurface(target);
    }
}

TEST(boot_splash_screenshots) {
    const char* dir = std::getenv("KSPHMI_SHOTS");
    if (!dir) return;
    for (const char* stage : SPLASH_STAGES) {
        Screen s(2520, 1680);
        const BootView view = boot_view(boot_demo_inputs(stage, 2520, 1680));
        draw_splash(*s.canvas, view, splash_anim(view));
        CHECK(save_png(s.surface, std::string(dir) + "/splash_" + stage + ".png"));
    }
}

// ------------------------------------------------------------------------------------- layer cache
namespace {
std::vector<uint32_t> pixels(const Screen& s) {
    std::vector<uint32_t> out;
    for (int y = 0; y < s.canvas->h; ++y)
        for (int x = 0; x < s.canvas->w; ++x) out.push_back(s.pixel(x, y));
    return out;
}
int differing(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
    int n = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) n += a[i] != b[i];
    return n + static_cast<int>(a.size() > b.size() ? a.size() - b.size() : b.size() - a.size());
}
}  // namespace

namespace {
/// A look cache holding a synthetic Kerbin (generated stripes and a flat normal map, never game art) as the telemetry
/// thread writes it (`<name>-<hash>.png`), set as $KSPHMI_LOOK_CACHE while it lives; the empty test cache after.
struct FakeLookCache {
    std::string dir, previous;
    FakeLookCache() {
        previous = std::getenv("KSPHMI_LOOK_CACHE") ? std::getenv("KSPHMI_LOOK_CACHE") : "";
        dir = check::make_temp_dir("ksphmi-fake-looks");
        write("Kerbin", [](int x, int y) {  // magenta seas and orange land in a checker: colours no skin uses
            return ((x / 32 + y / 32) % 2) ? 0xffe6781eu : 0xffd228d2u;
        });
        write("Kerbin#normal", [](int, int) { return 0xff8080ffu; });  // straight up everywhere
        check::set_env("KSPHMI_LOOK_CACHE", dir);
    }
    ~FakeLookCache() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        check::set_env("KSPHMI_LOOK_CACHE", previous);
    }
    template <class F>
    void write(const std::string& name, F texel) {
        SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, 256, 128, 32, SDL_PIXELFORMAT_ARGB8888);
        for (int y = 0; y < 128; ++y)
            for (int x = 0; x < 256; ++x)
                reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(surface->pixels) + y * surface->pitch)[x] = texel(x, y);
        const std::string tmp = dir + "/tmp.png";
        CHECK(save_png(surface, tmp));
        SDL_FreeSurface(surface);
        std::ifstream in(tmp, std::ios::binary);
        const std::vector<uint8_t> png((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        in.close();
        std::filesystem::rename(tmp, body_detail_file(dir, name, fnv1a_hex(png)));
    }
};
}  // namespace

TEST(waiting_and_no_vessel_use_the_same_planet_material_as_their_flight_theme) {
    if (!png_supported()) return;  // no PNG decoder: no game look, no planet
    FakeLookCache looks;
    for (const char* skin : {"apollo", "steampunk"}) {
        Screen screen(1260, 840, skin);
        for (const auto state : {State::Connecting, State::NoVessel}) {
            Snapshot snap; snap.state = state;
            screen.display->draw(snap, 100.2);
            const double u = screen.canvas->u, cx = screen.surface->w / 2.0, cy = 34*u;
            std::set<uint32_t> colors;
            int blue = 0, nongreen = 0;
            for (int y=int(cy-3*u); y<int(cy+3*u); ++y)
                for (int x=int(cx-3*u); x<int(cx+3*u); ++x) {
                    const auto pixel = screen.pixel(x,y);
                    const int r=(pixel>>16)&255, g=(pixel>>8)&255, b=pixel&255;
                    colors.insert(pixel);
                    blue += r > 90 && b > 90 && g + 50 < std::min(r, b);  // the synthetic look's magenta seas
                    nongreen += std::max({r,g,b}) >= 32 && (g < r*1.5 || g < b*1.3);
                }
            CHECK(colors.size() > 100); // the game's look (here synthetic) as a lit sphere, not a flat disc
            if (std::string(skin) == "apollo") CHECK_EQ(nongreen, 0);
            else CHECK(blue > 100);
            CHECK(!screen.display->orbit_crt && !screen.display->orbit_body);
        }
    }
}

// R-007 (owner, 2026-12-05): before the first link every skin says SEARCHING in amber; LINK LOST in red only after
// a link dropped. Classic: header word and dot (WARN #FFBA48 / BAD #FF5C5C); KSP1/KSP2: status button (#F8C72F /
// #F85543); Apollo: the NO LINK lamp lights amber, red only for LINK LOST.
TEST(link_status_reads_searching_amber_then_link_lost_red_in_every_skin) {
    for (const char* skin : {"classic", "ksp1", "ksp2", "apollo"}) {
        const std::string name = skin;
        Screen s(2520, 1680, skin);
        const double u = s.canvas->u, w = s.canvas->w;
        std::map<std::string, Rect> texts;
        s.canvas->on_text = [&](const std::string& t, const Rect& r) {
            if (r.y < 7 * u) texts[t] = r;
        };
        std::map<std::string, Color> lamps;
        for (const bool lost : {false, true}) {
            Snapshot snap;
            snap.link_lost = lost;
            texts.clear(), lamps.clear();
            s.display->draw(snap, 100.2);
            if (name == "apollo") {
                s.display->apollo()->on_lamp = [&](const std::string& legend, const Color* lit) {
                    if (lit) lamps[legend] = *lit;
                };
                s.display->draw(snap, 100.2);
                s.display->apollo()->on_lamp = nullptr;
                CHECK(lamps.count("NO LINK") == 1);
                CHECK(lamps["NO LINK"] == (lost ? Color{246, 66, 48} : Color{255, 178, 42}));
                CHECK(lamps.count("UPLINK") == 0);
                continue;
            }
            const std::string want = lost ? "LINK LOST" : "SEARCHING";
            CHECK(texts.count(want) == 1);
            if (!texts.count(want)) {
                std::fprintf(stderr, "  %s: '%s' not drawn\n", skin, want.c_str());
                continue;
            }
            const Rect r = texts[want];
            const Rect button = Rect::f(w * .86, 1.0 * u, w * .13 - 1.2 * u, 4.3 * u);
            const uint32_t got = name == "classic" ? s.pixel(int(r.x - 1.6 * u), r.centery())
                                                   : s.pixel(int(button.x + .1 * u), button.centery());
            const uint32_t expected =
                name == "classic" ? (lost ? 0xFF5C5C : 0xFFBA48) : (lost ? 0xF85543 : 0xF8C72F);
            if (got != expected) std::fprintf(stderr, "  %s '%s': colour %06X\n", skin, want.c_str(), got);
            CHECK(got == expected);
        }
    }
}

TEST(steampunk_alert_legends_replace_caution_and_facility_cards_use_dark_materials) {
    Screen screen(1260, 840, "steampunk");
    const double u = screen.canvas->u;
    std::string legend;
    screen.canvas->on_text = [&](const std::string& text, const Rect& box) {
        if (box.x >= screen.surface->w*.9 && box.bottom() < 7*u) legend += text;
    };
    Snapshot connecting;
    screen.display->draw(connecting, 100.2);
    CHECK_EQ(legend, "SEARCHING"); // CAUTION must not remain beneath the changing warning (R-007 wording)
    connecting.link_lost = true;
    legend.clear();
    screen.display->draw(connecting, 100.2);
    CHECK_EQ(legend, "LINKLOST");
    for (const auto& view : views()) {
        Snapshot facility; facility.state=State::NoVessel; facility.scene=view.key; facility.received=100.2;
        legend.clear();
        screen.display->draw(facility, 100.2);
        CHECK_EQ(legend, "CAUTION");
        const auto panel=screen.pixel(int(25*u),int(39.5*u));
        CHECK(((panel>>16)&255)+((panel>>8)&255)+(panel&255) < 100);
    }
}

TEST(steampunk_destination_jewels_preserve_reachability_colours) {
    Screen screen(1260, 840, "steampunk", repo_config());
    auto snap=vab(sample_ship("heavy"));
    screen.display->draw(snap, 100.2);
    const double u=screen.canvas->u;
    int green=0, red=0;
    for (int y=int(13*u); y<int(42*u); ++y)
        for (int x=int(screen.surface->w*.52); x<screen.surface->w; ++x) {
            const auto pixel=screen.pixel(x,y);
            const int r=(pixel>>16)&255,g=(pixel>>8)&255,b=pixel&255;
            green += g>r*1.5 && g>b*1.5 && g>80;
            red += r>g*1.5 && r>b*1.5 && r>80;
        }
    CHECK(green>20); CHECK(red>20);
}

// R-005 (owner, 2026-12-05): a destination out of reach shows its shortfall ("-20"), never cut; Classic draws it
// as its own red text, KSP1/KSP2 at the end of the button legend, whole and inside the button. The cue follows
// reach_mark(), which never reads "-0".
TEST(vab_destinations_carry_the_shortfall_or_a_check_in_every_skin) {
    CHECK(reach_mark(5070, 5090, false).shortfall == "-20");
    CHECK(reach_mark(5089.8, 5090, false).shortfall == "-1");
    CHECK(reach_mark(5090, 5090, false).reach && reach_mark(5090, 5090, false).shortfall.empty());
    CHECK(!reach_mark(5070, 5090, true).known);
    const Config cfg = repo_config();
    for (const char* skin : {"classic", "ksp1", "ksp2", "apollo", "steampunk", "terminal", "bit8", "bit16"})
        for (const auto& [width, height] : {std::pair<int, int>{2520, 1680}, {1024, 600}}) {
            Screen s(width, height, skin, cfg);
            std::vector<std::pair<std::string, Rect>> texts;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) { texts.emplace_back(t, r); };
            const Snapshot snap = vab(sample_ship("heavy"));
            s.display->draw(snap, 100.2);  // builds the art
            texts.clear();
            s.display->draw(snap, 100.2);
            const double mission = mission_delta_v(*snap.ship, cfg.vab.atmosphere_dv).total;
            int out = 0;
            for (const auto& d : cfg.vab.destinations) out += mission < d.delta_v;
            CHECK(out > 0 && out < int(cfg.vab.destinations.size()));  // the fixture has both kinds
            const std::string name = skin;
            if (name == "apollo" || name == "steampunk") continue;  // glyph-by-glyph labels: see the renders
            int shown = 0;
            for (const auto& d : cfg.vab.destinations) {
                if (mission >= d.delta_v) continue;
                const std::string mark = reach_mark(mission, d.delta_v, false).shortfall;
                for (const auto& [t, r] : texts) {
                    // bit8: two rows a key, the shortfall its own text at the right of the second row
                    const bool hit = name == "classic" || name == "bit8" || name == "bit16" ? t == mark
                                                       : t.size() > mark.size() + 2 &&
                                                             t.compare(t.size() - mark.size() - 2, std::string::npos,
                                                                       "  " + mark) == 0 &&
                                                             t.find(destination_label(d.key)) == 0;
                    if (!hit) continue;
                    ++shown;
                    CHECK(r.x >= 0 && r.right() <= s.canvas->w);
                    break;
                }
            }
            if (shown < out) std::fprintf(stderr, "  %s %dx%d: %d of %d shortfalls\n", skin, width, height, shown, out);
            CHECK(shown >= out);
            for (const auto& [t, r] : texts) CHECK(t.find("...") == std::string::npos || t.find("  -") == std::string::npos);
        }
}

TEST(game_themes_cache_art_and_keep_native_resource_names_and_absence_semantics) {
    for(const char* skin:{"ksp1","ksp2"}) {
        Screen screen(1260,840,skin);
        auto snap=demo(600);snap.received=0;
        std::vector<std::string> text,gauges;
        screen.canvas->on_text=[&](const std::string& value,const Rect&){text.push_back(value);};
        screen.display->on_gauge=[&](const std::string& name,const Rect&){gauges.push_back(name);};
        screen.display->draw(snap,0);
        auto* renderer=screen.display->game_skin();CHECK(renderer);const int before=renderer->builds;
        snap.altitude+=10;snap.vessel="A different name";screen.display->draw(snap,0);
        CHECK_EQ(renderer->builds,before);
        snap.systems->native_resources=true;
        snap.systems->resources={{"Methalox",10.0,20.0},{"Hydrogen",0.0,100.0},{"ElectricCharge",{},100.0}};
        text.clear();gauges.clear();screen.display->draw(snap,0);
        CHECK_EQ(renderer->builds,before+1);
        CHECK(std::find(gauges.begin(),gauges.end(),"Methalox")!=gauges.end());
        CHECK(std::find(gauges.begin(),gauges.end(),"Hydrogen")!=gauges.end());
        CHECK(std::find(text.begin(),text.end(),"UNKNOWN")!=text.end());
        CHECK(std::find(gauges.begin(),gauges.end(),"LiquidFuel")==gauges.end());
        auto has=[&](const char* v){return std::find(text.begin(),text.end(),v)!=text.end();};
        // STAGING: the burning stage's delta-v and burn time, the others as rows (S-032: TWR, ISP, thrust and mass
        // are in VESSEL DATA now).
        CHECK(has("STAGE 2  ACTIVE")&&has("1430 m/s")&&!has("285 s")&&!has("215 kN")&&!has("18.4 > 11.2 t"));
        CHECK(has("PENDING")&&has("820"));
        // An active stage without engines (a decoupler): the next stage with delta-v is the detail, the active one a row.
        snap.systems->stages[0].delta_v=0;text.clear();screen.display->draw(snap,0);
        CHECK(has("STAGE 1  NEXT BURN")&&has("ACTIVE"));
        CHECK(has("LOW FUEL"));
        // KSP 2 Redux sends no stage data: no staging panel at all, NEXT EVENTS takes its place (new art).
        snap.game="ksp2";snap.systems->stages.clear();text.clear();screen.display->draw(snap,0);
        CHECK_EQ(renderer->builds,before+2);
        CHECK(!has("STAGE 1  NEXT BURN")&&!has("STAGE 2  ACTIVE"));
        CHECK(!has("NO LATER STAGES")&&!has("ACTIVE")&&!has("PENDING"));
        CHECK(has("LOW FUEL"));
        snap.ut=std::numeric_limits<double>::quiet_NaN();text.clear();screen.display->draw(snap,0);
        // NEXT EVENTS: apsides need no UT; with nothing ahead the panel says so.
        CHECK(std::any_of(text.begin(),text.end(),[](const std::string& v){return v.rfind("T-",0)==0;}));
        CHECK(!has("WARP 50x"));snap.warp_rate=50;text.clear();screen.display->draw(snap,0);CHECK(has("WARP 50x"));
        snap.time_to_apoapsis=snap.time_to_periapsis=-1;snap.nav.reset();snap.encounters.clear();snap.approach.reset();
        snap.periapsis=std::max(snap.periapsis,snap.atmosphere_depth+1);
        text.clear();screen.display->draw(snap,0);
        CHECK(std::find(text.begin(),text.end(),"NO UPCOMING EVENTS")!=text.end());
        text.clear();snap.state=State::Connecting;screen.display->draw(snap,0);
        CHECK(std::find(text.begin(),text.end(),"WAITING FOR GAME")!=text.end());
        CHECK(std::find(text.begin(),text.end(),"SAS")==text.end());
        CHECK(std::find(text.begin(),text.end(),"THROTTLE")==text.end());
        CHECK(!screen.display->orbit_crt&&!screen.display->orbit_body&&screen.display->panel_titles);
    }
}

TEST(game_themes_restore_typefaces_and_keep_every_scene_inside_the_screen) {
    for(const char* skin:{"ksp1","ksp2"})for(const auto& size:SIZES) {
        Screen screen(size.first,size.second,skin,repo_config());
        const auto original=screen.canvas->font_path();
        screen.canvas->on_text=[&](const std::string& label,const Rect& r){
            if(!Rect(0,0,size.first,size.second).contains(r))check::fail(__FILE__,__LINE__,std::string(skin)+" off-screen "+label);
        };
        auto snap=demo(600);screen.display->draw(snap,0);
        CHECK_EQ(screen.canvas->font_path(),original);
        snap.vessel=std::string(180,'W')+" "+"\xc3\xa1";screen.display->draw(snap,0);
        Snapshot waiting;screen.display->draw(waiting,0);
        waiting.state=State::NoVessel;screen.display->draw(waiting,0);
        for(const auto& scene:views()){waiting.scene=scene.key;screen.display->draw(waiting,0);}
        snap.vessel="Demo Orbiter";
        screen.display->choose_skin("classic");screen.display->draw(snap,0);
        CHECK_EQ(screen.canvas->font_path(),original);
    }
}

TEST(steampunk_dials_calibrate_signed_values_and_never_invent_missing_measurements) {
    SteamDial d{50,0,100,1,"u"};
    CHECK_EQ(*steam_dial_fraction(d),.5);
    d.minimum=-100; d.value=-50;
    CHECK_EQ(*steam_dial_fraction(d),.25);
    d.value=1e300; CHECK_EQ(*steam_dial_fraction(d),1.0); CHECK_EQ(d.value,1e300);
    d.value=-1e300; CHECK_EQ(*steam_dial_fraction(d),0.0);
    d.value=std::numeric_limits<double>::quiet_NaN(); CHECK(!steam_dial_fraction(d));
    d.value=std::numeric_limits<double>::infinity(); CHECK(!steam_dial_fraction(d));
    d.value=0;d.minimum=d.maximum;CHECK(!steam_dial_fraction(d));
    auto snap=demo();snap.eccentricity=1.4;
    const auto escape=steam_dials(snap);
    CHECK(!steam_dial_fraction(escape[2]));  // no fictional apoapsis on an escape trajectory
    CHECK(!steam_dial_fraction(escape[8]));  // no fictional orbital period either
    for(const auto& size:SIZES) {
        Screen screen(size.first,size.second,"steampunk");
        const double u=screen.canvas->u,width=(size.first*.44-2.5*u-4*.8*u)/5;
        const Rect tile=Rect::f(2.5*u,8*u,width,17.5*u);
        const auto geometry=steam_dial_geometry(*screen.canvas,tile);
        CHECK(tile.contains(Rect::f(geometry.cx-geometry.r,geometry.cy-geometry.r,2*geometry.r,2*geometry.r)));
        CHECK(tile.contains(geometry.reading));
    }
}

TEST(steampunk_needles_move_with_telemetry_inside_their_calibrated_faces) {
    Screen screen(1920,1080,"steampunk");
    auto snap=demo();snap.altitude=0;
    screen.display->draw(snap,0);
    const auto baseline=pixels(screen);
    snap.altitude=500000;
    screen.display->draw(snap,0);
    const double u=screen.canvas->u,width=(1920*.44-2.5*u-4*.8*u)/5;
    const auto g=steam_dial_geometry(*screen.canvas,Rect::f(2.5*u,8*u,width,17.5*u));
    int changed=0;
    for(int y=int(g.cy-g.r*.7);y<int(g.cy+g.r*.7);++y)
        for(int x=int(g.cx-g.r*.7);x<int(g.cx+g.r*.7);++x)
            changed+=baseline[y*1920+x]!=screen.pixel(x,y);
    CHECK(changed>30);  // the face/scale are artwork, but the needle must actually move
}

TEST(steampunk_typefaces_do_not_leak_into_other_skins) {
    for (const char* original : {"classic", "apollo"}) {
        Screen s(1260, 840, original);
        Snapshot snap = demo(600);
        s.display->navball().hold = attitude(0, 0, 0);
        s.display->draw(snap, 0);
        const auto expected = pixels(s);
        snap.skin = "steampunk";
        s.display->draw(snap, 0);
        CHECK(differing(pixels(s), expected) > 1000);
        snap.skin = original;
        s.display->draw(snap, 0);
        CHECK_EQ(differing(pixels(s), expected), 0);
    }
}

TEST(apollo_and_steampunk_list_next_events_instead_of_the_flight_history) {
    // R-017 (owner, 2026-12-05): the lower-left panel lists flight_events() like the KSP skins, from the first frame.
    for (const char* skin : {"steampunk", "apollo"})
        for (const auto& size : SIZES) {
            Screen s(size.first, size.second, skin);
            const Snapshot snap = demo(600);
            const std::vector<FlightEvent> list = flight_events(snap);
            CHECK(!list.empty());
            std::set<std::string> seen;
            std::string joined;
            s.canvas->on_text = [&](const std::string& text, const Rect& r) {
                seen.insert(text);
                joined += text;
                if (!Rect(0, 0, size.first, size.second).contains(r)) check::fail(__FILE__, __LINE__, std::string(skin) + ": off screen: " + text);
            };
            s.display->draw(snap, 0);
            CHECK(!seen.count("COLLECTING FLIGHT DATA"));
            if (std::string(skin) == "apollo")
                CHECK(seen.count(list[0].planned ? list[0].label + " (PLAN)" : list[0].label));
            else  // Cinzel names are lettered one character at a time; the Crimson Pro time is one text
                CHECK(seen.count("T-" + fmt::mmss(list[0].seconds)));  // the owner's m:ss rule (2026-12-05)
        }
}

TEST(body_material_catalog_is_distinct_cached_by_body_and_monochrome_only_for_crt) {
    Screen screen(512,512);
    OrbitArt art;
    CHECK_EQ(OrbitArt::stock_bodies().size(),17u);
    CHECK_EQ(OrbitArt::material_key("Kerbol"),"sun");
    CHECK_EQ(OrbitArt::material_key("The Mun"),"mun");
    CHECK_EQ(OrbitArt::material_key("Custom World"),"custom_world");
    CHECK(OrbitArt::material_key("../../kerbin").empty());
    auto draw=[&](const std::string& body,bool crt) {
        screen.canvas->clear({0,0,0});
        art.body(*screen.canvas,body,256,256,210,crt);
        screen.canvas->flush(); SDL_RenderFlush(screen.renderer);
        return pixels(screen);
    };
    for(bool crt:{false,true}) {
        std::set<uint64_t> identities;
        for(const auto& name:OrbitArt::stock_bodies()) {
            const auto image=draw(name,crt);
            uint64_t fingerprint=1469598103934665603ull;
            std::set<uint32_t> detail;
            for(int y=120;y<390;y+=3)for(int x=120;x<390;x+=3) {
                const auto pixel=image[y*512+x];
                fingerprint=(fingerprint^pixel)*1099511628211ull;
                detail.insert(pixel);
                if(crt) {
                    const int r=(pixel>>16)&255,g=(pixel>>8)&255,b=pixel&255;
                    CHECK(g>=r);CHECK(g>=b);
                }
            }
            CHECK(detail.size()>50); CHECK(identities.insert(fingerprint).second);
        }
        const auto first=draw("Kerbin",crt);
        CHECK(first!=draw("Duna",crt));
        CHECK(first==draw("Kerbin",crt)); // return after an SOI change cannot retain the previous texture
        CHECK(draw("Sun",crt)==draw("Kerbol",crt));
        CHECK(draw("Unknown Mod World",crt)!=first);
    }
}

TEST(all_themes_change_orbit_material_when_telemetry_changes_body) {
    const char* shots=std::getenv("KSPHMI_BODY_SHOTS");
    for(const char* skin:{"classic","apollo","steampunk"}) {
        Screen screen(1920,1080,skin);
        auto snap=demo(600); snap.received=0;
        screen.display->navball().hold=attitude(0,0,0);
        const auto layout=flight_layout(*screen.canvas,(std::string(skin)=="apollo"||std::string(skin)=="ksp1"||std::string(skin)=="ksp2"));
        auto draw=[&](const char* body) {
            snap.body=body;
            // Keep orbital geometry fixed to isolate the material, but do not invent a lunar atmosphere.
            snap.atmosphere_depth=std::string(body)=="Mun" ? 0 : std::string(body)=="Duna" ? 50000 :
                                  std::string(body)=="Jool" ? 200000 : 70000;
            screen.display->draw(snap,0);
            screen.canvas->flush(); SDL_RenderFlush(screen.renderer);
            std::vector<uint32_t> region;
            for(int y=layout.orbit.y;y<layout.orbit.bottom();++y)
                for(int x=layout.orbit.x;x<layout.orbit.right();++x)region.push_back(screen.pixel(x,y));
            if(shots) CHECK(save_png(screen.surface,std::string(shots)+"/"+skin+"_"+body+".png"));
            return region;
        };
        const auto kerbin=draw("Kerbin");
        CHECK(kerbin!=draw("Duna")); CHECK(kerbin!=draw("Jool")); CHECK(kerbin!=draw("Mun"));
        CHECK(kerbin==draw("Kerbin"));
    }
}

TEST(steampunk_orbit_uses_the_detailed_color_planet_and_restores_shared_render_hooks) {
    Screen s(1920, 1080, "steampunk");
    Snapshot snap = demo(600);
    snap.atmosphere_depth = 0;
    const Rect plot = flight_layout(*s.canvas).orbit;
    auto sea_colors = [&] {
        std::set<uint32_t> colors;
        for (int y=plot.y;y<plot.bottom();++y) for(int x=plot.x;x<plot.right();++x) {
            const uint32_t pixel=s.pixel(x,y);
            const int r=(pixel>>16)&255, g=(pixel>>8)&255, b=pixel&255;
            if(b>r+20 && g>r+10) colors.insert(pixel);
        }
        return colors.size();
    };
    s.display->draw(snap, 0);
    const size_t detailed = sea_colors();
    CHECK(detailed > 100);  // terrain/cloud/ocean pixels, not a flat coloured circle
    CHECK(!s.display->orbit_body && !s.display->orbit_label && s.display->panel_titles);
    snap.body="Mun";
    s.display->draw(snap, 0);
    CHECK(sea_colors() * 5 < detailed);  // marker/font antialiasing may remain, but the ocean detail must disappear
    CHECK(!s.display->orbit_crt);  // a previous Apollo frame cannot turn the steampunk view monochrome
}

TEST(apollo_orbit_is_entirely_green_crt_including_maneuvers_and_live_markers) {
    for (const auto& size : {std::pair<int,int>{1260,840}, {1920,1080}}) {
        Screen s(size.first,size.second,"apollo");
        Snapshot snap=demo(600);
        const double u=s.canvas->u;
        const Rect orbit=flight_layout(*s.canvas,true).orbit;
        const Rect screen=Rect::f(orbit.x+2.5*u,orbit.y+5.5*u,orbit.w-5*u,orbit.h-8*u);
        for (const char* body : {"Kerbin","Mun"}) {
            snap.body=body;
            s.display->draw(snap,0);
            std::set<uint32_t> phosphor;
            int colored=0;
            for(int y=screen.y;y<screen.bottom();++y) for(int x=screen.x;x<screen.right();++x) {
                const uint32_t pixel=s.pixel(x,y);
                const int r=(pixel>>16)&255,g=(pixel>>8)&255,b=pixel&255;
                if(std::max({r,g,b})<32)continue;
                if(g<r*1.5 || g<b*1.3)++colored;
                else phosphor.insert(pixel);
            }
            CHECK_EQ(colored,0);
            CHECK(phosphor.size()>20);
            CHECK(!s.display->orbit_crt && !s.display->orbit_body && !s.display->orbit_label);
        }
        CHECK_EQ(s.display->apollo()->builds,1);
    }
}

TEST(navball_only_frames_over_the_layer_cache_match_a_full_redraw) {
    const Quat before = attitude(5, 30, 0), after = attitude(25, 75, 20);
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : {std::pair<int, int>{1260, 840}, {2520, 1680}}) {
            const int w = size.first, h = size.second;
            Snapshot snap = demo(600);
            CHECK(snap.nav.has_value());
            const double at = monotonic();  // one time for the three screens (terminal's flicker and blink follow it)
            // Reference: the plain full redraw at the new attitude, without the cache.
            Screen ref(w, h, skin);
            CHECK(!ref.display->animate());  // cache off: the caller does a full draw
            ref.display->navball().hold = after;
            ref.display->draw(snap, at);
            const auto expected = pixels(ref);
            // A full frame through the cache is the same picture.
            Screen cached(w, h, skin);
            CHECK(cached.display->set_layer_cache(true));
            cached.display->navball().hold = after;
            cached.display->draw(snap, at);
            CHECK_EQ(differing(pixels(cached), expected), 0);
            // Composed: the layer drawn at the old attitude, then only the NavBall at the new one.
            Screen composed(w, h, skin);
            CHECK(composed.display->set_layer_cache(true));
            composed.display->navball().hold = before;
            composed.display->draw(snap, at);
            const auto old_frame = pixels(composed);
            CHECK(differing(old_frame, expected) > 1000);  // the attitude change is visible
            composed.display->navball().hold = after;
            CHECK(composed.display->animate());
            CHECK_EQ(differing(pixels(composed), expected), 0);
        }
}

TEST(layer_cache_follows_skin_switches_and_screens) {
    const Quat after = attitude(-15, 200, -30);
    Screen s(1260, 840, "classic");
    CHECK(s.display->set_layer_cache(true));
    Snapshot snap = demo(900);
    s.display->navball().hold = attitude(0, 0, 0);
    s.display->draw(snap, monotonic());
    snap.skin = "apollo";  // switch while flying: the next full draw rebuilds the layer in the new skin
    s.display->draw(snap, monotonic());
    s.display->navball().hold = after;
    CHECK(s.display->animate());
    const auto composed = pixels(s);
    Screen ref(1260, 840, "apollo");
    ref.display->navball().hold = after;
    ref.display->draw(snap, monotonic());
    CHECK_EQ(differing(composed, pixels(ref)), 0);
    // No globe in the last draw (not in flight, or no attitude): no NavBall-only frames.
    Snapshot waiting = snap;
    waiting.state = State::Connecting;
    s.display->draw(waiting, monotonic());
    CHECK(!s.display->animate());
    Snapshot blind = snap;
    blind.nav.reset();
    s.display->draw(blind, monotonic());
    CHECK(!s.display->animate());
    s.display->draw(snap, monotonic());
    CHECK(s.display->animate());
    CHECK(!s.display->set_layer_cache(false));
    CHECK(!s.display->animate());
}

TEST(navball_only_frame_software_time) {
    Screen s(2520, 1680);
    CHECK(s.display->set_layer_cache(true));
    Snapshot snap = demo(300);
    s.display->navball().hold = attitude(0, 0, 0);
    s.display->draw(snap, monotonic());  // warm-up
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 1; i <= 5; ++i) s.display->navball().hold = attitude(0, i * 3.0, 0), s.display->draw(snap, monotonic());
    auto t1 = std::chrono::steady_clock::now();
    for (int i = 1; i <= 5; ++i) {
        s.display->navball().hold = attitude(0, i * 3.0, 0);
        CHECK(s.display->animate());
    }
    auto t2 = std::chrono::steady_clock::now();
    double full = std::chrono::duration<double, std::milli>(t1 - t0).count() / 5;
    double anim = std::chrono::duration<double, std::milli>(t2 - t1).count() / 5;
    std::printf("     software 2520x1680 with the layer cache: full %.1f ms, navball-only %.1f ms\n", full, anim);
    CHECK(anim < full);
}

TEST(navball_attitude_smoothing) {
    Quat a = attitude(0, 0, 0), b = attitude(0, 90, 0);
    // Smoothing moves part of the way each frame, converges, and snaps for large jumps.
    Quat s = a;
    double prev = angle_between(s, attitude(0, 20, 0));
    for (int i = 0; i < 30; ++i) {
        s = Navball::smooth(s, attitude(0, 20, 0), 1.0 / 30);
        double d = angle_between(s, attitude(0, 20, 0));
        CHECK(d < prev + 1e-9);
        prev = d;
    }
    CHECK(prev < 0.1);
    CHECK_NEAR(angle_between(Navball::smooth(a, b, 1.0 / 30), b), 0, 1e-6);  // 90 > SNAP_DEG
    CHECK_NEAR(angle_between(Navball::smooth(a, attitude(0, 20, 0), 0), attitude(0, 20, 0)), 0, 1e-6);
}

// ------------------------------------------------------------------------------------------- cockpit panel
TEST(cockpit_layout_fits_every_screen_without_overlaps) {
    for (const auto& size : {std::pair<int, int>{1260, 840}, {1920, 1080}, {2520, 1680}, {2940, 1846}, {1024, 768}}) {
        Screen s(size.first, size.second);
        const CockpitLayout l = cockpit_layout(*s.canvas);
        const Rect screen(0, 0, size.first, size.second);
        const Rect blocks[] = {l.attitude, l.staging, l.recovery, l.systems, l.groups, l.strip};
        for (const Rect& b : blocks) CHECK(screen.contains(b));
        for (size_t i = 0; i < std::size(blocks); ++i)
            for (size_t j = i + 1; j < std::size(blocks); ++j) CHECK(!blocks[i].collides(blocks[j]));
        std::vector<Rect> placed;
        for (int i = 0; i < CTL_COUNT; ++i) {
            const Rect& f = l.face[size_t(i)];
            if (f.w <= 0) check::fail(__FILE__, __LINE__, std::string("control without a place: ") + ctl_legend(Ctl(i)));
            const bool tab = Ctl(i) == Ctl::TabInstruments || Ctl(i) == Ctl::TabCameras || Ctl(i) == Ctl::TabCockpit || Ctl(i) == Ctl::TabMechJeb ||
                             Ctl(i) == Ctl::TabOrbit || Ctl(i) == Ctl::TabDocking || Ctl(i) == Ctl::TabVessel || Ctl(i) == Ctl::TabContracts ||
                             Ctl(i) == Ctl::TabMap || Ctl(i) == Ctl::TabScansat || Ctl(i) == Ctl::TabGlance;
            bool inside = tab ? l.ribbon.contains(f) : false;
            for (const Rect& b : blocks) inside = inside || b.contains(f);
            if (!inside) check::fail(__FILE__, __LINE__, std::string("control outside its group: ") + ctl_legend(Ctl(i)));
            for (const Rect& o : placed)
                if (o.collides(f)) check::fail(__FILE__, __LINE__, std::string("controls overlap: ") + ctl_legend(Ctl(i)));
            placed.push_back(f);
            const Rect& k = l.key[size_t(i)];
            if (k.w > 0 && !screen.contains(k)) check::fail(__FILE__, __LINE__, "key cap outside the screen");
            // the hit test finds every control at its centre
            const auto hit = cockpit_hit(l, f.centerx(), f.centery());
            CHECK(hit && *hit == Ctl(i));
        }
        for (const Rect& r : {l.stage_readout, l.next_list, l.speed_readout, l.throttle_bar, l.throttle_readout, l.warp_readout})
            for (const Rect& f : placed) CHECK(!r.collides(f));
        CHECK(!cockpit_hit(l, 1, 1));  // the header is not a control
    }
}

TEST(cockpit_renders_inside_its_groups_in_every_skin) {
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : SIZES) {
            Screen s(size.first, size.second, skin);
            Display& d = *s.display;
            CockpitInput input;
            d.set_flight_scene(FlightScene::Cockpit);
            d.set_cockpit_input(&input);
            const CockpitLayout l = cockpit_layout(*s.canvas);
            const Rect blocks[] = {l.ribbon, l.attitude, l.staging, l.recovery, l.systems, l.groups, l.strip};
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                if (r.bottom() <= l.ribbon.y) return;  // the skin's own header
                bool inside = false;
                for (const Rect& b : blocks) inside = inside || b.contains(r);
                if (!inside) check::fail(__FILE__, __LINE__, std::string(skin) + ": text outside its group: " + t + " at " + std::to_string(r.x) + "," + std::to_string(r.y) + " " + std::to_string(r.w) + "x" + std::to_string(r.h));
            };
            Snapshot snap = demo(30);
            // Every live state at once: armed, open guards, a confirmed and a rejected click, long next stage,
            // unknown data in a second frame.
            input.press(Ctl::Arm, snap, 1), input.press(Ctl::Abort, snap, 1), input.press(Ctl::Cut, snap, 1);
            input.press(Ctl::Quickload, snap, 1), input.press(Ctl::Gear, snap, 1), input.press(Ctl::Mode7, snap, 0);
            input.update(snap, 1.8);
            snap.cockpit->next_stage = {{"An extremely long part title that never fits on one line of the panel", 12},
                                        {"Mk16 Parachute", 3}, {"TT-38K Radial Decoupler", 2}, {"FL-T400", 4}};
            snap.cockpit->stage_lock = true;
            d.draw(snap, 1.9);
            CHECK(d.cockpit_shown());
            CHECK(d.cockpit_hit(l.face[size_t(Ctl::Sas)].centerx(), l.face[size_t(Ctl::Sas)].centery()) == Ctl::Sas);
            Snapshot bare = demo(30);
            bare.cockpit.reset(), bare.systems.reset(), bare.nav.reset();
            d.draw(bare, 2);
            // the instruments scene is unchanged and takes no panel clicks
            s.canvas->on_text = nullptr;
            d.set_flight_scene(FlightScene::Instruments);
            d.draw(demo(30), 2);
            CHECK(!d.cockpit_shown());
            CHECK(!d.cockpit_hit(l.face[size_t(Ctl::Sas)].centerx(), l.face[size_t(Ctl::Sas)].centery()));
        }
}

TEST(cockpit_closed_guards_carry_their_legend_on_a_plate) {
    // R-027: ABORT, CUT and LOAD sit whole on a solid plate 0.8u inside the stripes, clear of the corner glint.
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : SIZES) {
            Screen s(size.first, size.second, skin);
            Display& d = *s.display;
            CockpitInput input;
            d.set_flight_scene(FlightScene::Cockpit);
            d.set_cockpit_input(&input);
            const CockpitLayout l = cockpit_layout(*s.canvas);
            const double u = s.canvas->u;
            std::vector<std::pair<std::string, Rect>> texts;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) { texts.push_back({t, r}); };
            d.draw(demo(30), 2);
            s.canvas->on_text = nullptr;
            for (const auto& [id, legend] : {std::pair<Ctl, std::string>{Ctl::Abort, "ABORT"}, {Ctl::Cut, "CUT"},
                                             {Ctl::Quickload, QUICKLOAD_LEGEND}}) {
                const Rect guard = guard_rect(l, id, u), plate = guard_plate(*s.canvas, guard);
                CHECK(std::abs(plate.x - guard.x - GUARD_PLATE_INSET * u) <= 1);
                const double corner = std::min(2.0 * u, std::min(plate.w, plate.h) * .32);
                const Rect glint = Rect::f(plate.x, plate.y, corner, corner);
                // Apollo and Steampunk letter-space their legends one character at a time: join what the plate holds.
                std::string joined;
                for (const auto& [t, r] : texts) {
                    if (!plate.contains(r)) continue;
                    joined += t;
                    // terminal: a textual lock ("ABORT" over "[LOCKED]" between slash rules), no plate and no glint
                    if (t.find('.') != std::string::npos || (std::string(skin) != "terminal" && r.collides(glint)))
                        check::fail(__FILE__, __LINE__, std::string(skin) + ": guard legend cut or under the glint: " + t);
                }
                if (joined.find(legend) == std::string::npos)
                    check::fail(__FILE__, __LINE__, std::string(skin) + ": no whole legend on the plate: " + legend + " (" + joined + ")");
                CHECK(plate.h >= 3.4 * u - 1);  // room for a readable legend
            }
        }
}

TEST(instruments_button_rows_press_what_cockpit_presses) {
    // R-010: INSTRUMENTS' rows drawn as buttons send COCKPIT's Command for the same control, through the same
    // CockpitInput (main.cpp queues it to the telemetry thread), and only while INSTRUMENTS is shown.
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : SIZES) {
            Screen s(size.first, size.second, skin);
            Display& d = *s.display;
            const Canvas& c = *s.canvas;
            const std::string sk = skin;
            d.set_flight_scene(FlightScene::Instruments);
            const Snapshot snap = demo(30);
            d.draw(snap, 2);
            const auto buttons = instrument_buttons(c, skin, false);
            const size_t expected = sk == "ksp1" || sk == "ksp2" || is_retro_skin(sk) ? 15 : sk == "steampunk" ? 13 : 10;
            CHECK_EQ(buttons.size(), expected);
            const CockpitLayout cockpit = cockpit_layout(c);
            const SceneIndicator si = scene_indicator(c, skin);
            const Rect screen(0, 0, c.w, c.h);
            for (size_t i = 0; i < buttons.size(); ++i) {
                const InstrumentButton& b = buttons[i];
                CHECK(b.hit.contains(b.face) && screen.contains(b.hit) && !b.hit.collides(si.box));
                for (size_t j = i + 1; j < buttons.size(); ++j)
                    if (b.hit.collides(buttons[j].hit)) check::fail(__FILE__, __LINE__, sk + ": instrument button hits overlap");
                const auto hit = d.instruments_hit(b.face.centerx(), b.face.centery());
                CHECK(hit && *hit == b.ctl);
                const Rect& f = cockpit.face[size_t(b.ctl)];
                const auto on_panel = cockpit_hit(cockpit, f.centerx(), f.centery());
                CHECK(on_panel && *on_panel == b.ctl);
                CockpitInput from_instruments, from_cockpit;
                const auto sent = from_instruments.press(*hit, snap, 1).commands;
                CHECK(!sent.empty());
                CHECK(sent == from_cockpit.press(*on_panel, snap, 1).commands);
            }
            if (sk == "ksp1" || sk == "ksp2") {
                // the SAS RCS ORBIT SURFACE TARGET row is 4u tall, below the node windows moved up 1.4u
                CHECK(instrument_face(buttons, Ctl::Sas).h >= 4 * c.u - 1);
                CHECK_EQ(instrument_buttons(c, skin, true).size(), size_t(3));  // EVA: the three speed modes
            }
            CHECK(!d.instruments_hit(1, 1));
            // other scenes take no INSTRUMENTS button clicks
            d.set_flight_scene(FlightScene::Cockpit);
            d.draw(snap, 2);
            CHECK(!d.instruments_hit(buttons[0].face.centerx(), buttons[0].face.centery()));
        }
}

TEST(ribbon_tab_hits_reach_the_empty_band_above_the_ribbon) {
    // R-011: every tab's click area is taller than its art, in the empty band of each skin's header, and selects
    // that tab's scene in every scene with the ribbon; INSTRUMENTS (no ribbon) takes no tab clicks.
    struct Band { const char* skin; double top, bottom; };
    for (const Band band : {Band{"ksp1", 6.0, 15.8}, Band{"ksp2", 6.0, 15.8}, Band{"apollo", 10.9, 16.4},
                            Band{"classic", 11.0, 16.4}, Band{"steampunk", 7.0, 16.4}})
        for (const auto& size : SIZES) {
            Screen s(size.first, size.second, band.skin);
            Display& d = *s.display;
            const Canvas& c = *s.canvas;
            const double u = c.u;
            const RibbonLayout ribbon = ribbon_layout(c);
            const auto hits = ribbon_tab_hits(c, band.skin);
            for (int i = 0; i < FLIGHT_SCENES; ++i) {
                const Rect& t = ribbon.tabs[size_t(i)];
                const Rect& h = hits[size_t(i)];
                CHECK(h.contains(t) && h.x == t.x && h.w == t.w);
                if (std::abs(h.y - band.top * u) > 2 || std::abs(h.bottom() - band.bottom * u) > 2)
                    check::fail(__FILE__, __LINE__, std::string(band.skin) + ": tab click area " + std::to_string(h.y) + ".." +
                                                        std::to_string(h.bottom()) + " px, not the skin's band");
                for (int j = i + 1; j < FLIGHT_SCENES; ++j) CHECK(!h.collides(hits[size_t(j)]));
            }
            for (FlightScene shown : {FlightScene::Cockpit, FlightScene::MechJeb, FlightScene::Orbit, FlightScene::Docking,
                                      FlightScene::Vessel, FlightScene::Contracts, FlightScene::Map, FlightScene::Scansat,
                                      FlightScene::Cameras}) {
                d.set_flight_scene(shown);
                // nothing else is drawn in the band above the ribbon: no text between the band's top and the ribbon
                std::vector<std::pair<std::string, Rect>> texts;
                s.canvas->on_text = [&](const std::string& t, const Rect& r) { texts.push_back({t, r}); };
                d.draw(demo(30), 2);
                s.canvas->on_text = nullptr;
                for (int i = 0; i < FLIGHT_SCENES; ++i) {
                    const Rect& h = hits[size_t(i)];
                    const Rect above = Rect::f(h.x, h.y, h.w, ribbon.ribbon.y - h.y);
                    for (const auto& [t, r] : texts)
                        if (r.collides(above))
                            check::fail(__FILE__, __LINE__, std::string(band.skin) + ": text in a tab's click band: " + t);
                    for (const double y : {h.y + 1.0, double(ribbon.tabs[size_t(i)].centery()), h.bottom() - 1.0}) {
                        const auto tab = d.ribbon_tab_hit(int(h.centerx()), int(y));
                        if (!tab || *tab != static_cast<FlightScene>(i))
                            check::fail(__FILE__, __LINE__, std::string(band.skin) + ": tab band missed in " + flight_scene_name(shown));
                    }
                }
                CHECK(!d.ribbon_tab_hit(int(hits[0].centerx()), int(hits[0].y - 2)));
            }
            d.set_flight_scene(FlightScene::Instruments);
            d.draw(demo(30), 2);
            CHECK(!d.ribbon_tab_hit(int(hits[1].centerx()), int(hits[1].centery())));
            // KSPHMI_SHOTS=DIR: SKIN_ribbon_hits.png, the COCKPIT scene with the old tab rects (red) and the new click areas (green)
            // outlined, for the review page only (never drawn by the HMI).
            if (const char* dir = std::getenv("KSPHMI_SHOTS"); dir && size.first == 2520) {
                d.set_flight_scene(FlightScene::Cockpit);
                d.draw(demo(30), 2);
                auto box = [&](const Rect& r, Color col) {
                    const float t = 3;
                    s.canvas->fill_rect(float(r.x), float(r.y), float(r.w), t, col);
                    s.canvas->fill_rect(float(r.x), float(r.bottom() - t), float(r.w), t, col);
                    s.canvas->fill_rect(float(r.x), float(r.y), t, float(r.h), col);
                    s.canvas->fill_rect(float(r.right() - t), float(r.y), t, float(r.h), col);
                };
                for (int i = 0; i < FLIGHT_SCENES; ++i) box(hits[size_t(i)], Color{40, 255, 80}), box(ribbon.tabs[size_t(i)], Color{255, 40, 40});
                CHECK(save_png(s.surface, std::string(dir) + "/" + band.skin + "_ribbon_hits.png"));
            }
        }
}

TEST(main_screen_ribbon_and_counter_list_only_its_own_scenes) {
    // Two displays: the main screen's ribbon, its tab clicks and INSTRUMENTS' counter know only the main screen's
    // scenes (every one but COCKPIT and MECHJEB by default); one screen keeps all eleven.
    uint32_t mask = 0;
    for (FlightScene f : scenes_except({FlightScene::Cockpit, FlightScene::MechJeb})) mask |= 1u << static_cast<int>(f);
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : {std::pair<int, int>{1680, 1120}, {2520, 1680}}) {
            Screen s(size.first, size.second, skin);
            Display& d = *s.display;
            CHECK_EQ(scene_indicator_label(*s.canvas), "INSTRUMENTS 1/11");
            s.canvas->scene_mask = mask;
            CHECK_EQ(scene_indicator_label(*s.canvas), "INSTRUMENTS 1/9");
            const RibbonLayout r = ribbon_layout(*s.canvas);
            for (int i = 0; i < FLIGHT_SCENES; ++i) {
                const bool listed = (mask >> i) & 1u;
                CHECK_EQ(r.tabs[size_t(i)].w > 0, listed);
                if (listed) CHECK(r.ribbon.contains(r.tabs[size_t(i)]));
                for (int j = i + 1; j < FLIGHT_SCENES; ++j) CHECK(!r.tabs[size_t(i)].collides(r.tabs[size_t(j)]));
            }
            for (FlightScene shown : {FlightScene::Orbit, FlightScene::Map, FlightScene::Scansat, FlightScene::Glance}) {
                d.set_flight_scene(shown);
                d.draw(demo(30), 2);
                const auto hits = ribbon_tab_hits(*s.canvas, skin);
                for (int i = 0; i < FLIGHT_SCENES; ++i) {
                    if (!((mask >> i) & 1u)) {
                        CHECK(hits[size_t(i)].w == 0);
                        continue;
                    }
                    const auto tab = d.ribbon_tab_hit(hits[size_t(i)].centerx(), hits[size_t(i)].centery());
                    CHECK(tab && *tab == static_cast<FlightScene>(i));
                }
                // nowhere along the ribbon does a press reach COCKPIT or MECHJEB
                for (int x = 0; x < s.canvas->w; x += 4) {
                    const auto tab = d.ribbon_tab_hit(x, r.ribbon.centery());
                    CHECK(!tab || (*tab != FlightScene::Cockpit && *tab != FlightScene::MechJeb));
                }
            }
        }
}

TEST(touch_screen_scenes_draw_no_header_and_no_ribbon) {
    // Two displays: on the touch screen COCKPIT and MECHJEB are scene content only; the control strip navigates,
    // so no tab can be pressed (a tab would switch a scene the touch screen does not own).
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        Screen s(1080, 608, skin);
        s.canvas->touch_panel = true;
        s.canvas->scene_mask = (1u << static_cast<int>(FlightScene::Cockpit)) | (1u << static_cast<int>(FlightScene::MechJeb));
        Display& d = *s.display;
        CockpitInput cockpit;
        MechJebInput mechjeb;
        d.set_cockpit_input(&cockpit);
        d.set_mechjeb_input(&mechjeb);
        for (FlightScene shown : {FlightScene::Cockpit, FlightScene::MechJeb}) {
            d.set_flight_scene(shown);
            double top = 1e9;
            if (shown == FlightScene::Cockpit) {
                const CockpitLayout l = cockpit_layout(*s.canvas);
                for (const Rect& g : {l.attitude, l.staging, l.systems}) top = std::min(top, double(g.y));
                for (int i = 0; i < FLIGHT_SCENES; ++i) CHECK(l.face[size_t(ctl_at(Ctl::TabInstruments, i))].w == 0);
            } else {
                const MechJebLayout l = mechjeb_layout(*s.canvas, MjPage::Ascent, -1);
                top = l.bar.y;
                for (const MjItem& it : l.items) CHECK(it.ctl.kind != MjControl::Tab);
            }
            std::vector<std::pair<std::string, Rect>> texts;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) { texts.push_back({t, r}); };
            d.draw(demo(30), 2);
            s.canvas->on_text = nullptr;
            CHECK(d.cockpit_shown() == (shown == FlightScene::Cockpit));
            for (const auto& [t, r] : texts)
                if (r.y < top - 1)
                    check::fail(__FILE__, __LINE__, std::string(skin) + ": header or ribbon text on the touch screen: " + t);
            for (int y = 0; y < s.canvas->h; y += 3)
                for (int x = 0; x < s.canvas->w; x += 6) {
                    if (d.ribbon_tab_hit(x, y)) check::fail(__FILE__, __LINE__, std::string(skin) + ": a ribbon tab answers");
                    const auto mj = d.mechjeb_hit(x, y);
                    if (mj && mj->kind == MjControl::Tab) check::fail(__FILE__, __LINE__, std::string(skin) + ": a MechJeb tab answers");
                    const auto ctl = d.cockpit_hit(x, y);
                    if (ctl && *ctl >= Ctl::TabInstruments && *ctl <= ctl_at(Ctl::TabInstruments, FLIGHT_SCENES - 1))
                        check::fail(__FILE__, __LINE__, std::string(skin) + ": a cockpit tab answers");
                }
        }
    }
}

// ------------------------------------------------------------------------------------------- touch screen portrait
namespace {

/// The touch screen's portrait scene canvas (two displays): the 1920x1080 panel turned 90 degrees, at `scale`.
struct PortraitTouch {
    ScreenLayout layout;
    Screen screen;
    explicit PortraitTouch(const std::string& skin, double scale = 1.0, int rotation = 90)
        : layout(screen_layout(1920, 1080, rotation, scale, true, true)),
          screen(layout.scene_px_w, layout.scene_px_h, skin) {
        set_touch_portrait(*screen.canvas);
        screen.canvas->scene_mask = (1u << int(FlightScene::Cockpit)) | (1u << int(FlightScene::MechJeb));
    }
    /// A finger at scene pixel (x, y): to the panel through the rotation, back as the touch screen maps it, then
    /// into the scene's own pixels (main.cpp Screen::to_scene).
    std::pair<int, int> tap(double x, double y, int rotation = 90) const {
        const int k = screen.canvas->pixels();  // a pixel skin: (x, y) is a logical pixel, k real pixels wide
        const double cx = layout.scene.x + (x + .5) * k * layout.scene.w / layout.scene_px_w;
        const double cy = layout.scene.y + (y + .5) * k * layout.scene.h / layout.scene_px_h;
        const Point2 p = canvas_to_panel(cx, cy, 1920, 1080, rotation);
        const auto [fx, fy] = finger_to_canvas(float(p.first / 1920), float(p.second / 1080), 1920, 1080, rotation);
        return {int((fx - layout.scene.x) * layout.scene_px_w / layout.scene.w) / k,
                int((fy - layout.scene.y) * layout.scene_px_h / layout.scene.h) / k};
    }
};

bool is_tab(Ctl id) { return id >= Ctl::TabInstruments && id <= ctl_at(Ctl::TabInstruments, FLIGHT_SCENES - 1); }

/// The smallest text the portrait scenes may letter, as on_text reports its box: the census floor (readable_units
/// 1.95u) draws a box about 0.65 of the size tall (1.27u); text fitted into a narrow room may shrink a little below.
constexpr double PORTRAIT_TEXT_MIN_U = 1.15;

}  // namespace

TEST(touch_portrait_layouts_fill_the_screen_above_the_strip) {
    const ScreenLayout l = screen_layout(1920, 1080, 90, 1.0, true, true);
    CHECK_EQ(l.scene.x, 0);
    CHECK_EQ(l.scene.y, l.status.h);  // D-002: below the touch status bar
    CHECK_EQ(l.scene.w, 1080);
    CHECK_EQ(l.scene.h, l.strip.y - l.status.h);
    CHECK_EQ(l.scene_px_h, l.strip.y - l.status.h);
    // a landscape panel (no turn) keeps the letterbox: portrait layouts only on a portrait canvas
    const ScreenLayout flat = screen_layout(1920, 1080, 0, 1.0, true, true);
    CHECK(flat.scene.w > flat.scene.h);
}

TEST(touch_portrait_cockpit_places_every_control_finger_sized) {
    for (const double scale : {1.0, .75}) {
        PortraitTouch t("classic", scale);
        const Canvas& c = *t.screen.canvas;
        const CockpitLayout l = cockpit_layout(c);
        const Rect screen(0, 0, c.w, c.h);
        const Rect blocks[] = {l.attitude, l.staging, l.recovery, l.systems, l.groups, l.strip};
        for (const Rect& b : blocks) CHECK(screen.contains(b));
        for (size_t i = 0; i < std::size(blocks); ++i)
            for (size_t j = i + 1; j < std::size(blocks); ++j) CHECK(!blocks[i].collides(blocks[j]));
        // it fills the height: the last group ends within 2u of the bottom
        CHECK(c.h - l.strip.bottom() <= 2 * c.u + 1 && c.h - l.strip.bottom() >= 0);
        const double finger = 90 * scale - 1;  // >= 90 px on the panel (about 16 mm)
        std::vector<Rect> placed;
        for (int i = 0; i < CTL_COUNT; ++i) {
            const Ctl id = Ctl(i);
            const Rect& f = l.face[size_t(i)];
            if (is_tab(id)) {
                CHECK(f.w == 0);  // the control strip navigates
                continue;
            }
            const std::string name = ctl_legend(id);
            if (f.w <= 0) check::fail(__FILE__, __LINE__, "control without a place: " + name);
            bool inside = false;
            for (const Rect& b : blocks) inside = inside || b.contains(f);
            if (!inside) check::fail(__FILE__, __LINE__, "control outside its group: " + name);
            if (f.w < finger || f.h < finger)
                check::fail(__FILE__, __LINE__, "control smaller than a finger: " + name + " " + std::to_string(f.w) + "x" + std::to_string(f.h));
            for (const Rect& o : placed)
                if (o.collides(f)) check::fail(__FILE__, __LINE__, "controls overlap: " + name);
            placed.push_back(f);
            CHECK(l.key[size_t(i)].w == 0);  // no keyboard on the touch panel: no key caps
            const auto hit = cockpit_hit(l, f.centerx(), f.centery());
            CHECK(hit && *hit == id);
        }
        for (const Rect& r : {l.stage_readout, l.next_list, l.speed_readout, l.throttle_bar, l.throttle_readout, l.warp_readout,
                              l.arm_lamp}) {
            CHECK(screen.contains(r));
            for (const Rect& f : placed) CHECK(!r.collides(f));
        }
        for (const auto& lamps : {std::vector<Rect>(l.chute_lamps.begin(), l.chute_lamps.end()),
                                  std::vector<Rect>(l.safety_lamps.begin(), l.safety_lamps.end())})
            for (const Rect& r : lamps) {
                CHECK(l.recovery.contains(r));
                for (const Rect& f : placed) CHECK(!r.collides(f));
            }
    }
}

TEST(touch_portrait_cockpit_renders_inside_its_groups_and_taps_hit_in_every_skin) {
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        PortraitTouch t(skin);
        Screen& s = t.screen;
        Display& d = *s.display;
        CockpitInput input;
        d.set_flight_scene(FlightScene::Cockpit);
        d.set_cockpit_input(&input);
        const CockpitLayout l = cockpit_layout(*s.canvas);
        const double u = s.canvas->u;
        const Rect blocks[] = {l.attitude, l.staging, l.recovery, l.systems, l.groups, l.strip};
        double smallest = 1e9;
        std::string smallest_text;
        s.canvas->on_text = [&](const std::string& text, const Rect& r) {
            bool inside = false;
            for (const Rect& b : blocks) inside = inside || b.contains(r);
            if (!inside)
                check::fail(__FILE__, __LINE__, std::string(skin) + ": text outside its group: " + text + " at " +
                                                    std::to_string(r.x) + "," + std::to_string(r.y));
            if (r.h < smallest) smallest = r.h, smallest_text = text;
        };
        Snapshot snap = demo(30);
        input.press(Ctl::Arm, snap, 1), input.press(Ctl::Abort, snap, 1), input.press(Ctl::Cut, snap, 1);
        input.press(Ctl::Quickload, snap, 1), input.press(Ctl::Gear, snap, 1), input.press(Ctl::Mode7, snap, 0);
        input.update(snap, 1.8);
        d.draw(snap, 1.85);  // the census: every live state with the demo's parts
        if (smallest < PORTRAIT_TEXT_MIN_U * u)
            check::fail(__FILE__, __LINE__, std::string(skin) + ": text below the census floor: " + smallest_text + " " +
                                                std::to_string(smallest) + " px");
        snap.cockpit->next_stage = {{"An extremely long part title that never fits on one line of the panel", 12},
                                    {"Mk16 Parachute", 3}, {"TT-38K Radial Decoupler", 2}, {"FL-T400", 4}};
        snap.cockpit->stage_lock = true;
        d.draw(snap, 1.9);
        Snapshot bare = demo(30);
        bare.cockpit.reset(), bare.systems.reset(), bare.nav.reset();
        d.draw(bare, 2);
        s.canvas->on_text = nullptr;
        CHECK(d.cockpit_shown());
        // Taps through the touch screen's rotation (both mountings) land on the control drawn there.
        for (const int rotation : {90, 270}) {
            PortraitTouch turned(skin, 1.0, rotation);
            for (Ctl id : {Ctl::Sas, Ctl::Mode3, Ctl::RefTarget, Ctl::Arm, Ctl::Stage, Ctl::Abort, Ctl::Deploy, Ctl::Cut,
                           Ctl::Gear, Ctl::Intakes, Ctl::Group1, Ctl::Group10, Ctl::ThrottleFull, Ctl::WarpStop, Ctl::Map,
                           Ctl::Quickload}) {
                const Rect& f = l.face[size_t(id)];
                for (const auto& [px, py] : {std::pair<double, double>{f.centerx(), f.centery()},
                                             {f.x + 2.0, f.y + 2.0}, {f.right() - 3.0, f.bottom() - 3.0}}) {
                    const auto [x, y] = turned.tap(px, py, rotation);
                    const auto hit = d.cockpit_hit(x, y);
                    if (!hit || *hit != id)
                        check::fail(__FILE__, __LINE__, std::string(skin) + ": a tap missed " + ctl_legend(id));
                }
            }
        }
    }
}

namespace {
/// The touch screen outside flight: the whole portrait canvas (no control strip), as main.cpp lays it out.
struct TouchPanelScreen {
    ScreenLayout layout;
    Screen screen;
    explicit TouchPanelScreen(const std::string& skin, int rotation = 90)
        : layout(screen_layout(1920, 1080, rotation, 1.0, false, true)), screen(layout.scene_px_w, layout.scene_px_h, skin) {
        set_touch_portrait(*screen.canvas);
    }
};
}  // namespace

TEST(touch_panel_outside_flight_has_no_strip_and_places_every_key_finger_sized) {
    const ScreenLayout sl = screen_layout(1920, 1080, 90, 1.0, false, true);
    CHECK(sl.strip.w == 0 && sl.scene == (Box{0, 0, 1080, 1920}));  // no control strip outside flight
    TouchPanelScreen t("classic");
    const Canvas& c = *t.screen.canvas;
    const Rect screen(0, 0, c.w, c.h);
    for (const TouchPanel kind : {TouchPanel::Ksc, TouchPanel::Editor, TouchPanel::Status}) {
        const TouchPanelLayout l = touch_panel_layout(c, kind);
        CHECK(screen.contains(l.title) && screen.contains(l.notice) && l.notice.contains(l.notice_text));
        for (size_t i = 0; i < l.buttons.size(); ++i) {
            const Rect& r = l.buttons[i].r;
            const std::string name = touch_key_legend(l.buttons[i].key);
            if (!screen.contains(r)) check::fail(__FILE__, __LINE__, "key outside the screen: " + name);
            if (r.w < 90 || r.h < 90) check::fail(__FILE__, __LINE__, "key smaller than a finger: " + name);
            CHECK(!r.collides(l.notice) && !r.collides(l.title));
            for (size_t j = i + 1; j < l.buttons.size(); ++j)
                if (r.collides(l.buttons[j].r)) check::fail(__FILE__, __LINE__, "keys overlap: " + name);
            bool grouped = l.buttons[i].key == TouchKey::SpaceCenter || l.buttons[i].key == TouchKey::Launch;
            for (const TouchGroup& g : l.groups) grouped = grouped || g.r.contains(r);
            if (!grouped) check::fail(__FILE__, __LINE__, "key outside its group: " + name);
        }
        for (const TouchGroup& g : l.groups) CHECK(screen.contains(g.r));
    }
    // Every KSC building plus SPACE CENTER; the editor's three pages plus SPACE CENTER; none while waiting.
    CHECK(touch_panel_layout(c, TouchPanel::Ksc).buttons.size() == 10);
    CHECK(touch_panel_layout(c, TouchPanel::Editor).buttons.size() == 6);  // + LAUNCH! and MORE CONTRACTS
    CHECK(touch_panel_layout(c, TouchPanel::Status).buttons.empty());
    // Which panel: the Space Center, its dialogs and the Tracking Station; the VAB / SPH; anything else a status.
    for (const char* scene : {"space_center", "mission_control", "astronaut_complex", "research", "administration",
                              "tracking_station"})
        CHECK(touch_panel_kind(demo_facility(scene)) == TouchPanel::Ksc);
    CHECK(touch_panel_kind(demo_facility("vab")) == TouchPanel::Editor && touch_panel_kind(demo_facility("sph")) == TouchPanel::Editor);
    Snapshot waiting;
    CHECK(touch_panel_kind(waiting) == TouchPanel::Status);
    waiting.state = State::NoVessel, waiting.scene = "mainmenu";
    CHECK(touch_panel_kind(waiting) == TouchPanel::Status);
}

TEST(touch_panel_keys_follow_the_place_and_send_the_facility_command) {
    TouchPanelScreen t("classic");
    const Canvas& c = *t.screen.canvas;
    const Snapshot ksc = demo_facility("space_center");
    const TouchPanelLayout l = touch_panel_layout(c, TouchPanel::Ksc);
    for (const TouchButton& b : l.buttons) {
        const auto hit = touch_panel_hit(l, ksc, b.r.centerx(), b.r.centery());
        CHECK(hit && *hit == b.key);  // at the Space Center every key acts
        CHECK(touch_key_current(b.key, ksc) == (b.key == TouchKey::SpaceCenter));
    }
    const Snapshot mc = demo_facility("mission_control");
    for (const TouchButton& b : l.buttons) {  // inside a dialog: only SPACE CENTER (and the dialog itself, lit)
        const bool acts = b.key == TouchKey::SpaceCenter || b.key == TouchKey::MissionControl;
        CHECK(touch_key_enabled(b.key, mc) == acts);
        CHECK(touch_key_current(b.key, mc) == (b.key == TouchKey::MissionControl));
    }
    FacilityInput in;
    in.update(ksc, 0);
    auto cmds = in.press(TouchKey::Vab, ksc, 1);
    CHECK(cmds.size() == 1 && cmds[0].kind == Command::GoFacility && cmds[0].key == "vab" && cmds[0].value == 0);
    CHECK(in.pending(1.5) && *in.pending(1.5) == TouchKey::Vab && in.busy(1.5));
    CHECK(in.press(TouchKey::Vab, ksc, 1.2).empty());  // the answer is on its way
    Snapshot answered = ksc;
    answered.facility_reply = FacilityReply{1, "vab", "ok", ""};
    in.update(answered, 1.4);
    CHECK(!in.pending(1.5) && in.notice(1.5) && in.notice(1.5)->text == "OPENING VAB" && in.notice(1.5)->lamp == Lamp::Green);
    // The editor: unsaved changes answer "unsaved"; a second SPACE CENTER confirms.
    Snapshot vab = demo_facility("vab");
    vab.facility_reply = answered.facility_reply;
    cmds = in.press(TouchKey::SpaceCenter, vab, 10);
    CHECK(cmds.size() == 1 && cmds[0].key == "space_center" && cmds[0].value == 0);
    vab.facility_reply = FacilityReply{2, "space_center", "unsaved", ""};
    in.update(vab, 10.3);
    CHECK(in.notice(10.4) && in.notice(10.4)->lamp == Lamp::Amber);
    cmds = in.press(TouchKey::SpaceCenter, vab, 12);
    CHECK(cmds.size() == 1 && cmds[0].value == 1);  // confirm
    cmds = in.press(TouchKey::SpaceCenter, vab, 30);
    CHECK(cmds.empty() || cmds[0].value == 0);
    // Editor pages: the board's SAS / RCS step, BUILD -> ACTIONS -> CREW & CARGO.
    FacilityInput pages;
    cmds = pages.press(TouchKey::PageActions, vab, 40);
    CHECK(cmds.size() == 1 && cmds[0].kind == Command::ToggleSas);
    cmds = pages.press(TouchKey::PageCrew, vab, 50);
    CHECK(cmds.size() == 1 && cmds[0].kind == Command::ToggleRcs);  // two forward = one back
    CHECK(pages.press(TouchKey::PageBuild, vab, 60).empty());  // already there
    CHECK(pages.press(TouchKey::PageActions, demo_facility("sph"), 70).empty());  // the SPH has no pages
    // A reply seen before any press is not news; a missing answer reads as such.
    FacilityInput fresh;
    fresh.update(answered, 0);
    CHECK(!fresh.notice(0.1));
    CHECK(facility_reply_text(FacilityReply{3, "vab", "disabled", ""}).find("HmiSceneCommands") != std::string::npos);
    CHECK(facility_reply_text(FacilityReply{3, "vab", "no_reply", ""}).find("NO ANSWER") == 0);
}

TEST(touch_panel_renders_in_every_skin_without_header_popup_or_strip) {
    // KSPHMI_SHOTS=DIR saves touch_<skin>_<scene>.png.
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        for (const char* scene : {"space_center", "mission_control", "tracking_station", "vab", "sph", "", "mainmenu"}) {
            TouchPanelScreen t(skin);
            Screen& s = t.screen;
            Display& d = *s.display;
            FacilityInput input;
            d.set_facility_input(&input);
            Snapshot snap = std::string(scene).empty() ? Snapshot{} : demo_facility(scene);
            if (std::string(scene) == "mainmenu") snap = Snapshot{}, snap.state = State::NoVessel, snap.scene = "mainmenu";
            snap.server = "kRPC 192.168.1.20:50000";
            const TouchPanel kind = touch_panel_kind(snap);
            const TouchPanelLayout l = touch_panel_layout(*s.canvas, kind);
            input.update(snap, 0);
            if (!l.buttons.empty()) input.press(l.buttons.front().key, snap, .5);  // a pending key and its line
            std::vector<std::string> texts;
            const double u = s.canvas->u;
            s.canvas->on_text = [&](const std::string& text, const Rect& r) {
                texts.push_back(text);
                if (!Rect(0, 0, s.canvas->w, s.canvas->h).contains(r))
                    check::fail(__FILE__, __LINE__, std::string(skin) + " " + scene + ": text off screen: " + text);
                if (r.h < PORTRAIT_TEXT_MIN_U * u)
                    check::fail(__FILE__, __LINE__, std::string(skin) + " " + scene + ": text too small: " + text);
            };
            d.draw(snap, 1.0);
            d.draw(snap, 1.1);
            s.canvas->on_text = nullptr;
            // Letter-spaced skins draw a word glyph by glyph: compare the text drawn, spaces left out.
            std::string drawn;
            for (const auto& t2 : texts)
                for (char ch : t2)
                    if (ch != ' ') drawn += ch;
            auto has = [&](std::string want) {
                want.erase(std::remove(want.begin(), want.end(), ' '), want.end());
                return drawn.find(want) != std::string::npos;
            };
            // The live pass's titles (key legends are cached art in most skins).
            if (kind == TouchPanel::Ksc) CHECK(has("KERBAL SPACE CENTER") && has("ASKING KSP: SPACE CENTER"));
            if (kind == TouchPanel::Editor)
                CHECK(has(std::string(scene) == "vab" ? "VEHICLE ASSEMBLY BUILDING" : "SPACEPLANE HANGAR") && has("PARTS"));
            if (kind == TouchPanel::Status) CHECK(has(std::string(scene) == "mainmenu" ? "MAIN MENU" : "LINK SEARCH"));
            CHECK(!has("KSP KONTROLLER") || kind == TouchPanel::Status);  // no skin header outside the status title
            CHECK(!d.popup_hit(s.canvas->w / 2, s.canvas->h / 2));       // no popup over the keys
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                CHECK(save_png(s.surface, std::string(dir) + "/touch_" + skin + "_" + (*scene ? scene : "waiting") + ".png"));
        }
    }
}

TEST(touch_portrait_mechjeb_pages_place_every_control_finger_sized) {
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        PortraitTouch t(skin);
        Screen& s = t.screen;
        Display& d = *s.display;
        const Canvas& c = *s.canvas;
        const Rect screen(0, 0, c.w, c.h);
        const double u = c.u;
        MechJebInput input;
        d.set_flight_scene(FlightScene::MechJeb);
        d.set_mechjeb_input(&input);
        const Snapshot snap = demo(30);
        {
            // the module list (user-approved redesign, 2026-12-05): nine full-width rows in flight-phase order under
            // the page bar, the bar's DISENGAGE, no MODULES key; each a finger target hit at its centre
            input.set_page(MjPage::Menu);
            const MechJebLayout l = mechjeb_layout(c, MjPage::Ascent, mechjeb_path(snap), 0, true);
            CHECK(l.home && l.sheets == 1);
            std::vector<int> order;
            int disengage = 0;
            for (const MjItem& it : l.items) {
                CHECK(it.ctl.kind != MjControl::Back && it.ctl.kind != MjControl::Tab);
                if (it.ctl.kind == MjControl::Module) {
                    order.push_back(it.ctl.index);
                    CHECK(it.face.w > c.w * .9 && it.face.h >= 90 / c.pixels() - 1 && screen.contains(it.face) && !it.face.collides(l.bar));
                }
                if (it.ctl.kind == MjControl::Action) {
                    disengage += it.ctl.index == mj_action_index("all.disengage");
                    CHECK(l.bar.contains(it.face));
                }
                const auto hit = mechjeb_hit(l, false, keypad_layout(c), it.face.centerx(), it.face.centery());
                CHECK(hit && hit->id() == it.ctl.id());
            }
            CHECK_EQ(disengage, 1);
            CHECK(order == std::vector<int>(MJ_HOME_ORDER, MJ_HOME_ORDER + MJ_MODULE_COUNT));
            CHECK_EQ(MJ_MODULES[order[3]].title, std::string("RENDEZVOUS"));
            CHECK_EQ(MJ_MODULES[order[5]].title, std::string("LANDING GUIDANCE"));
            double smallest = 1e9;
            s.canvas->on_text = [&](const std::string& text, const Rect& r) {
                if (!screen.contains(r)) check::fail(__FILE__, __LINE__, std::string(skin) + " list: text off the screen: " + text);
                smallest = std::min(smallest, double(r.h));
            };
            d.draw(snap, 1);
            s.canvas->on_text = nullptr;
            CHECK(d.mechjeb_shown() && smallest >= PORTRAIT_TEXT_MIN_U * u);
            const auto [x, y] = t.tap(l.items.back().face.centerx(), l.items.back().face.centery());
            const auto hit = d.mechjeb_hit(x, y);
            CHECK(hit && hit->kind == MjControl::Module && hit->index == MJ_HOME_ORDER[MJ_MODULE_COUNT - 1]);
        }
        for (int pi = 1; pi < MJ_PAGE_COUNT; ++pi) {
            const MjPage page = MjPage(pi);
            input.set_page(page);
            const int sheets = mechjeb_layout(c, page, mechjeb_path(snap), 0).sheets;
            CHECK(sheets >= 1 && sheets <= 5);
            for (int sheet = 0; sheet < sheets; ++sheet) {
                const MechJebLayout l = mechjeb_layout(c, page, mechjeb_path(snap), sheet);
                const std::string where = std::string(skin) + " " + mj_page_name(page) + fmt::str(" sheet %d", sheet + 1);
                CHECK(screen.contains(l.bar));
                // MODULES back to the list at the bar's left on every module page
                CHECK(!l.items.empty() && l.items[0].ctl.kind == MjControl::Back && l.bar.contains(l.items[0].face) &&
                      l.items[0].face.x == l.bar.x);
                for (const auto& g : l.groups) CHECK(screen.contains(g.rect) && !g.rect.collides(l.bar));
                for (size_t i = 0; i < l.groups.size(); ++i)
                    for (size_t j = i + 1; j < l.groups.size(); ++j) CHECK(!l.groups[i].rect.collides(l.groups[j].rect));
                for (size_t i = 0; i < l.items.size(); ++i) {
                    const MjItem& it = l.items[i];
                    CHECK(it.ctl.kind != MjControl::Tab);
                    if (!screen.contains(it.face)) check::fail(__FILE__, __LINE__, where + ": outside the screen: " + it.ctl.id());
                    if (it.face.h < 90 / c.pixels() - 1 || it.face.w < 90 / c.pixels() - 1)  // 90 real pixels
                        check::fail(__FILE__, __LINE__, where + ": smaller than a finger: " + it.ctl.id() + " " +
                                                            std::to_string(it.face.w) + "x" + std::to_string(it.face.h));
                    for (size_t j = i + 1; j < l.items.size(); ++j)
                        if (it.face.collides(l.items[j].face)) check::fail(__FILE__, __LINE__, where + ": overlap " + it.ctl.id());
                    const auto hit = mechjeb_hit(l, false, keypad_layout(c), it.face.centerx(), it.face.centery());
                    if (!hit || hit->id() != it.ctl.id()) check::fail(__FILE__, __LINE__, where + ": centre misses " + it.ctl.id());
                }
                // drawn: every text on the screen, at least the census floor
                double smallest = 1e9;
                std::string smallest_text;
                s.canvas->on_text = [&](const std::string& text, const Rect& r) {
                    if (!screen.contains(r)) check::fail(__FILE__, __LINE__, where + ": text off the screen: " + text);
                    if (r.h < smallest) smallest = r.h, smallest_text = text;
                };
                d.draw(snap, 2 + sheet);
                s.canvas->on_text = nullptr;
                CHECK(d.mechjeb_shown());
                if (smallest < PORTRAIT_TEXT_MIN_U * u)
                    check::fail(__FILE__, __LINE__, where + ": text below the census floor: " + smallest_text + " " +
                                                        std::to_string(smallest) + " px");
                // a tap through the rotation reaches each control
                for (const MjItem& it : l.items) {
                    const auto [x, y] = t.tap(it.face.centerx(), it.face.centery());
                    const auto hit = d.mechjeb_hit(x, y);
                    if (!hit || hit->id() != it.ctl.id()) check::fail(__FILE__, __LINE__, where + ": a tap missed " + it.ctl.id());
                }
                if (sheets > 1) input.press(MjControl{MjControl::Sheet}, snap, 2 + sheet);
            }
        }
    }
}

TEST(cockpit_small_controls_have_large_click_areas) {
    // R-028: each switch's lamp, lever and key cap are one click area; chute state and safety lamps and FULL / CUT
    // are taller.
    for (const auto& size : SIZES) {
        Screen s(size.first, size.second);
        const CockpitLayout l = cockpit_layout(*s.canvas);
        const double u = s.canvas->u;
        for (Ctl id : {Ctl::Sas, Ctl::Rcs, Ctl::Wheels, Ctl::Gear, Ctl::Lights, Ctl::Brakes, Ctl::Solar, Ctl::Antennas,
                       Ctl::Radiators, Ctl::CargoBays, Ctl::Intakes}) {
            const Rect& f = l.face[size_t(id)];
            CHECK(f.contains(l.lamp[size_t(id)]) && f.contains(l.lever[size_t(id)]));
            if (l.key[size_t(id)].w > 0) CHECK(f.contains(l.key[size_t(id)]));
            CHECK(f.w >= 11 * u - 1 && f.h >= 11 * u - 1);
            for (const Rect& part : {l.lamp[size_t(id)], l.lever[size_t(id)], l.key[size_t(id)]})
                if (part.w > 0) {
                    const auto hit = cockpit_hit(l, part.centerx(), part.centery());
                    CHECK(hit && *hit == id);
                }
        }
        for (const Rect& r : l.chute_lamps) CHECK(r.h >= 5 * u - 1 && l.recovery.contains(r));
        for (const Rect& r : l.safety_lamps) CHECK(r.h >= 5 * u - 1 && l.recovery.contains(r));
        CHECK(l.safety_lamps[0].bottom() + 2.2 * u < l.recovery.bottom());  // the parachute count below them
        for (Ctl id : {Ctl::ThrottleFull, Ctl::ThrottleCut}) {
            const Rect& f = l.face[size_t(id)];
            CHECK(f.h >= 6 * u - 1 && f.y <= l.throttle_bar.y && l.strip.contains(l.key[size_t(id)]));
        }
    }
}

TEST(instruments_scene_indicator_steps_scenes_and_covers_no_text) {
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : SIZES) {
            Screen s(size.first, size.second, skin);
            Display& d = *s.display;
            const Canvas& c = *s.canvas;
            const SceneIndicator si = scene_indicator(c, skin);
            const Rect screen(0, 0, c.w, c.h);
            CHECK(screen.contains(si.box));
            // touch targets: square arrows at least 4.3u (about 9 mm on the Pi's 15" screen), never overlapping
            for (const Rect& a : {si.prev, si.next}) CHECK(a.h >= 4.3 * c.u - 1 && a.w >= 4.3 * c.u - 1 && si.box.contains(a));
            CHECK(!si.prev.collides(si.next));
            std::vector<std::pair<std::string, Rect>> texts;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) { texts.push_back({t, r}); };
            d.set_flight_scene(FlightScene::Instruments);
            d.draw(demo(30), 2);
            s.canvas->on_text = nullptr;
            const std::string label = scene_indicator_label(*s.canvas);
            CHECK_EQ(label, "INSTRUMENTS 1/11");  // the scene's name and its position among the flight scenes
            for (const auto& [t, r] : texts)
                if (t != label && r.collides(si.box))
                    check::fail(__FILE__, __LINE__, std::string(skin) + ": text under the scene indicator: " + t);
            // The label is 3.2u (owner, 2026-12-05) and fits between the arrows in this skin's typeface and size.
            // Apollo and Steampunk bake it into cached art, so paint it again here, in the skin's face, with the hook on.
            std::optional<Rect> drawn;
            int full = 0;
            {
                const std::string sk = skin;
                TypefaceScope face(*s.canvas, sk == "apollo"      ? flight_deck_font()
                                              : sk == "steampunk" ? steam_font(false)
                                              : sk == "classic"   ? s.canvas->font_path()
                                                                  : game_skin_font(sk == "ksp2"));
                s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                    if (t == label) drawn = r;
                };
                paint_scene_indicator(*s.canvas, si, {Color{0, 0, 0}, Color{40, 40, 40}, Color{255, 255, 255}, Color{255, 255, 255}},
                                      label);
                s.canvas->on_text = nullptr;
                full = s.canvas->text_width(s.canvas->font(SCENE_INDICATOR_UNITS), label);
            }
            CHECK(drawn.has_value());
            if (drawn && (drawn->w < full - 1 || drawn->x < si.prev.right() + .3 * c.u || drawn->right() > si.next.x - .3 * c.u ||
                          !si.box.contains(*drawn)))
                check::fail(__FILE__, __LINE__, std::string(skin) + " " + std::to_string(c.h) + ": label not 3.2u or not between the arrows");
            CHECK(d.scene_step_hit(si.prev.centerx(), si.prev.centery()) == -1);
            CHECK(d.scene_step_hit(si.next.centerx(), si.next.centery()) == 1);
            CHECK(!d.scene_step_hit(si.box.centerx(), si.box.centery()));  // the name itself is not a button
            // other scenes have their ribbon and take no indicator clicks
            d.set_flight_scene(FlightScene::Cockpit);
            d.draw(demo(30), 2);
            CHECK(!d.scene_step_hit(si.prev.centerx(), si.prev.centery()));
        }
}

TEST(stale_data_tags_each_panel_and_dims_values_in_every_skin) {
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        Screen s(2520, 1680, skin);
        Display& d = *s.display;
        // the NavBall's maneuver marker (#418CFF) inside the NavBall panel, counted in pixels
        auto maneuver_pixels = [&] {
            const Rect nb = flight_layout(*s.canvas, std::string(skin) != "classic" && std::string(skin) != "steampunk").navball;
            int n = 0;
            for (int y = nb.y; y < nb.bottom(); ++y)
                for (int x = nb.x; x < nb.right(); ++x) n += s.pixel(x, y) == 0x418CFF;
            return n;
        };
        for (FlightScene scene : {FlightScene::Instruments, FlightScene::Orbit, FlightScene::Cockpit}) {
            d.set_flight_scene(scene);
            Snapshot snap = demo(30);
            std::vector<Rect> tags;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                if (t.rfind("STALE ", 0) == 0) tags.push_back(r);
            };
            d.draw(snap, snap.received + 1);  // fresh: no tag
            CHECK(tags.empty());
            const int fresh_markers = scene == FlightScene::Instruments ? maneuver_pixels() : 0;
            d.draw(snap, snap.received + 10);
            s.canvas->on_text = nullptr;
            CHECK(tags.size() >= 2);
            CHECK(!s.canvas->stale_ink);  // never left set for the next caller
            // 3.2u tags (owner, 2026-12-05)
            const int tall = s.canvas->font(STALE_TAG_UNITS, true).height();
            for (const Rect& r : tags)
                if (r.h < tall - 1) check::fail(__FILE__, __LINE__, std::string(skin) + ": STALE tag smaller than 3.2u");
            if (scene != FlightScene::Instruments) continue;
            // INSTRUMENTS: every titled left-column panel gets its tag too (RESOURCES, STAGING, ...)
            CHECK(d.left_panels().size() >= 2);
            CHECK(tags.size() == 3 + d.left_panels().size());
            for (const Rect& p : d.left_panels()) {
                bool tagged = false;
                for (const Rect& r : tags) tagged = tagged || p.contains(r);
                if (!tagged) check::fail(__FILE__, __LINE__, std::string(skin) + ": left panel without a STALE tag");
            }
            // the NavBall markers dim with the values
            if (is_retro_skin(std::string(skin))) continue;  // one hue: no #418CFF marker to count
            CHECK(fresh_markers > 0);
            CHECK_EQ(maneuver_pixels(), 0);
        }
        // Coming down: DESCENT's BURN / IMPACT chip keeps its place in the ORBIT title row, the tag steps left of it.
        d.set_flight_scene(FlightScene::Instruments);
        Snapshot down = demo_descent(3);
        std::vector<Rect> tags, countdowns;
        s.canvas->on_text = [&](const std::string& t, const Rect& r) {
            if (t.rfind("STALE ", 0) == 0) tags.push_back(r);
            if ((t.rfind("BURN ", 0) == 0 || t.rfind("IMPACT ", 0) == 0) && t.find(':') != std::string::npos) countdowns.push_back(r);
        };
        d.draw(down, down.received + 10);
        s.canvas->on_text = nullptr;
        CHECK(!tags.empty() && !countdowns.empty());
        for (const Rect& t : tags)
            for (const Rect& r : countdowns)
                if (t.collides(r)) check::fail(__FILE__, __LINE__, std::string(skin) + ": STALE tag over the DESCENT countdown");
        // KSPHMI_SHOTS: every flight scene with stale data, for review (SKIN_stale_SCENE.png, 2520x1680)
        if (const char* dir = std::getenv("KSPHMI_SHOTS")) {
            CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_stale_descent.png"));
            for (int i = 0; i < FLIGHT_SCENES; ++i) {
                d.set_flight_scene(static_cast<FlightScene>(i));
                Snapshot snap = demo(30);
                d.draw(snap, snap.received + 10);
                CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_stale_" + flight_scene_name(static_cast<FlightScene>(i)) + ".png"));
            }
        }
    }
}

TEST(cockpit_review_screenshots_on_request) {
    const char* dir = std::getenv("KSPHMI_SHOTS");
    if (!dir) return;
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        Screen s(2520, 1680, skin);
        CockpitInput input;
        s.display->set_flight_scene(FlightScene::Cockpit);
        s.display->set_cockpit_input(&input);
        const Snapshot snap = demo(1200);
        s.display->draw(snap, 1);
        CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_cockpit.png"));
        // ARM pressed, the ABORT guard lifted, a click waiting for the game and one the game refused
        input.press(Ctl::Arm, snap, 1), input.press(Ctl::Abort, snap, 1), input.press(Ctl::Gear, snap, 1.2);
        input.press(Ctl::Mode7, snap, 0);
        input.update(snap, 1.6);
        s.display->draw(snap, 1.65);
        CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_cockpit_clicks.png"));
    }
}

namespace {
/// The rects text may occupy in a MechJeb page: ribbon, page bar, groups (and the keypad when open).
std::vector<Rect> mechjeb_blocks(const MechJebLayout& l) {
    std::vector<Rect> b = {l.ribbon.ribbon, l.bar};
    for (const auto& g : l.groups) b.push_back(g.rect);
    return b;
}
}  // namespace

TEST(mechjeb_layout_fits_every_screen_and_every_control_is_hit) {
    for (const auto& size : {std::pair<int, int>{1260, 840}, {1920, 1080}, {2520, 1680}, {2940, 1846}, {1024, 768}}) {
        Screen s(size.first, size.second);
        const Rect screen(0, 0, size.first, size.second);
        for (int pi = 0; pi < MJ_PAGE_COUNT; ++pi)
            for (int path = -1; path <= 2; ++path) {
                const MjPage page = MjPage(pi);
                if (page != MjPage::Ascent && path != 0) continue;  // only Ascent Guidance depends on the path
                int values = 0, sheets = mechjeb_layout(*s.canvas, page, path).sheets;
                CHECK(sheets >= 1 && sheets <= 2);
                for (int sheet = 0; sheet < sheets; ++sheet) {
                const MechJebLayout l = mechjeb_layout(*s.canvas, page, path, sheet);
                CHECK(l.sheet == sheet && l.sheets == sheets);
                for (const MjItem& item : l.items) values += item.ctl.kind == MjControl::Value;
                int modules = 0, arms = 0;
                for (const MjItem& item : l.items) modules += item.ctl.kind == MjControl::Module, arms += item.ctl.kind == MjControl::Arm;
                CHECK_EQ(modules, MJ_MODULE_COUNT);  // the menu on every sheet
                if (sheet == 0 && page != MjPage::Menu && page != MjPage::SmartAss) CHECK_EQ(arms, 1);  // ARM on the first sheet
                const std::vector<Rect> blocks = mechjeb_blocks(l);
                for (const Rect& b : blocks) CHECK(screen.contains(b));
                for (size_t i = 0; i < l.groups.size(); ++i) {
                    CHECK(!l.groups[i].rect.collides(l.bar) && !l.groups[i].rect.collides(l.ribbon.ribbon));
                    for (size_t j = i + 1; j < l.groups.size(); ++j) CHECK(!l.groups[i].rect.collides(l.groups[j].rect));
                }
                std::vector<Rect> placed;
                for (const MjItem& item : l.items) {
                    const std::string name = item.ctl.id();
                    if (item.face.w <= 0 || item.face.h <= 0) check::fail(__FILE__, __LINE__, "control without a place: " + name);
                    bool inside = false;
                    for (const Rect& b : blocks) inside = inside || b.contains(item.face);
                    if (!inside) check::fail(__FILE__, __LINE__, "control outside its group: " + name);
                    for (const Rect& o : placed)
                        if (o.collides(item.face)) check::fail(__FILE__, __LINE__, "controls overlap: " + name);
                    placed.push_back(item.face);
                    const KeypadLayout none;
                    const auto hit = mechjeb_hit(l, false, none, item.face.centerx(), item.face.centery());
                    if (!hit || !(*hit == item.ctl)) check::fail(__FILE__, __LINE__, "not hit at its centre: " + name);
                }
                for (const Rect& r : l.flight)
                    for (const Rect& f : placed) CHECK(!r.collides(f));
                for (const MjReadout& r : l.readouts) {  // readouts: inside a group, clear of every control
                    bool inside = false;
                    for (const Rect& b : blocks) inside = inside || b.contains(r.face);
                    if (!inside) check::fail(__FILE__, __LINE__, std::string(mj_page_name(page)) + ": readout outside: " + r.key);
                    for (const Rect& f : placed)
                        if (f.collides(r.face)) check::fail(__FILE__, __LINE__, std::string(mj_page_name(page)) + ": readout overlaps: " + r.key);
                }
                for (const Rect& r : {l.status, l.notice})
                    if (r.w > 0) {
                        bool inside = false;
                        for (const Rect& b : blocks) inside = inside || b.contains(r);
                        CHECK(inside);
                        for (const Rect& f : placed) CHECK(!r.collides(f));
                    }
                // every key a page shows has a field and is in the fixture's report
                for (const MjItem& item : l.items)
                    if (!item.ctl.key.empty() && !mj_field(item.ctl.key))
                        check::fail(__FILE__, __LINE__, "no field for " + item.ctl.key);
                CHECK(!mechjeb_hit(l, false, KeypadLayout{}, 1, 1));  // the header is not a control
                }
                if (page == MjPage::Ascent)  // every setting on one of the sheets
                    CHECK_EQ(values, path == 0 || path == 2 ? 17 : path == 1 ? 14 : 12);
            }
        // the keypad: inside the screen, its keys inside it, no overlaps, each one hit; nothing else while open
        const KeypadLayout k = keypad_layout(*s.canvas);
        CHECK(screen.contains(k.rect) && k.rect.contains(k.entry));
        const MechJebLayout l = mechjeb_layout(*s.canvas, MjPage::Ascent, 0);
        for (int i = 0; i < PAD_KEYS; ++i) {
            const Rect& r = k.keys[size_t(i)];
            CHECK(k.rect.contains(r) && !r.collides(k.entry));
            for (int j = i + 1; j < PAD_KEYS; ++j) CHECK(!r.collides(k.keys[size_t(j)]));
            const auto hit = mechjeb_hit(l, true, k, r.centerx(), r.centery());
            CHECK(hit && hit->kind == MjControl::Pad && hit->index == i);
        }
        const Rect& menu = l.items[size_t(FLIGHT_SCENES)].face;  // ASCENT GUIDANCE in the menu, beside the keypad
        CHECK(!mechjeb_hit(l, true, k, menu.centerx(), menu.centery()));
    }
}

TEST(mechjeb_renders_inside_its_groups_in_every_skin) {
    const std::pair<int, int> sizes[] = {{1260, 840}, {1920, 1080}, {2520, 1680}, {2940, 1846}, {1024, 768}};
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : sizes) {
            Screen s(size.first, size.second, skin);
            Display& d = *s.display;
            MechJebInput input;
            d.set_flight_scene(FlightScene::MechJeb);
            d.set_mechjeb_input(&input);
            Snapshot snap = demo(30);
            CHECK(snap.mechjeb && snap.mechjeb->ok());
            std::vector<Rect> blocks;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                if (r.bottom() <= ribbon_layout(*s.canvas).ribbon.y) return;  // the skin's own header
                bool inside = false;
                for (const Rect& b : blocks) inside = inside || b.contains(r);
                if (!inside)
                    check::fail(__FILE__, __LINE__, std::string(skin) + " " + std::to_string(size.first) +
                                                        ": text outside its group: " + t + " at " + std::to_string(r.x) + "," + std::to_string(r.y) + " " + std::to_string(r.w) + "x" + std::to_string(r.h));
            };
            auto draw = [&](const Snapshot& sn, double now) {
                blocks = mechjeb_blocks(mechjeb_layout(*s.canvas, input.page(), mechjeb_path(sn), input.sheet()));
                if (input.keypad().is_open())  // its painted backdrop (Apollo writes frame titles on the frame line)
                    blocks.push_back(keypad_layout(*s.canvas).rect.inflate(2 * s.canvas->u, 2 * s.canvas->u));
                d.draw(sn, now);
                CHECK(d.mechjeb_shown() && !d.cockpit_shown());
            };
            draw(snap, 1);  // menu
            const MechJebLayout menu = mechjeb_layout(*s.canvas, MjPage::Menu, 0);
            const MjItem& tile = menu.items[size_t(FLIGHT_SCENES)];
            const auto hit = d.mechjeb_hit(tile.face.centerx(), tile.face.centery());
            CHECK(hit && hit->kind == MjControl::Module && hit->index == 0);
            input.press(*hit, snap, 1);
            for (int path = 0; path <= 2; ++path) {  // every path, every live state
                Snapshot sn = snap;
                auto r = std::make_shared<MechJebReport>(*snap.mechjeb);
                r->values["ascent.path"] = std::to_string(path);
                r->values["ascent.status"] = "An extremely long autopilot status line that never fits on one line";
                r->values["ascent.t_minus"] = "12";
                r->values["ascent.altitude"] = "1e12";  // off the scale
                r->values.erase("ascent.max_aoa");      // unknown
                sn.mechjeb = r;
                input.press({MjControl::Arm}, sn, 2), input.press({MjControl::Plus, 0, "ascent.inclination"}, sn, 2);
                input.press({MjControl::Flag, 0, "ascent.limit_qa"}, sn, 0);
                sn.mechjeb_reply = MechJebReply{uint32_t(path + 1), "ascent.limit_qa", "invalid value"};
                input.update(sn, 2.1);
                draw(sn, 2.2);
                input.press({MjControl::Sheet}, sn, 2.2);  // the second sheet (PAGE 2/2)
                draw(sn, 2.25);
            }
            for (int pi = int(MjPage::Maneuver); pi < MJ_PAGE_COUNT; ++pi) {  // phase 2 pages, live and long texts
                input.set_page(MjPage(pi));
                Snapshot sn = snap;
                auto r = std::make_shared<MechJebReport>(*snap.mechjeb);
                for (const char* k : {"landing.status", "rendezvous.status", "docking.status", "spaceplane.status",
                                      "maneuver.error", "target.name", "spaceplane.runway_name", "node.burn_time"})
                    r->values[k] = "An extremely long MechJeb text that never fits on one line of its group";
                r->values["translatron.mode"] = "3", r->values["node.enabled"] = "1", r->values["smartass.target"] = "6";
                r->values["target.distance"] = "1e15";  // off the scale
                r->values.erase("airplane.speed");      // unknown
                sn.mechjeb = r;
                input.press({MjControl::Arm}, sn, 2);
                draw(sn, 2.2);
                input.press({MjControl::Sheet}, sn, 2.2);  // a second sheet where the page has one
                draw(sn, 2.25);
                draw(snap, 2.3);
            }
            input.set_page(MjPage::Ascent);
            Snapshot bare = snap;  // no data, not installed, no core, error: veiled controls, no values
            bare.mechjeb.reset();
            bare.mechjeb_problem = "No such procedure KSPHMIFlight.MechJebRevision (an older KSPSerialIO.Hmi.dll)";
            draw(bare, 3);
            for (const char* head : {"v=1 rev=1 mj=missing\n", "v=1 rev=1 mj=nocore\n", "v=1 rev=1 mj=error:boom\n"}) {
                Snapshot sn = snap;
                sn.mechjeb = std::make_shared<const MechJebReport>(*parse_mechjeb_report(head));
                draw(sn, 3);
            }
            input.press({MjControl::Value, 0, "ascent.altitude"}, snap, 4);
            for (int k : {1, 2, 3, 4, 5, 6, 7, 8, 9}) input.press({MjControl::Pad, k}, snap, 4);
            input.press({MjControl::Pad, PAD_SET}, snap, 4);  // out of range: the error line
            draw(snap, 4);
            input.reset();
            s.canvas->on_text = nullptr;
            d.set_flight_scene(FlightScene::Instruments);
            d.draw(demo(30), 5);
            CHECK(!d.mechjeb_shown() && !d.mechjeb_hit(tile.face.centerx(), tile.face.centery()));
        }
}

Rect l_bar(const Canvas& c) { return mechjeb_layout(c, MjPage::Ascent, -1).bar; }

TEST(mechjeb_engaged_autopilot_chip_fits_the_page_bar) {
    // R-031: a white lit chip "AUTOPILOT ENGAGED  ·  ASCENT" (3u) replaces the version string while a module flies.
    const Snapshot base = demo(30);
    CHECK(base.mechjeb && base.mechjeb->ok());
    auto r = std::make_shared<MechJebReport>(*base.mechjeb);
    for (const char* k : {"ascent.enabled", "node.enabled", "landing.enabled", "rendezvous.enabled", "docking.enabled",
                          "spaceplane.enabled", "airplane.enabled"})
        r->values[k] = "0";
    r->values["translatron.mode"] = "0", r->values["smartass.target"] = "0", r->values["node.count"] = "2";
    CHECK(mj_autopilot_chip(*r).empty());  // planned nodes alone fly nothing
    r->values["ascent.enabled"] = "1";
    CHECK(mj_autopilot_chip(*r) == "AUTOPILOT ENGAGED  \xC2\xB7  ASCENT" && mj_module_flying(0, *r) && !mj_module_flying(1, *r));
    r->values["smartass.target"] = "6";
    const std::string both = mj_autopilot_chip(*r);
    CHECK(both == "AUTOPILOT ENGAGED  \xC2\xB7  ASCENT + SMART A.S.S.");
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : {std::pair<int, int>{1280, 800}, {1920, 1080}, {2520, 1680}}) {
            Screen s(size.first, size.second, skin);
            MechJebInput input;
            input.set_page(MjPage::Ascent);
            const bool lettered = std::string(skin) == "apollo" || std::string(skin) == "steampunk";
            s.display->set_flight_scene(FlightScene::MechJeb);
            s.display->set_mechjeb_input(&input);
            Snapshot sn = base;
            sn.mechjeb = r;
            std::map<std::string, Rect> where;
            s.canvas->on_text = [&](const std::string& t, const Rect& tr) { where[t] = tr; };
            s.display->draw(sn, 1);
            auto one = std::make_shared<MechJebReport>(*r);
            one->values["smartass.target"] = "0";
            Snapshot sn1 = base;
            sn1.mechjeb = one;
            s.display->draw(sn1, 2);
            const std::string ascent = mj_autopilot_chip(*one);
            if (!lettered && (!where.count(ascent) || !l_bar(*s.canvas).contains(where[ascent])))
                check::fail(__FILE__, __LINE__, std::string(skin) + " " + std::to_string(size.first) + ": no ASCENT chip on the bar");
            const MechJebLayout l = mechjeb_layout(*s.canvas, MjPage::Ascent, mechjeb_path(sn));
            if (!lettered) {
                CHECK(where.count(both) && l.bar.contains(where[both]));
                for (const Rect& item : {where[both]})
                    if (!l.bar.contains(item)) check::fail(__FILE__, __LINE__, std::string(skin) + ": chip off the bar");
                for (const auto& [t, tr] : where)
                    if (t.rfind("MECHJEB 2.", 0) == 0 || t.rfind("MECHJEB v", 0) == 0) check::fail(__FILE__, __LINE__, "version string shown: " + t);
            }
        }
}

TEST(mechjeb_review_screenshots_on_request) {
    const char* dir = std::getenv("KSPHMI_SHOTS");
    if (!dir) return;
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        Screen s(2520, 1680, skin);
        MechJebInput input;
        s.display->set_flight_scene(FlightScene::MechJeb);
        s.display->set_mechjeb_input(&input);
        const Snapshot snap = demo(1200);
        s.display->draw(snap, 1);
        CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_mechjeb_menu.png"));
        input.set_page(MjPage::Ascent);
        input.press({MjControl::Arm}, snap, 1), input.press({MjControl::Plus, 0, "ascent.altitude"}, snap, 1.2);
        s.display->draw(snap, 1.6);
        CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_mechjeb_ascent.png"));
        input.press({MjControl::Sheet}, snap, 1.6);
        s.display->draw(snap, 1.7);
        CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_mechjeb_ascent_sheet2.png"));
        input.set_page(MjPage::Ascent);
        input.press({MjControl::Value, 0, "ascent.altitude"}, snap, 2);
        for (int k : {9, 5, int(PAD_POINT), 5}) input.press({MjControl::Pad, k}, snap, 2);
        s.display->draw(snap, 2.1);
        CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_mechjeb_keypad.png"));
        input.press({MjControl::Pad, PAD_CANCEL}, snap, 2.2);
        for (int pi = int(MjPage::Maneuver); pi < MJ_PAGE_COUNT; ++pi) {
            input.set_page(MjPage(pi));
            s.display->draw(snap, 3 + pi);
            CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_mechjeb_" + mj_page_name(MjPage(pi)) + ".png"));
        }
    }
}

TEST(touch_portrait_mechjeb_rendezvous_holds_both_mechjeb_windows) {
    // The RENDEZVOUS page (user, 2026-12-05): MechJeb's Rendezvous Autopilot and Rendezvous Planner, every line and
    // button of both, on the touch screen and on one landscape screen.
    auto collect = [](const Canvas& c) {
        std::set<std::string> ids, readouts, groups;
        const int sheets = mechjeb_layout(c, MjPage::Rendezvous, -1, 0).sheets;
        for (int sheet = 0; sheet < sheets; ++sheet) {
            const MechJebLayout l = mechjeb_layout(c, MjPage::Rendezvous, -1, sheet);
            for (const MjItem& it : l.items)
                ids.insert(it.ctl.kind == MjControl::Action ? mj_actions()[size_t(it.ctl.index)].name : it.ctl.id());
            for (const MjReadout& r : l.readouts) readouts.insert(r.key);
            for (const auto& g : l.groups) groups.insert(g.title);
        }
        for (const char* k : {"rendezvous.engage", "rendezvous.disengage", "rendezvous.desired_distance",
                              "rendezvous.max_phasing_orbits", "rendezvous.max_closing_speed", "rendezvous.autowarp",
                              "rendezvous.align_planes", "rendezvous.establish_orbit", "rendezvous.phasing_altitude",
                              "rendezvous.hohmann", "rendezvous.match_velocities", "rendezvous.get_closer",
                              "rendezvous.remove_nodes"})
            if (!ids.count(k)) check::fail(__FILE__, __LINE__, std::string("rendezvous page lacks ") + k);
        for (const char* k : {"target.name", "rendezvous.target_pe", "rendezvous.orbit_pe", "rendezvous.relative_inclination",
                              "rendezvous.closest_approach_in", "rendezvous.closest_approach_separation",
                              "rendezvous.planner_error"})
            if (!readouts.count(k)) check::fail(__FILE__, __LINE__, std::string("rendezvous page lacks readout ") + k);
        CHECK(groups.count("AUTOPILOT") && groups.count("PLANNER"));
    };
    for (const char* skin : {"classic", "ksp2"}) {
        PortraitTouch t(skin);
        collect(*t.screen.canvas);
        Screen wide(1920, 1080, skin);
        collect(*wide.canvas);
    }
}

TEST(touch_portrait_mechjeb_review_screenshots_on_request) {
    // KSPHMI_SHOTS=DIR: the touch screen's module list (engaged, nothing to do, no MechJeb on the vessel) and the
    // RENDEZVOUS page's sheets, in every skin (demo data, no game art).
    const char* dir = std::getenv("KSPHMI_SHOTS");
    if (!dir) return;
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        PortraitTouch t(skin);
        Screen& s = t.screen;
        Display& d = *s.display;
        MechJebInput input;
        d.set_flight_scene(FlightScene::MechJeb);
        d.set_mechjeb_input(&input);
        const Snapshot snap = demo(30);
        const std::string base = std::string(dir) + "/" + skin + "_touch_mechjeb_";
        d.draw(snap, 1);
        CHECK(save_png(s.surface, base + "list.png"));
        Snapshot idle = snap;
        auto r = std::make_shared<MechJebReport>(*snap.mechjeb);
        r->values["ascent.enabled"] = "0", r->values["node.count"] = "0";
        for (const char* k : {"target.name", "target.distance", "target.speed", "node.next_in", "node.next_dv", "node.burn_time",
                              "rendezvous.same_soi", "rendezvous.target_pe", "rendezvous.target_ap", "rendezvous.orbit_pe",
                              "rendezvous.orbit_ap", "rendezvous.relative_inclination", "rendezvous.closest_approach_in",
                              "rendezvous.closest_approach_separation"})
            r->values.erase(k);
        idle.mechjeb = r;
        d.draw(idle, 2);
        CHECK(save_png(s.surface, base + "list_idle.png"));
        Snapshot nocore = snap;
        nocore.mechjeb = std::make_shared<const MechJebReport>(*parse_mechjeb_report("v=1 rev=3 mj=nocore version=2.15.3.0\n"));
        d.draw(nocore, 3);
        CHECK(save_png(s.surface, base + "nocore.png"));
        input.press({MjControl::Module, 4}, snap, 4);
        for (int sheet = 0; sheet < mechjeb_layout(*s.canvas, MjPage::Rendezvous, -1, 0).sheets; ++sheet) {
            d.draw(snap, 5 + sheet);
            CHECK(save_png(s.surface, base + fmt::str("rendezvous_%d.png", sheet + 1)));
            input.press({MjControl::Sheet}, snap, 5 + sheet);
        }
        d.draw(idle, 9);
        CHECK(save_png(s.surface, base + "rendezvous_notarget.png"));
    }
}

// Two displays (docs/hmi.rst "Two displays"): each screen's portrait canvas is a texture turned onto the landscape
// panel with SDL_RenderCopyEx(panel_dest(...)), as main.cpp's Screen::compose does (here on the software renderer).
TEST(dual_screen_portrait_canvas_turned_90_and_270_lands_on_the_panel) {
    for (int rot : {90, 270}) {
        SDL_Surface* panel = SDL_CreateRGBSurfaceWithFormat(0, 1920, 1080, 32, SDL_PIXELFORMAT_ARGB8888);
        SDL_Renderer* r = SDL_CreateSoftwareRenderer(panel);
        SDL_Texture* canvas = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, 1080, 1920);
        CHECK(canvas != nullptr);
        SDL_SetRenderTarget(r, canvas);
        SDL_SetRenderDrawColor(r, 200, 0, 0, 255);  // red canvas
        SDL_RenderClear(r);
        SDL_SetRenderDrawColor(r, 0, 0, 255, 255);  // a blue square at the canvas's top-left corner
        const SDL_Rect corner{0, 0, 100, 100};
        SDL_RenderFillRect(r, &corner);
        SDL_SetRenderDrawColor(r, 0, 255, 0, 255);  // a green strip along the canvas's bottom (the control strip)
        const SDL_Rect strip{0, 1760, 1080, 160};
        SDL_RenderFillRect(r, &strip);
        SDL_SetRenderTarget(r, nullptr);
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        SDL_RenderClear(r);
        const RotatedRect d = panel_dest(Box{0, 0, 1080, 1920}, 1920, 1080, rot);
        const SDL_FRect dst{float(d.x), float(d.y), float(d.w), float(d.h)};
        CHECK(SDL_RenderCopyExF(r, canvas, nullptr, &dst, rot, nullptr, SDL_FLIP_NONE) == 0);
        SDL_RenderFlush(r);
        auto pixel = [&](int x, int y) { return static_cast<const uint32_t*>(panel->pixels)[y * (panel->pitch / 4) + x] & 0xFFFFFF; };
        // 90: the canvas's top-left shows at the panel's top-right, its bottom (the strip) along the panel's left edge.
        // 270: the top-left at the panel's bottom-left, the strip along the right edge.
        const Point2 c = canvas_to_panel(50, 50, 1920, 1080, rot);
        CHECK_EQ(pixel(int(c.first), int(c.second)), 0x0000FFu);
        CHECK_EQ(pixel(rot == 90 ? 1870 : 50, rot == 90 ? 50 : 1030), 0x0000FFu);
        CHECK_EQ(pixel(rot == 90 ? 80 : 1840, 540), 0x00FF00u);
        CHECK_EQ(pixel(960, 540), 0xC80000u);  // the middle: the canvas, no black gap
        // Every panel pixel is covered (no letterbox of the turned picture itself).
        CHECK_EQ(pixel(0, 0) != 0, true);
        CHECK_EQ(pixel(1919, 1079) != 0, true);
        // A finger where the blue square shows maps back onto it.
        const auto [fx, fy] = finger_to_canvas(float(c.first / 1920), float(c.second / 1080), 1920, 1080, rot);
        CHECK(fx < 100 && fy < 100);
        SDL_DestroyTexture(canvas);
        SDL_DestroyRenderer(r);
        SDL_FreeSurface(panel);
    }
}

TEST(dual_screen_control_strip_paints_its_buttons_and_picker) {
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, 1080, 1920, 32, SDL_PIXELFORMAT_ARGB8888);
    SDL_Renderer* r = SDL_CreateSoftwareRenderer(surface);
    {
        Canvas c(r, 1080, 1920, false);
        const ScreenLayout l = screen_layout(1920, 1080, 90, 1.0, true);
        ControlStrip strip;
        strip.layout(l.strip, l.picker, scenes_except({FlightScene::Cockpit, FlightScene::MechJeb}));
        std::map<std::string, Rect> texts;
        c.on_text = [&](const std::string& t, const Rect& at) { texts[t] = at; };
        paint_control_strip(c, strip, StripView{FlightScene::Orbit, FlightScene::MechJeb});
        c.flush();
        auto inside = [](const Rect& t, const Box& b) {
            return t.x >= b.x && t.y >= b.y && t.right() <= b.x + b.w && t.bottom() <= b.y + b.h;
        };
        using B = ControlStrip::Button;
        CHECK(texts.count("ORBIT") && inside(texts["ORBIT"], strip.button(B::Name)));
        CHECK(texts.count("COCKPIT") && inside(texts["COCKPIT"], strip.button(B::Cockpit)));
        CHECK(texts.count("MECHJEB") && inside(texts["MECHJEB"], strip.button(B::MechJeb)));
        auto alpha = [&](int x, int y) { return static_cast<const uint32_t*>(surface->pixels)[y * (surface->pitch / 4) + x] >> 24; };
        CHECK_EQ(alpha(540, 900), 0u);    // above the strip the overlay is clear: the scene shows through
        CHECK_EQ(alpha(540, 1765), 255u); // the strip is opaque
        if (const char* dir = std::getenv("KSPHMI_SHOTS")) CHECK(save_png(surface, std::string(dir) + "/dual_touch_strip.png"));
        texts.clear();
        strip.set_picker_open(true);
        paint_control_strip(c, strip, StripView{FlightScene::Orbit, FlightScene::Cockpit});
        c.flush();
        for (FlightScene f : strip.scenes()) {
            const std::string title = strip_scene_title(f);
            CHECK(texts.count(title));
        }
        CHECK(texts.count("MAP VIEW") && texts.count("GLANCE") && texts.count("INSTRUMENTS"));
        CHECK(alpha(540, 10) > 100);  // the picker dims the scene
        if (const char* dir = std::getenv("KSPHMI_SHOTS")) CHECK(save_png(surface, std::string(dir) + "/dual_touch_picker.png"));
    }
    SDL_DestroyRenderer(r);
    SDL_FreeSurface(surface);
}

TEST(dual_screen_control_strip_stays_on_the_portrait_canvas) {
    // The touch screen's strip is laid out from the final portrait canvas: every button whole, >= 90 px, its label
    // inside it, at the real 1080x1920 and at the 608x1080 a twice-turned layout once produced (Pi, 2026-12-05).
    for (const auto& [pw, ph] : {std::pair<int, int>{1920, 1080}, std::pair<int, int>{1080, 608}}) {
        const ScreenLayout l = screen_layout(pw, ph, 90, 1.0, true);
        CHECK(l.w == ph && l.h == pw);
        SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, l.w, l.h, 32, SDL_PIXELFORMAT_ARGB8888);
        SDL_Renderer* r = SDL_CreateSoftwareRenderer(surface);
        {
            Canvas c(r, l.w, l.h, false);
            ControlStrip strip;
            strip.layout(l.strip, l.picker, scenes_except({FlightScene::Cockpit, FlightScene::MechJeb}));
            std::map<std::string, Rect> texts;
            c.on_text = [&](const std::string& t, const Rect& at) { texts[t] = at; };
            paint_control_strip(c, strip, StripView{FlightScene::Orbit, FlightScene::MechJeb});
            c.flush();
            using B = ControlStrip::Button;
            for (int i = 0; i < ControlStrip::BUTTONS; ++i) {
                const Box b = strip.button(static_cast<B>(i));
                CHECK(b.w >= 90 && b.h >= 90);
                CHECK(b.x >= 0 && b.y >= 0 && b.x + b.w <= l.w && b.y + b.h <= l.h);
                if (i > 0) CHECK(strip.button(static_cast<B>(i - 1)).x + strip.button(static_cast<B>(i - 1)).w <= b.x);
            }
            for (const auto& [text, at] : texts) CHECK(at.x >= 0 && at.right() <= l.w && at.bottom() <= l.h);
            CHECK(texts.count("COCKPIT") && texts.count("MECHJEB"));
        }
        SDL_DestroyRenderer(r);
        SDL_FreeSurface(surface);
    }
}

TEST(dual_screen_relayout_measures_the_window_not_the_scene_texture) {
    // Between frames a dual screen keeps its scene texture selected. A SIZE_CHANGED re-layout must measure the
    // panel (landscape), never that texture, so the portrait canvas comes out the same each time.
    SDL_Surface* panel = SDL_CreateRGBSurfaceWithFormat(0, 1920, 1080, 32, SDL_PIXELFORMAT_ARGB8888);
    SDL_Renderer* r = SDL_CreateSoftwareRenderer(panel);
    int w = 0, h = 0;
    CHECK(window_output_size(r, &w, &h) && w == 1920 && h == 1080);
    const ScreenLayout first = screen_layout(w, h, 90, 1.0, true);
    CHECK(first.w == 1080 && first.h == 1920 && first.scene_px_w == 1080 && first.scene_px_h == 608);
    SDL_Texture* scene = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, first.scene_px_w,
                                           first.scene_px_h);
    {
        Canvas c(r, first.scene_px_w, first.scene_px_h, false);
        c.set_screen(scene);  // as build_view leaves it
        int tw = 0, th = 0;
        SDL_GetRendererOutputSize(r, &tw, &th);
        CHECK(tw == 1080 && th == 608);  // the trap: SDL2 answers the target's size
        CHECK(window_output_size(r, &w, &h) && w == 1920 && h == 1080);
        CHECK(SDL_GetRenderTarget(r) == scene);  // and the scene texture stays selected
        const ScreenLayout again = screen_layout(w, h, 90, 1.0, true);
        CHECK(again.w == first.w && again.h == first.h && again.scene == first.scene && again.strip == first.strip);
    }
    SDL_DestroyTexture(scene);
    SDL_DestroyRenderer(r);
    SDL_FreeSurface(panel);
}

TEST(dual_screen_scene_canvas_draws_into_its_own_screen_texture) {
    // Canvas::set_screen: set_target(nullptr) (the layer cache, map caches) returns to the scene texture, never to
    // the window, so a whole Display frame lands in it.
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, 400, 400, 32, SDL_PIXELFORMAT_ARGB8888);
    SDL_Renderer* r = SDL_CreateSoftwareRenderer(surface);
    SDL_SetRenderDrawColor(r, 1, 2, 3, 255);
    SDL_RenderClear(r);
    SDL_Texture* scene = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, 320, 200);
    {
        Canvas c(r, 320, 200, false);
        c.set_screen(scene);
        Config cfg;
        Display d(cfg, c);
        d.set_flight_scene(FlightScene::Orbit);
        d.draw(demo(100), monotonic());
        SDL_Texture* other = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, 8, 8);
        c.set_target(other);
        c.set_target(nullptr);
        CHECK(SDL_GetRenderTarget(r) == scene);
        c.flush();
        SDL_DestroyTexture(other);
    }
    SDL_SetRenderTarget(r, nullptr);
    SDL_RenderFlush(r);
    // The window surface was never drawn on.
    bool untouched = true;
    for (int y = 0; y < 400; y += 7)
        for (int x = 0; x < 400; x += 7)
            untouched = untouched && (static_cast<const uint32_t*>(surface->pixels)[y * (surface->pitch / 4) + x] & 0xFFFFFF) == 0x010203u;
    CHECK(untouched);
    SDL_DestroyTexture(scene);
    SDL_DestroyRenderer(r);
    SDL_FreeSurface(surface);
}

// ------------------------------------------------- D-001 / D-002 / D-003: touch sheet, status bar, popup routing
namespace {

/// The kinds of the sheet's actions, as one string per button ("Vessel:Mode2", "MapTurn:-1,0").
std::string sheet_action_name(const SheetAction& a) {
    switch (a.kind) {
        case SheetAction::None: return "None";
        case SheetAction::Close: return "Close";
        case SheetAction::Controls: return "Controls";
        case SheetAction::Scenes: return "Scenes";
        case SheetAction::Pick: return std::string("Pick:") + flight_scene_name(a.scene);
        case SheetAction::Orbit: return "Orbit:" + std::to_string(int(a.orbit.kind));
        case SheetAction::Vessel:
            return "Vessel:" + std::to_string(int(a.vessel.kind)) + "/" + std::to_string(a.vessel.index) + (a.want_3d ? "3" : "w");
        case SheetAction::Map: return "Map:" + std::to_string(int(a.map.kind));
        case SheetAction::MapTurn: return "MapTurn:" + std::to_string(a.dx) + "," + std::to_string(a.dy);
        case SheetAction::Camera: return "Camera:" + std::to_string(int(a.camera.kind)) + "/" + std::to_string(a.camera.index);
        case SheetAction::Contracts: return "Contracts:" + std::to_string(int(a.contracts.kind));
        case SheetAction::Scansat:
            return "Scansat:" + std::to_string(int(a.scansat.kind)) + "/" + std::to_string(a.scansat.index) + "/" +
                   std::to_string(a.scansat.dx) + "," + std::to_string(a.scansat.dy);
    }
    return "?";
}

Box sheet_area_of(const ScreenLayout& l) {
    const int top = l.status.y + l.status.h;
    return Box{0, top, l.w, l.strip.y - top};
}

}  // namespace

TEST(touch_layout_keeps_a_status_bar_above_the_portrait_scene) {
    // D-002: 60 px across the top of the 1080x1920 touch canvas; the portrait scene fills the rest above the strip.
    for (const int rot : {90, 270}) {
        const ScreenLayout l = screen_layout(1920, 1080, rot, 1.0, true, true);
        CHECK_EQ(l.status.y, 0);
        CHECK_EQ(l.status.h, 60);
        CHECK_EQ(l.status.w, 1080);
        CHECK_EQ(l.scene.y, l.status.h);
        CHECK_EQ(l.scene.y + l.scene.h, l.strip.y);
        CHECK_EQ(l.scene_px_h, l.strip.y - l.status.h);
    }
    // Out of flight (landscape letterbox) and on the main screen: no bar.
    CHECK_EQ(screen_layout(1920, 1080, 90, 1.0, true, false).status.h, 0);
    CHECK_EQ(screen_layout(2520, 1680, 90, 1.0, false, true).status.h, 0);
}

TEST(touch_sheet_hits_every_button_through_both_rotations) {
    // D-001: for every main-screen scene and both tabs, each button is >= 90 px, inside the sheet, apart from the
    // others, and a finger on its centre (to the turned panel and back, rotation 90 and 270) gives its action.
    const std::vector<FlightScene> main_scenes = scenes_except({FlightScene::Cockpit, FlightScene::MechJeb});
    for (const int rot : {90, 270})
        for (const FlightScene scene : main_scenes)
            for (const TouchSheet::Tab tab : {TouchSheet::Tab::Controls, TouchSheet::Tab::Scenes}) {
                const ScreenLayout l = screen_layout(1920, 1080, rot, 1.0, true, true);
                SheetView v;
                v.main_scene = scene, v.scenes = main_scenes;
                v.cameras = {"Dock cam", "Hull cam", "Claw"}, v.camera = 1;
                TouchSheet sheet;
                CHECK(!sheet.is_open());
                sheet.open(scene, 10);
                CHECK(sheet.tab() == (TouchSheet::has_controls(scene) ? TouchSheet::Tab::Controls : TouchSheet::Tab::Scenes));
                sheet.set_tab(tab);
                const Box area = sheet_area_of(l);
                sheet.layout(area, v);
                const Box& p = sheet.panel();
                CHECK(p.y >= area.y && p.y + p.h == area.y + area.h);  // on the strip, under the status bar
                std::set<std::string> seen;
                const auto& bs = sheet.buttons();
                for (size_t i = 0; i < bs.size(); ++i) {
                    const Box& r = bs[i].r;
                    const std::string name = sheet_action_name(bs[i].action);
                    if (r.w < 90 || r.h < 90) check::fail(__FILE__, __LINE__, "small sheet button " + name);
                    CHECK(r.x >= p.x && r.y >= p.y && r.x + r.w <= p.x + p.w && r.y + r.h <= p.y + p.h);
                    for (size_t j = i + 1; j < bs.size(); ++j) {
                        const Box& o = bs[j].r;
                        CHECK(r.x + r.w <= o.x || o.x + o.w <= r.x || r.y + r.h <= o.y || o.y + o.h <= r.y);
                    }
                    const Point2 panel = canvas_to_panel(r.x + r.w / 2.0, r.y + r.h / 2.0, 1920, 1080, rot);
                    const auto [fx, fy] = finger_to_canvas(float(panel.first / 1920), float(panel.second / 1080), 1920, 1080, rot);
                    const SheetAction a = sheet.hit(fx, fy);
                    if (sheet_action_name(a) != name) check::fail(__FILE__, __LINE__, "finger missed " + name + ": " + sheet_action_name(a));
                    seen.insert(name);
                }
                CHECK(seen.count("Controls") && seen.count("Scenes") && seen.count("Close"));
                // A press above the sheet (on the dimmed cockpit) only closes it; the status bar is not the sheet's.
                CHECK(sheet.hit(540, area.y + 2).kind == (p.y > area.y + 2 ? SheetAction::Close : sheet.hit(540, area.y + 2).kind));
                CHECK(sheet.hit(540, 10).kind == SheetAction::Close);
                if (tab == TouchSheet::Tab::Scenes) {
                    for (FlightScene f : main_scenes) CHECK(seen.count(std::string("Pick:") + flight_scene_name(f)));
                    continue;
                }
                auto want = [&](const std::string& n) {
                    if (!seen.count(n)) check::fail(__FILE__, __LINE__, std::string(flight_scene_name(scene)) + " lacks " + n);
                };
                switch (scene) {
                    case FlightScene::Vessel:
                    case FlightScene::Instruments:
                        for (int i = 0; i < VESSEL_MODES; ++i) want("Vessel:1/" + std::to_string(i) + "3");
                        want("Vessel:2/03"), want("Vessel:2/0w");
                        break;
                    case FlightScene::Orbit: want("Orbit:1"), want("Orbit:2"); break;
                    case FlightScene::Map:
                        for (int k = MapHit::Follow; k <= MapHit::ZoomOut; ++k) want("Map:" + std::to_string(k));
                        want("MapTurn:0,-1"), want("MapTurn:0,1"), want("MapTurn:-1,0"), want("MapTurn:1,0");
                        break;
                    case FlightScene::Cameras:
                        want("Camera:1/0"), want("Camera:2/0");
                        for (int i = 0; i < 3; ++i) want("Camera:3/" + std::to_string(i));
                        break;
                    case FlightScene::Contracts: want("Contracts:1"), want("Contracts:2"); break;
                    case FlightScene::Scansat: {
                        using K = ScansatHit::Kind;
                        auto sat = [&](K k, int index = 0, int dx = 0, int dy = 0) {
                            want("Scansat:" + std::to_string(int(k)) + "/" + std::to_string(index) + "/" +
                                 std::to_string(dx) + "," + std::to_string(dy));
                        };
                        for (int i = 0; i < 4; ++i) sat(K::Type, i);
                        for (int i = 0; i < 3; ++i) sat(K::Projection, i), sat(K::Overlay, i);
                        for (K k : {K::Colour, K::Resource, K::Prev, K::Next, K::Vessel, K::Target, K::ZoomIn, K::ZoomOut}) sat(k);
                        sat(K::Pan, 0, 0, -1), sat(K::Pan, 0, 0, 1), sat(K::Pan, 0, -1, 0), sat(K::Pan, 0, 1, 0);
                        break;
                    }
                    default: CHECK(!sheet.notice().empty()); break;  // DOCKING, GLANCE: no controls, a notice
                }
            }
    // The 3D switch is dim (no action) in REAL / WIRE; without cameras PREV / NEXT do nothing; idle closes it.
    TouchSheet sheet;
    const ScreenLayout l = screen_layout(1920, 1080, 90, 1.0, true, true);
    SheetView v;
    v.main_scene = FlightScene::Vessel, v.vessel_3d_usable = false;
    sheet.open(v.main_scene, 0);
    sheet.layout(sheet_area_of(l), v);
    for (const SheetButton& b : sheet.buttons())
        if (b.action.kind == SheetAction::Vessel && b.action.vessel.kind == VesselHit::View)
            CHECK(b.dim && sheet.hit(b.r.x + 5, b.r.y + 5).kind == SheetAction::None);
    v.main_scene = FlightScene::Cameras;
    sheet.layout(sheet_area_of(l), v);
    CHECK(sheet.notice() == "NO CAMERAS ON THIS VESSEL");
    for (const SheetButton& b : sheet.buttons())
        if (b.action.kind == SheetAction::Camera) CHECK(sheet.hit(b.r.x + 5, b.r.y + 5).kind == SheetAction::None);
    CHECK(!sheet.expired(SHEET_IDLE_SECONDS - 1));
    sheet.touched(5);
    CHECK(!sheet.expired(SHEET_IDLE_SECONDS + 1));
    CHECK(sheet.expired(SHEET_IDLE_SECONDS + 6));
}

TEST(touch_sheet_paints_in_every_skin_overlay) {
    // The sheet is painted on the strip's overlay (plain theme colours): every label inside its button, the
    // cockpit above dimmed. KSPHMI_SHOTS writes dual_touch_sheet_SCENE.png.
    const ScreenLayout l = screen_layout(1920, 1080, 90, 1.0, true, true);
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, l.w, l.h, 32, SDL_PIXELFORMAT_ARGB8888);
    SDL_Renderer* r = SDL_CreateSoftwareRenderer(surface);
    {
        Canvas c(r, l.w, l.h, false);
        ControlStrip strip;
        const auto main_scenes = scenes_except({FlightScene::Cockpit, FlightScene::MechJeb});
        strip.layout(l.strip, l.picker, main_scenes);
        for (const FlightScene scene : {FlightScene::Map, FlightScene::Scansat, FlightScene::Vessel, FlightScene::Cameras, FlightScene::Docking}) {
            SheetView v;
            v.main_scene = scene, v.scenes = main_scenes, v.cameras = {"Dock cam", "Hull cam"}, v.camera = 0;
            TouchSheet sheet;
            sheet.open(scene, 0);
            sheet.layout(sheet_area_of(l), v);
            std::vector<std::pair<std::string, Rect>> texts;
            c.on_text = [&](const std::string& t, const Rect& at) { texts.push_back({t, at}); };
            paint_control_strip(c, strip, StripView{scene, FlightScene::Cockpit});
            texts.clear();
            paint_touch_sheet(c, sheet);
            c.flush();
            for (const SheetButton& b : sheet.buttons()) {
                if (b.label.empty()) continue;
                bool inside = false;
                for (const auto& [t, at] : texts)
                    inside = inside || (t == b.label && at.x >= b.r.x && at.right() <= b.r.x + b.r.w && at.y >= b.r.y &&
                                        at.bottom() <= b.r.y + b.r.h);
                if (!inside) check::fail(__FILE__, __LINE__, "label outside its button: " + b.label);
            }
            auto alpha = [&](int x, int y) { return static_cast<const uint32_t*>(surface->pixels)[y * (surface->pitch / 4) + x] >> 24; };
            if (sheet.panel().y > 200) CHECK(alpha(540, 100) > 100);  // the cockpit above is dimmed
            CHECK_EQ(alpha(540, sheet.panel().y + 2), 255u);
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                CHECK(save_png(surface, std::string(dir) + "/dual_touch_sheet_" + flight_scene_name(scene) + ".png"));
        }
    }
    SDL_DestroyRenderer(r);
    SDL_FreeSurface(surface);
}

TEST(touch_status_bar_shows_the_header_caution_and_link) {
    // D-002: the same caution as the main screen's header (shared order, the skin's fuel input), LIVE / STALE and
    // the SIMULATOR badge; D-003: the main screen's popup as one line, which a tap dismisses.
    const double now = 1000;
    Snapshot live = demo(1200);
    live.received = now;
    live.periapsis = 250000, live.eccentricity = .1;
    for (auto& r : live.systems->resources) r.amount = r.capacity ? *r.capacity : 0;
    TouchStatus t = touch_status(live, now, "classic", nullptr);
    CHECK_EQ(t.link, std::string("LIVE"));
    CHECK(t.link_level == Level::Normal);
    CHECK(t.caution.empty() && t.notice.empty() && !t.vessel.empty());
    Snapshot surf = live;
    surf.periapsis = -50000, surf.vertical_speed = -200;
    t = touch_status(surf, now, "ksp1", nullptr);
    CHECK_EQ(t.caution, std::string("PE SURFACE"));
    CHECK(t.caution_red);
    Snapshot atmo = live;
    atmo.periapsis = 40000;
    t = touch_status(atmo, now, "apollo", nullptr);
    CHECK_EQ(t.caution, std::string("PE ATMO"));
    CHECK(!t.caution_red);
    // Several at once: the first of the order and the count of the others, as the header shows them.
    Snapshot many = surf;
    many.eccentricity = 1.2;
    t = touch_status(many, now, "steampunk", nullptr);
    CHECK_EQ(t.caution, std::string("PE SURFACE +1"));
    // Stale: the lamp says STALE n s in amber, the caution NO DATA (first in the order).
    Snapshot old = live;
    old.received = now - 12;
    t = touch_status(old, now, "ksp2", nullptr);
    CHECK_EQ(t.link, std::string("STALE 12s"));
    CHECK(t.link_level == Level::Warn);
    CHECK(t.caution.rfind("NO DATA", 0) == 0);
    Snapshot sim = live;
    sim.source_label = "SIMULATOR";
    CHECK_EQ(touch_status(sim, now, "classic", nullptr).source, std::string("SIMULATOR"));
    // The fuel input follows the skin, as each header does: KSP1 / KSP2 judge the lowest native propellant.
    Snapshot mono = live;
    mono.systems->native_resources = true;
    for (auto& r : mono.systems->resources)
        if (r.name == "MonoPropellant") r.amount = r.capacity ? *r.capacity * .05 : 0;
    CHECK_EQ(touch_status(mono, now, "ksp1", nullptr).caution, std::string("LOW FUEL"));
    CHECK(touch_status(mono, now, "classic", nullptr).caution.empty());
    CHECK(touch_status(mono, now, "ksp1", nullptr).key() != touch_status(mono, now, "classic", nullptr).key());
    // The popup line and its tap; nothing else on the bar acts.
    ContractEvent e;
    e.seq = 1, e.kind = ContractEvent::Kind::Completed, e.contract = "Rescue Jebdorf Kerman from orbit of Kerbin.";
    t = touch_status(live, now, "classic", &e);
    CHECK(t.notice.rfind("CONTRACT COMPLETED", 0) == 0 && t.notice.find("Jebdorf") != std::string::npos && !t.notice_bad);
    const ScreenLayout l = screen_layout(1920, 1080, 90, 1.0, true, true);
    CHECK(touch_status_tap(l.status, t, 1000, 30) == StatusTap::DismissNotice);
    CHECK(touch_status_tap(l.status, t, 40, 30) == StatusTap::Nothing);
    CHECK(touch_status_tap(l.status, touch_status(live, now, "classic", nullptr), 1000, 30) == StatusTap::Nothing);
    CHECK(touch_status_tap(l.status, t, 1000, 300) == StatusTap::Nothing);
    // Painted: every text inside the bar; KSPHMI_SHOTS writes dual_touch_status_STATE.png.
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, l.w, l.h, 32, SDL_PIXELFORMAT_ARGB8888);
    SDL_Renderer* r = SDL_CreateSoftwareRenderer(surface);
    {
        Canvas c(r, l.w, l.h, false);
        const std::pair<const char*, TouchStatus> states[] = {
            {"live", touch_status(live, now, "classic", nullptr)}, {"pe_surface", touch_status(many, now, "ksp1", nullptr)},
            {"stale", touch_status(old, now, "classic", nullptr)}, {"sim_atmo", touch_status([&] { Snapshot s = atmo; s.source_label = "SIMULATOR"; return s; }(), now, "classic", nullptr)},
            {"notice", touch_status(surf, now, "classic", &e)}};
        for (const auto& [name, st] : states) {
            std::map<std::string, Rect> texts;
            c.on_text = [&](const std::string& s, const Rect& at) { texts[s] = at; };
            c.set_blend(SDL_BLENDMODE_NONE);
            c.fill_rect(0, 0, float(l.w), float(l.h), {0, 0, 0, 0});
            c.set_blend(SDL_BLENDMODE_BLEND);
            paint_touch_status(c, l.status, st);
            c.flush();
            for (const auto& [s, at] : texts)
                if (at.x < 0 || at.right() > l.w || at.y < 0 || at.bottom() > l.status.h)
                    check::fail(__FILE__, __LINE__, std::string(name) + ": outside the bar: " + s);
            CHECK(texts.count(st.link));
            if (!st.caution.empty()) CHECK(texts.count(st.caution));
            if (const char* dir = std::getenv("KSPHMI_SHOTS")) {
                SDL_Surface* bar = SDL_CreateRGBSurfaceWithFormat(0, l.w, l.status.h, 32, SDL_PIXELFORMAT_ARGB8888);
                SDL_Rect src{0, 0, l.w, l.status.h};
                SDL_SetSurfaceBlendMode(surface, SDL_BLENDMODE_NONE);
                SDL_BlitSurface(surface, &src, bar, nullptr);
                CHECK(save_png(bar, std::string(dir) + "/dual_touch_status_" + name + ".png"));
                SDL_FreeSurface(bar);
            }
        }
    }
    SDL_DestroyRenderer(r);
    SDL_FreeSurface(surface);
}

TEST(contract_popups_go_to_the_main_screen_only_in_dual_mode) {
    // D-003: the touch screen's flight canvas (touch_panel) neither draws nor queues a popup, so no press on it is
    // taken as a dismiss; the main screen and a single screen show it as before.
    ContractEvent done;
    done.seq = 1, done.kind = ContractEvent::Kind::Completed, done.contract = "Orbit the Mun.";
    const auto events = std::make_shared<const std::vector<ContractEvent>>(std::vector<ContractEvent>{done});
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        Snapshot snap = demo(0);
        snap.contract_events = events;
        snap.nav->throttle = 0;
        PortraitTouch touch(skin);
        touch.screen.display->set_flight_scene(FlightScene::Cockpit);
        std::set<std::string> seen;
        touch.screen.canvas->on_text = [&](const std::string& t, const Rect&) { seen.insert(t); };
        touch.screen.display->draw(snap, 100);
        const Canvas& tc = *touch.screen.canvas;
        for (int y = 0; y < tc.h; y += 40)
            for (int x = 0; x < tc.w; x += 40)
                if (touch.screen.display->popup_hit(x, y)) check::fail(__FILE__, __LINE__, std::string(skin) + ": touch popup hit");
        CHECK(!touch.screen.display->popup_busy() && touch.screen.display->popups().empty());
        for (const std::string& t : seen) CHECK(t.find("COMPLETED") == std::string::npos);
        // The main screen of two displays (not touch_panel) and a single screen: shown, and its line for the bar.
        Screen main(1680, 1120, skin);
        main.display->set_flight_scene(FlightScene::Instruments);
        main.display->draw(snap, 100);
        CHECK(main.display->popup_busy() && main.display->popups().shown() != nullptr);
        const bool deck = std::string(skin) == "apollo" || std::string(skin) == "ksp1" || std::string(skin) == "ksp2" || is_retro_skin(std::string(skin));
        const Rect pr = contract_popup_rect(*main.canvas, deck);
        CHECK(main.display->popup_hit(pr.centerx(), pr.centery()));
        snap.nav->throttle = .5;  // held during a burn: no line in the bar either
        main.display->draw(snap, 101);
        CHECK(main.display->popups().shown() == nullptr);
    }
}

int main(int argc, char** argv) {
    log::set_quiet(true);
    if (SDL_Init(0) != 0) return 2;
    // The waiting screens draw a planet only from the game's look cache: never this machine's own cache in tests.
    const std::string no_looks = check::make_temp_dir("ksphmi-no-looks");
    check::set_env("KSPHMI_LOOK_CACHE", no_looks);
    int rc = RUN_TESTS(argc, argv);
    check::remove_dir(no_looks);
    TTF_Quit();
    SDL_Quit();
    return rc;
}

TEST(descent_chips_never_cover_the_panel_title) {
    // The BURN / IMPACT chips covered Steampunk's centred ORBIT plate ("OI" at 2520x1680, gone at 1024x768) and the
    // end of Classic's "DESCENT" and KSP2's "ORBIT" at 1024x768 (review 2026-12-05): they start right of the title,
    // shrink to the room left and never leave the panel's title row. Every skin, the 3:2, 16:10, 16:9 and 4:3 sizes,
    // the INSTRUMENTS panel and the ORBIT scene.
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : {std::pair<int, int>{2520, 1680}, {1260, 840}, {1280, 800}, {1920, 1080}, {1024, 768}})
            for (const FlightScene scene : {FlightScene::Instruments, FlightScene::Orbit}) {
                const std::string where = std::string(skin) + " " + std::to_string(size.first) + "x" +
                                          std::to_string(size.second) + (scene == FlightScene::Orbit ? " scene" : " panel");
                Screen s(size.first, size.second, skin);
                std::vector<std::pair<std::string, Rect>> placed;  // every text of the frame, art included
                s.canvas->on_text = [&](const std::string& t, const Rect& r) { placed.push_back({t, r}); };
                s.display->set_flight_scene(scene);
                s.display->draw(demo_descent(3), monotonic());
                const Rect chip = s.display->descent_chip(), title = s.display->descent_chip_keepout();
                auto fail = [&](const std::string& what) { check::fail(__FILE__, __LINE__, where + ": " + what); };
                if (chip.w <= 0 || chip.h <= 0) {
                    fail("no BURN / IMPACT chip");
                    continue;
                }
                if (!Rect(0, 0, size.first, size.second).contains(chip)) fail("chip off screen");
                // the title the skin reported (Steampunk's whole plate) stays clear...
                // (Steampunk letters them inside the ORBIT well, under its plate, since visual QA 2026-12-06 T-02)
                const bool in_well = std::string(skin) == "steampunk" && scene == FlightScene::Instruments;
                if (scene == FlightScene::Instruments && title.w <= 0 && !in_well) fail("no panel title to keep clear of");
                if (in_well && !s.display->last_orbit_rect.contains(chip)) fail("chip outside the ORBIT well");
                if (title.w > 0 && chip.collides(title)) fail("chip on the panel title");
                // ... and so does every letter drawn this frame outside the chip (titles, body names, readouts)
                for (const auto& [t, r] : placed)
                    if (!chip.contains(r) && r.collides(chip)) fail("chip covers \"" + t + "\"");
            }
}

TEST(descent_view_in_the_panel_and_the_orbit_scene_in_every_skin) {
    // "A special view when the course is an impact" (user, 2026-12-02): the profile with the impact and the burn in
    // the ORBIT panel, the profile and the ground map in the ORBIT scene, the readouts in its data column.
    BodyLook moon;  // a grey Mun with a dark band south of the equator
    moon.width = 64, moon.height = 32, moon.hash = "a00e0001";
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 64; ++x) {
            const uint8_t v = y > 16 && y < 20 ? 40 : 150;
            moon.rgb.insert(moon.rgb.end(), {v, v, uint8_t(v + 5)});
        }
    auto looks = std::make_shared<BodyLooks>();
    (*looks)["Mun"] = std::make_shared<const BodyLook>(moon);
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : SIZES) {
            const int w = size.first, h = size.second;
            Screen s(w, h, skin);
            std::set<std::string> seen;
            std::vector<std::pair<std::string, Rect>> placed;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                seen.insert(t);
                placed.push_back({t, r});
                if (!Rect(0, 0, w, h).contains(r)) check::fail(__FILE__, __LINE__, std::string(skin) + ": off screen: " + t);
            };
            const bool lettered = std::string(skin) == "apollo" || std::string(skin) == "steampunk";
            auto has = [&](const std::string& part) {
                for (const std::string& t : seen)
                    if (t.find(part) != std::string::npos) return true;
                return false;
            };
            Snapshot snap = demo_descent(3);
            snap.body_looks = looks;
            s.display->draw(snap, monotonic());
            CHECK(s.display->last_descent.has_value());
            CHECK(s.display->last_impact_marker && s.display->last_burn_marker && s.display->last_vessel_marker);
            if (s.display->last_impact_marker && s.display->last_vessel_marker)
                CHECK(s.display->last_impact_marker->x > s.display->last_vessel_marker->x);
            CHECK(!s.display->last_descent_map);  // the panel has no room for the map
            // the countdowns sit in the panel's title row as m:ss (review R-026), the model on the bottom line
            auto clock_tag = [&](const std::string& head) {
                for (const std::string& t : seen)
                    if (t.rfind(head, 0) == 0 && t.find(':') != std::string::npos) return true;
                return false;
            };
            CHECK(clock_tag("IMPACT ") && clock_tag("BURN "));
            // ... and so do the plot's own labels: "T-1:05", never "T-1m 05s" (owner, 2026-12-05)
            auto plot_mmss = [&](const Rect& plot) {
                bool any = false;
                for (const auto& [t, r] : placed) {
                    if (!plot.contains(r)) continue;
                    const size_t at = t.find("T-");
                    if (at == std::string::npos) continue;
                    any = true;
                    if (t.find(':', at) == std::string::npos || t.find("m ", at) != std::string::npos ||
                        (t.back() == 's' && std::isdigit(static_cast<unsigned char>(t[t.size() - 2]))))
                        check::fail(__FILE__, __LINE__, std::string(skin) + ": countdown not m:ss: " + t);
                }
                return any;
            };
            CHECK(lettered || plot_mmss(s.display->last_orbit_rect));
            CHECK(lettered || (has("LANDING") && has("Midland Craters") && has("TERRAIN, NO DRAG")));
            s.display->set_flight_scene(FlightScene::Orbit);
            seen.clear(), placed.clear();
            s.display->draw(snap, monotonic());
            CHECK(s.display->last_descent_map && s.display->last_impact_marker);
            CHECK(lettered || (has("IMPACT IN") && has("SUICIDE BURN") && has("BURN TIME")));
            CHECK(lettered || plot_mmss(orbit_scene_layout(*s.canvas).view));
            // The ground map (user, 2026-12-04): relief from the terrain tiles over the whole map, the impact's and
            // the ship's positions labelled as such, the site's slope, a scale bar, the waypoints, the biomes.
            CHECK(s.display->last_descent_terrain_cover == 100);
            CHECK(lettered || (has("IMPACT 2.") && has("SHIP 2.") && has("SLOPE") && has("N") && has(" km")));
            CHECK(lettered || (has("Crater Survey") && has("Site Alpha-7") && has("Midland") && has("ELEV ")));
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                if (w == 1920) CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_descent_scene.png"));
            // Without terrain tiles (a plugin older than 0.19.12.0) the map still draws, from the body's look.
            Snapshot plain = snap;
            plain.terrain.reset();
            auto old_report = std::make_shared<DescentReport>(*snap.descent);
            old_report->terrain.reset(), old_report->sites.clear(), old_report->slope.reset();
            plain.descent = old_report;
            seen.clear();
            s.display->draw(plain, monotonic());
            CHECK(s.display->last_descent_map && s.display->last_descent_terrain_cover == -1);
            CHECK(lettered || has("GROUND: GAME COLOUR MAP, NO RELIEF"));
            // SYSTEM (numpad 9) still shows the system, not the fall.
            s.display->orbit_system = true;
            s.display->draw(snap, monotonic());
            CHECK(!s.display->last_descent_map);
            s.display->orbit_system = false;
            // Climbing away: the orbit drawing again.
            Snapshot up = snap;
            up.vertical_speed = 40;
            s.display->draw(up, monotonic());
            CHECK(!s.display->last_descent.has_value());
        }
}

TEST(contracts_scene_fits_every_screen_and_pages_every_card_once) {
    // The CONTRACTS flight scene (user, 2026-12-03): the demo's four active and two finished contracts (the shared
    // fixture), then thirty to force pages, the reasons for an empty list, every skin and size. Text stays on screen,
    // every card is inside the list on exactly one page, the cards never overlap, tabs and NEXT PAGE are hit.
    ContractsReport many = *demo_contracts_report(0);
    for (int i = 0; i < 4; ++i)
        for (size_t k = 0; k < 6; ++k) many.contracts.push_back(many.contracts[k]);
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : SIZES) {
            const int w = size.first, h = size.second;
            Screen s(w, h, skin);
            std::set<std::string> seen;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                seen.insert(t);
                if (!Rect(0, 0, w, h).contains(r)) check::fail(__FILE__, __LINE__, std::string(skin) + ": off screen: " + t);
            };
            auto has = [&](const std::string& part) {
                for (const std::string& t : seen)
                    if (t.find(part) != std::string::npos) return true;
                return false;
            };
            const bool lettered = std::string(skin) == "apollo" || std::string(skin) == "steampunk";
            s.display->set_flight_scene(FlightScene::Contracts);
            Snapshot snap = demo(0);
            CHECK(snap.contracts && snap.contracts->contracts.size() == 6);
            s.display->draw(snap, 1);
            CHECK(s.display->contracts_shown());
            CHECK(lettered || (has("Explore Duna.") && has("NO DEADLINE") && has("Zaltonic Electronics") && has("152,340")));
            if (w >= 1920) CHECK(lettered || (has("COMPLETED") && has("FAILED") && has("FUNDS -4,400")));  // finished cards
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                if (w == 1920) CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_contracts.png"));

            const ContractsSceneLayout l = contracts_scene_layout(*s.canvas);
            const Rect screen(0, 0, w, h);
            for (const Rect& r : {l.summary, l.list, l.next, l.page}) CHECK(screen.contains(r));
            CHECK(l.summary.contains(l.next) && !l.summary.collides(l.list));
            for (const Rect& cell : l.cells) CHECK(l.summary.contains(cell) && !cell.collides(l.next));
            for (int i = 0; i < FLIGHT_SCENES; ++i) {
                const Rect& t = l.ribbon.tabs[size_t(i)];
                CHECK(screen.contains(t));
                const auto hit = contracts_scene_hit(l, t.centerx(), t.centery());
                CHECK(hit && hit->kind == ContractsHit::Tab && hit->index == i);
            }
            const auto next = contracts_scene_hit(l, l.next.centerx(), l.next.centery());
            CHECK(next && next->kind == ContractsHit::NextPage);
            const auto page = s.display->contracts_hit(l.list.centerx(), l.list.centery());
            CHECK(page && page->kind == ContractsHit::NextPage);

            const auto order = contracts_by_deadline(many);
            const auto pages = contract_pages(l.list, s.canvas->u, order);
            CHECK(pages.size() > 1);
            std::map<const Contract*, int> placed;
            for (const auto& cards : pages) {
                CHECK(!cards.empty());
                for (size_t i = 0; i < cards.size(); ++i) {
                    ++placed[cards[i].contract];
                    CHECK(l.list.contains(cards[i].r));
                    CHECK(cards[i].rows >= 1 && cards[i].rows <= cards[i].contract->params.size());
                    for (size_t j = 0; j < i; ++j) CHECK(!cards[i].r.collides(cards[j].r));
                }
            }
            CHECK_EQ(placed.size(), order.size());
            for (const auto& [c, n] : placed) CHECK_EQ(n, 1);
            // Twenty contracts: a page counter, and a click turns the page.
            snap.contracts = std::make_shared<const ContractsReport>(many);
            seen.clear();
            s.display->draw(snap, 1);
            CHECK(lettered || has("PAGE 1/"));
            s.display->next_contracts_page();
            seen.clear();
            s.display->draw(snap, 1);
            CHECK(lettered || has("PAGE 2/"));
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                if (w == 1920) CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_contracts_page2.png"));
            // Why the list is empty.
            Snapshot none = snap;
            none.contracts.reset();
            none.contracts_problem = "No such procedure Contracts";
            seen.clear();
            s.display->draw(none, 1);
            CHECK(lettered || (has("NO CONTRACT DATA") && has("0.19.9.0")));
            ContractsReport sandbox;
            sandbox.mode = "sandbox";
            none.contracts = std::make_shared<const ContractsReport>(sandbox);
            seen.clear();
            s.display->draw(none, 1);
            CHECK(lettered || has("SANDBOX GAME"));
            ContractsReport empty;
            empty.mode = "career";
            none.contracts = std::make_shared<const ContractsReport>(empty);
            seen.clear();
            s.display->draw(none, 1);
            CHECK(lettered || has("NO ACTIVE CONTRACTS"));
            none.game = "ksp2";
            none.contracts.reset();
            seen.clear();
            s.display->draw(none, 1);
            CHECK(lettered || has("NO CONTRACTS IN KSP 2"));
        }
}

TEST(docking_scene_fits_every_screen_in_every_state) {
    // The DOCKING flight scene (user, 2026-12-04): the demo's approach, the last metres (lamps lit), too fast, a
    // vessel's centre of mass and every reason for an empty indicator, in every skin and size. Text stays on screen,
    // the panels stay apart, the tabs are hit, and the indicator draws the target port in its colour.
    struct Case {
        const char* name;
        std::function<void(Snapshot&)> make;
        std::vector<std::string> expect;  ///< text a skin that reports its lettering shows
    };
    const std::vector<Case> cases = {
        {"approach", [](Snapshot&) {}, {"SCALE ", "Clamp-O-Tron Docking Port  CONTROL", "Demo Station", "TARGET PORT"}},
        {"close", [](Snapshot& s) { s.docking = demo_docking(80); }, {"ALIGNED", "ROLL OK"}},
        {"fast", [](Snapshot& s) { s.docking->velocity = s.docking->position * -.5; }, {"TOO FAST"}},
        {"vessel", [](Snapshot& s) {
             s.docking->target = Docking::Target::Vessel, s.docking->facing.reset(), s.docking->bottom.reset();
             s.docking->target_state.clear();
         }, {"centre of mass (no free port)", "VESSEL CENTRE"}},
        {"no_port", [](Snapshot& s) { s.docking->own_name.clear(), s.docking->own_ports = 0; }, {"vessel centre (no docking port)"}},
        {"no_target", [](Snapshot& s) {
             Docking d;
             d.own_name = s.docking->own_name, d.own_state = "ready", d.own_ports = 1;
             s.docking = d;
         }, {"NO TARGET", "Set as Target", "FACING TARGET"}},
        {"body", [](Snapshot& s) {
             s.docking = Docking{};
             s.docking->target = Docking::Target::Body, s.docking->target_name = "Mun";
         }, {"TARGET IS A BODY: Mun"}},
        {"docked", [](Snapshot& s) { s.docking = demo_docking(90); }, {"DOCKED", "to Clamp-O-Tron Docking Port"}},
        {"reading", [](Snapshot& s) { s.docking.reset(); }, {"READING DOCKING PORTS..."}},
        {"refused", [](Snapshot& s) { s.docking.reset(), s.docking_problem = "No such procedure DockingPort_get_State"; },
         {"NO DOCKING DATA", "DockingPort_get_State"}},
        {"ksp2", [](Snapshot& s) { s.docking.reset(), s.game = "ksp2"; }, {"NO DOCKING DATA IN KSP 2"}},
    };
    const uint32_t accent = uint32_t(theme::ACCENT.r) << 16 | uint32_t(theme::ACCENT.g) << 8 | theme::ACCENT.b;
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : SIZES) {
            const int w = size.first, h = size.second;
            Screen s(w, h, skin);
            std::set<std::string> seen;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                seen.insert(t);
                if (!Rect(0, 0, w, h).contains(r)) check::fail(__FILE__, __LINE__, std::string(skin) + ": off screen: " + t);
            };
            auto has = [&](const std::string& part) {
                for (const std::string& t : seen)
                    if (t.find(part) != std::string::npos) return true;
                return false;
            };
            const bool lettered = std::string(skin) == "apollo" || std::string(skin) == "steampunk";
            s.display->set_flight_scene(FlightScene::Docking);
            const DockingSceneLayout l = docking_scene_layout(*s.canvas);
            const Rect screen(0, 0, w, h);
            const Rect panels[] = {l.view, l.ports, l.approach, l.alignment};
            for (size_t i = 0; i < std::size(panels); ++i) {
                CHECK(screen.contains(panels[i]) && !panels[i].collides(l.ribbon.ribbon));
                for (size_t j = i + 1; j < std::size(panels); ++j) CHECK(!panels[i].collides(panels[j]));
            }
            CHECK(l.view.contains(l.well));
            for (size_t i = 0; i < l.lamps.size(); ++i) {
                CHECK(screen.contains(l.lamps[i]) && l.lamps[i].h >= 3 * s.canvas->u && !l.lamps[i].collides(l.alignment));
                for (size_t j = 0; j < i; ++j) CHECK(!l.lamps[i].collides(l.lamps[j]));
            }
            // R-032: TOO FAST (last) stands 2u apart from the four good lamps.
            CHECK(l.lamps[4].x - l.lamps[3].right() >= int(1.9 * s.canvas->u));
            for (int i = 0; i < FLIGHT_SCENES; ++i) {
                const Rect& t = l.ribbon.tabs[size_t(i)];
                const auto hit = docking_scene_hit(l, t.centerx(), t.centery());
                CHECK(hit && hit->index == i);
            }
            CHECK(!docking_scene_hit(l, l.well.centerx(), l.well.centery()));
            for (const Case& c : cases) {
                Snapshot snap = demo(0);
                CHECK(snap.docking && snap.docking->geometry);
                c.make(snap);
                seen.clear();
                s.display->draw(snap, 1);
                CHECK(s.display->docking_shown());
                // bit8: a lamp legend that does not fit one row is two rows, a word each ("TOO" over "FAST")
                auto has_words = [&](const std::string& e) {
                    if (!pixel_skin(skin)) return false;
                    std::istringstream words(e);
                    for (std::string w; words >> w;)
                        if (!has(w)) return false;
                    return true;
                };
                if (!lettered)
                    for (const std::string& e : c.expect)
                        if (!has(e) && !has_words(e))
                            check::fail(__FILE__, __LINE__, std::string(skin) + " " + c.name + ": no text " + e);
                if (std::string(c.name) == "approach") {
                    bool port = false;  // the target port marker, drawn in the accent colour inside the well
                    for (int y = l.well.y; y < l.well.bottom() && !port; ++y)
                        for (int x = l.well.x; x < l.well.right() && !port; ++x) port = s.pixel(x, y) == accent;
                    CHECK(port || is_retro_skin(std::string(skin)));  // one hue: no accent colour to find
                }
                if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                    if (w == 1260 && (std::string(c.name) == "approach" || std::string(c.name) == "close" ||
                                      std::string(c.name) == "no_target"))
                        CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_docking_" + c.name + ".png"));
            }
            const auto tab = s.display->docking_hit(l.ribbon.tabs[0].centerx(), l.ribbon.tabs[0].centery());
            CHECK(tab && tab->index == 0);
        }
}

TEST(contract_popups_queue_one_after_another) {
    ContractPopups q;
    std::vector<ContractEvent> ev(3);
    for (size_t i = 0; i < ev.size(); ++i) ev[i].seq = i + 1;
    ev[1].kind = ContractEvent::Kind::ParamComplete;
    CHECK(!q.current(0));
    q.feed(&ev, 10);
    CHECK(q.current(10) && q.current(10)->seq == 1 && q.waiting() == 2);
    CHECK(q.current(19.9)->seq == 1);
    CHECK(q.current(20)->seq == 2 && q.age(21) == 1);  // a requirement: 5 s
    CHECK(q.current(25)->seq == 3);
    q.feed(&ev, 26);  // already queued once: ignored
    CHECK(q.waiting() == 0);
    q.dismiss(27);
    CHECK(!q.current(27) && q.empty());
    std::vector<ContractEvent> burst(20);
    for (size_t i = 0; i < burst.size(); ++i) burst[i].seq = 10 + i, burst[i].kind = i % 2 ? ContractEvent::Kind::ParamComplete : ContractEvent::Kind::Failed;
    q.feed(&burst, 30);
    CHECK(q.waiting() + 1 == ContractPopups::MAX_QUEUE && q.current(30)->seq == 10);
}

TEST(contract_popups_wait_during_a_burn_and_near_a_node) {
    // R-013 (owner, 2026-12-05): nothing shows or expires while held; the held popup then gets its full time.
    ContractPopups q;
    std::vector<ContractEvent> ev(2);
    ev[0].seq = 1, ev[1].seq = 2;
    q.feed(&ev, 10);
    CHECK(q.current(10) && q.current(10)->seq == 1);
    CHECK(!q.current(12, true) && !q.current(40, true) && !q.empty());  // a 30 s burn: held, nothing expires
    CHECK(q.current(41) && q.current(41)->seq == 1 && q.age(41) == 0);  // shown again from the start
    CHECK(q.current(50.9)->seq == 1 && q.current(51)->seq == 2);
    // The rule: throttle above 0, or a node less than 60 s ahead; never for a kerbal on EVA or a passed node.
    Snapshot s = demo(0);
    s.nav->throttle = 0, s.nav->node_time = 579;
    CHECK(!contract_popups_held(s));
    s.nav->throttle = .01;
    CHECK(contract_popups_held(s));
    s.nav->eva = true;
    CHECK(!contract_popups_held(s));
    s.nav->eva = false, s.nav->throttle = 0, s.nav->node_time = 59.5;
    CHECK(contract_popups_held(s));
    s.nav->node_time = 60;
    CHECK(!contract_popups_held(s));
    s.nav->node_time = -5;
    CHECK(!contract_popups_held(s));
    s.nav->node_time.reset();
    CHECK(!contract_popups_held(s));
    s.nav.reset();
    CHECK(!contract_popups_held(s));
}

TEST(contract_popups_show_over_every_flight_scene_and_go) {
    // Contract popups (user, 2026-12-04): a completed contract with its rewards, then a met requirement, over each
    // flight scene in every skin and size. The popup stays on screen and clear of the header, a click on it
    // dismisses it, the queue moves on after 10 s, and nothing is drawn or hit once it is gone. R-013: docked over
    // the VESSEL panel, its texts wrapped inside it; held while the throttle is open.
    ContractEvent done;
    done.seq = 1, done.kind = ContractEvent::Kind::Completed;
    done.contract = "Position satellite in a specific highly elliptical, polar orbit of the Mun with a long title.";
    done.funds = 73002, done.reputation = 18, done.science = 4.5;
    ContractEvent met;
    met.seq = 2, met.kind = ContractEvent::Kind::ParamComplete;
    met.contract = "Rescue Jebdorf Kerman from orbit of Kerbin.", met.param = "Recover Jebdorf Kerman on Kerbin";
    const auto events = std::make_shared<const std::vector<ContractEvent>>(std::vector<ContractEvent>{done, met});
    std::vector<std::pair<int, int>> sizes(std::begin(SIZES), std::end(SIZES));
    sizes.push_back({1280, 800});
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : sizes) {
            const int w = size.first, h = size.second;
            for (const FlightScene scene : {FlightScene::Instruments, FlightScene::Cockpit, FlightScene::Contracts}) {
                Screen s(w, h, skin);
                std::set<std::string> seen;
                const bool deck = std::string(skin) == "apollo" || std::string(skin) == "ksp1" || std::string(skin) == "ksp2" || is_retro_skin(std::string(skin));
                const Rect r = contract_popup_rect(*s.canvas, deck);
                std::map<std::string, Rect> where;
                s.canvas->on_text = [&](const std::string& t, const Rect& tr) {
                    seen.insert(t);
                    where[t] = tr;
                    if (!Rect(0, 0, w, h).contains(tr)) check::fail(__FILE__, __LINE__, std::string(skin) + ": off screen: " + t);
                };
                auto has = [&](const std::string& part) {
                    for (const std::string& t : seen)
                        if (t.find(part) != std::string::npos) return true;
                    return false;
                };
                const bool lettered = std::string(skin) == "apollo" || std::string(skin) == "steampunk";
                s.display->set_flight_scene(scene);
                Snapshot snap = demo(0);
                snap.contract_events = events;
                snap.nav->throttle = .42;  // a burn: the popups wait
                s.display->draw(snap, 99);
                CHECK(!s.display->popup_hit(r.centerx(), r.centery()) && (scene == FlightScene::Contracts || !has("COMPLETED")));
                snap.nav->throttle = 0;
                s.display->draw(snap, 100);
                CHECK(r == flight_layout(*s.canvas, deck).vessel && Rect(0, 0, w, h).contains(r));
                CHECK(s.display->popup_busy() && s.display->popup_hit(r.centerx(), r.centery()));
                CHECK(!s.display->popup_hit(r.x - 2, r.bottom() + 2));
                CHECK(lettered || (has("CONTRACT") && has("COMPLETED") && has("FUNDS +73,002") && has("REPUTATION +18")));
                for (const auto& [t, tr] : where)  // the popup's own texts stay inside the panel it covers
                    if (scene == FlightScene::Instruments)
                    if (t == "COMPLETED" || t.rfind("FUNDS +", 0) == 0 || t.rfind("REPUTATION +", 0) == 0 ||
                        t.rfind("Position", 0) == 0)
                        if (!r.contains(tr)) check::fail(__FILE__, __LINE__, std::string(skin) + " " + std::to_string(w) + ": outside the popup: " + t);
                if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                    if ((w == 1920 || w == 2520) && scene == FlightScene::Instruments)
                        CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_contract_popup" + (w == 2520 ? "_2520" : "") + ".png"));
                seen.clear();
                s.display->draw(snap, 110.5);  // 10 s on: the requirement's notice
                CHECK(lettered || (has("REQUIREMENT") && has("MET") && has("Recover Jebdorf")));
                if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                    if (w == 2520 && scene == FlightScene::Instruments)
                        CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_contract_popup_requirement_2520.png"));
                s.display->dismiss_popup(111);  // a click on it
                seen.clear();
                s.display->draw(snap, 111);
                CHECK(scene == FlightScene::Contracts || (!has("REQUIREMENT") && !has("COMPLETED")));
                CHECK(!s.display->popup_busy() && !s.display->popup_hit(r.centerx(), r.centery()));
                s.display->draw(snap, 200);  // the same events again: never shown twice
                CHECK(!s.display->popup_busy());
            }
        }
}

TEST(vessel_3d_view_draws_the_model_and_falls_back_to_the_wireframe) {
    // The real vessel in 3D (plugin 0.19.13.0; the --demo model is the synthetic Kerbal X): drawn only when allowed (a
    // GPU renderer, or vessel_3d = "on" as here in software), chosen (3D, not WIRE) and of the wireframe's revision.
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        Screen s(1920, 1080, skin);
        s.display->set_flight_scene(FlightScene::Vessel);
        Snapshot snap = demo(0);
        CHECK(snap.vessel_model && snap.vessel_wire && snap.vessel_model->revision() == snap.vessel_wire->revision);
        if (!snap.vessel_model) return;
        if (is_retro_skin(std::string(skin))) {  // one hue, strokes only: the textured 3D view is never offered there
            s.display->set_vessel_3d_allowed(true);
            for (int i = 0; i < VESSEL_MODES; ++i) {
                s.display->set_vessel_mode(static_cast<VesselMode>(i));
                s.display->draw(snap, 1);
                CHECK(!s.display->vessel_model_drawn() && !s.display->vessel_view_lamp(snap));
            }
            continue;
        }
        s.display->draw(snap, 1);
        CHECK(!s.display->vessel_model_drawn());  // not allowed: the wireframe (the default without a GPU)
        CHECK(!s.display->vessel_view_lamp(snap));
        s.display->set_vessel_3d_allowed(true);
        s.display->draw(snap, 1);
        CHECK(s.display->vessel_model_drawn());
        CHECK(!s.display->vessel_view_lamp(snap));  // REAL (the default) is always 3D: the switch stays dark
        s.display->set_vessel_mode(VesselMode::Fuel);  // a data mode: the switch lit for 3D
        CHECK(s.display->vessel_view_lamp(snap) == std::optional<bool>(true));
        s.display->set_vessel_mode(VesselMode::Real);
        CHECK(s.display->vessel_model_frame().indices.size() > 3 * 3000);
        // The drawing is filled, not a few lines: many lit pixels inside the well.
        const VesselSceneLayout l = vessel_scene_layout(*s.canvas);
        int lit = 0;
        for (int y = l.drawing.y; y < l.drawing.bottom(); y += 4)
            for (int x = l.drawing.x; x < l.drawing.right(); x += 4) {
                const uint32_t px = static_cast<const uint32_t*>(s.surface->pixels)[size_t(y) * size_t(s.surface->pitch / 4) + size_t(x)];
                lit += (px & 0xFFFFFF) != 0;
            }
        CHECK(lit > 1500);
        // Cached: a frame in the same 1/VESSEL_MODEL_HZ copies the last render, a later one renders again, and the
        // spinning drawing asks the frame loop for every tick.
        CHECK(!s.display->vessel_spinning());  // held (render tests): nothing moves between samples
        s.display->hold_vessel_spin(std::nullopt);
        s.display->draw(snap, 2);
        const int renders = s.display->vessel_model_projections();
        s.display->draw(snap, 2 + .2 / VESSEL_MODEL_HZ);
        CHECK_EQ(s.display->vessel_model_projections(), renders);
        CHECK(s.display->vessel_spinning());
        s.display->draw(snap, 2 + 1.5 / VESSEL_MODEL_HZ);
        CHECK_EQ(s.display->vessel_model_projections(), renders + 1);
        s.display->hold_vessel_spin(30);
        for (int i = 0; i < VESSEL_MODES; ++i) {
            const auto m = static_cast<VesselMode>(i);
            s.display->set_vessel_mode(m);
            s.display->draw(snap, 1);
            CHECK(s.display->vessel_model_drawn() == (m != VesselMode::Wire));  // WIRE: the wireframe only
            CHECK(s.display->vessel_view_lamp(snap).has_value() == !vessel_mode_plain(m));  // lit only for data modes
            if (const char* dir = std::getenv("KSPHMI_SHOTS")) {
                std::string name = vessel_mode_name(m);
                std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
                CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_vessel_scene_3d_" + name + ".png"));
            }
        }
        s.display->set_vessel_mode(VesselMode::Fuel);
        // The 3D switch: inside the view, clear of the key cap, the mode buttons and the drawing, and hit.
        CHECK(l.view.contains(l.view3d) && !l.view3d.collides(l.key) && !l.view3d.collides(l.drawing));
        for (const Rect& r : l.modes) CHECK(!l.view3d.collides(r));
        const auto hit = s.display->vessel_hit(l.view3d.centerx(), l.view3d.centery());
        CHECK(hit && hit->kind == VesselHit::View);
        // WIRE chosen, a model of another revision (the plugin still exporting), or none: the wireframe.
        s.display->set_vessel_view_3d(false);
        s.display->draw(snap, 1);
        CHECK(!s.display->vessel_model_drawn() && s.display->vessel_view_lamp(snap) == std::optional<bool>(false));
        s.display->set_vessel_mode(VesselMode::Real);  // REAL is the 3D model whatever the switch says
        s.display->draw(snap, 1);
        CHECK(s.display->vessel_model_drawn() && !s.display->vessel_view_lamp(snap));
        s.display->set_vessel_mode(VesselMode::Wire);  // WIRE is lines whatever the switch says
        s.display->set_vessel_view_3d(true);
        s.display->draw(snap, 1);
        CHECK(!s.display->vessel_model_drawn() && !s.display->vessel_view_lamp(snap));
        s.display->set_vessel_mode(VesselMode::Fuel);
        s.display->set_vessel_view_3d(true);
        auto other = std::make_shared<VesselModel>(*snap.vessel_model);
        other->manifest.revision += 1;
        Snapshot stale = snap;
        stale.vessel_model = other;
        s.display->draw(stale, 1);
        CHECK(!s.display->vessel_model_drawn() && !s.display->vessel_view_lamp(stale));
        Snapshot none = snap;
        none.vessel_model = nullptr;
        s.display->draw(none, 1);
        CHECK(!s.display->vessel_model_drawn());
        // The instruments screen's VESSEL panel (the skins that have one) draws it too.
        s.display->set_flight_scene(FlightScene::Instruments);
        s.display->draw(snap, 1);
        if (const char* dir = std::getenv("KSPHMI_SHOTS")) CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_vessel_panel_3d.png"));
        if (std::string(skin) == "classic" || std::string(skin) == "apollo") CHECK(s.display->vessel_model_drawn());
    }
}

TEST(vessel_scene_fits_every_screen_in_every_skin) {
    // The VESSEL flight scene (user, 2026-12-03): the side view full size with FUEL / HEAT and the data column,
    // fuel and heat, a kerbal on EVA, every skin and size: text on screen, tabs and buttons hit.
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : SIZES) {
            const int w = size.first, h = size.second;
            Screen s(w, h, skin);
            std::set<std::string> seen;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                seen.insert(t);
                if (!Rect(0, 0, w, h).contains(r)) check::fail(__FILE__, __LINE__, std::string(skin) + ": off screen: " + t);
            };
            auto has = [&](const std::string& part) {
                for (const std::string& t : seen)
                    if (t.find(part) != std::string::npos) return true;
                return false;
            };
            const bool lettered = std::string(skin) == "apollo" || std::string(skin) == "steampunk";
            s.display->set_flight_scene(FlightScene::Vessel);
            Snapshot snap = demo(0);
            s.display->draw(snap, 1);
            CHECK(s.display->vessel_scene_shown());
            CHECK(lettered || (has("PARTS") && has("HOTTEST PART") && has("TOTAL DELTA-V") && has("LIQUID FUEL")));
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                if (w == 1920) CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_vessel_scene.png"));
            s.display->set_vessel_mode(VesselMode::Heat);
            seen.clear();
            s.display->draw(snap, 1);
            CHECK(lettered || has("% OF MAX TEMP"));
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                if (w == 1920) CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_vessel_scene_heat.png"));
            s.display->set_vessel_mode(VesselMode::State);  // every data mode has its own legend
            seen.clear();
            s.display->draw(snap, 1);
            CHECK(lettered || has("ACTIVE"));
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                if (w == 1920) CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_vessel_scene_state.png"));
            s.display->set_vessel_mode(VesselMode::Fuel);
            const VesselSceneLayout l = vessel_scene_layout(*s.canvas);
            const Rect screen(0, 0, w, h);
            for (const Rect& r : {l.view, l.data, l.key, l.drawing}) CHECK(screen.contains(r));
            CHECK(!l.view.collides(l.data) && l.view.contains(l.drawing) && l.view.contains(l.key));
            for (size_t i = 0; i < l.modes.size(); ++i) {
                CHECK(screen.contains(l.modes[i]) && l.view.contains(l.modes[i]) && !l.drawing.collides(l.modes[i]));
                CHECK(!l.key.collides(l.modes[i]) && (i == 0 || !l.modes[i - 1].collides(l.modes[i])));
                const auto mode = vessel_scene_hit(l, l.modes[i].centerx(), l.modes[i].centery());
                CHECK(mode && mode->kind == VesselHit::Mode && mode->index == int(i));
            }
            for (int i = 0; i < FLIGHT_SCENES; ++i) {
                const Rect& t = l.ribbon.tabs[size_t(i)];
                CHECK(screen.contains(t));
                const auto hit = s.display->vessel_hit(t.centerx(), t.centery());
                CHECK(hit && hit->kind == VesselHit::Tab && hit->index == i);
            }
            Snapshot eva = demo(0);
            eva.vessel_type = "eva";
            seen.clear();
            s.display->draw(eva, 1);
            CHECK(lettered || (has("NAME") && !has("HOTTEST PART")));  // the kerbal, not the vessel
        }
}

TEST(map_scene_fits_every_screen_in_every_skin) {
    // The MAP VIEW flight scene (user, 2026-12-04): KSP's map from the shared fixture in 3D, every skin and size:
    // the markers KSP shows, text on screen, tabs and buttons hit, the clip restored, KSP colours kept.
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : SIZES) {
            const int w = size.first, h = size.second;
            Screen s(w, h, skin);
            std::set<std::string> seen;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                seen.insert(t);
                if (!Rect(0, 0, w, h).contains(r)) check::fail(__FILE__, __LINE__, std::string(skin) + ": off screen: " + t);
            };
            MapControl control;
            s.display->set_map_control(&control);
            s.display->set_flight_scene(FlightScene::Map);
            Snapshot snap = demo(0);
            snap.map_at = 1;  // drawn at now = 1: the fixture's own UT
            snap.contract_events.reset();
            s.display->draw(snap, 1);
            CHECK(s.display->map_shown());
            const MapFrameInfo& f = s.display->last_map();
            CHECK(f.drawn && f.source == "plugin" && f.following && f.focus == "Kerbal X");
            CHECK_NEAR(f.t, 1000000, 1e-6);
            CHECK(f.patches == 1 && f.plan == 3 && f.nodes == 1 && f.vessels >= 3 && f.vessels_total == 5);
            CHECK(f.events.size() >= 4 && f.events[0].label.rfind("NODE", 0) == 0);
            auto marked = [&](const std::string& name) {
                for (const auto& [n, p] : f.marks)
                    if (n == name) return true;
                return false;
            };
            if (!(marked("vessel") && marked("approach") && marked("Pe") && marked("target"))) {
                std::string names;
                for (const auto& [n, p] : f.marks) names += n + " ";
                check::fail(__FILE__, __LINE__, std::string(skin) + ": markers missing, drawn: " + names);
            }
            CHECK(s.canvas->clip() == Rect(0, 0, s.canvas->w, s.canvas->h));  // the view's clip is gone after the frame
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                if (w == 1920) CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_map_follow.png"));
            // FREE, the whole transfer from above Kerbin: the encounter, the Mun's ghost, the escape.
            CHECK(control.configure("free,-120,20,30000,body"));
            s.display->draw(snap, 1);
            const MapFrameInfo& g = s.display->last_map();
            CHECK(!g.following && g.focus == "Kerbin");
            bool encounter = false, escape = false, ap = false, node = false;
            for (const auto& [n, p] : g.marks) {
                encounter = encounter || n == "encounter", escape = escape || n == "escape", ap = ap || n == "Ap";
                node = node || n == "node";
                if (n != "vessel" && n.rfind("body:", 0) != 0) {
                    const Rect view = map_scene_layout(*s.canvas).viewport;
                    if (!(p.x >= view.x && p.x <= view.right() && p.y >= view.y && p.y <= view.bottom()))
                        check::fail(__FILE__, __LINE__, std::string(skin) + ": marker outside the view: " + n);
                }
            }
            CHECK(encounter && escape && ap && node);
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                if (w == 1920) CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_map_transfer.png"));
            // Close to Kerbin: the textured sphere, its triangles and the cached sphere texture.
            CHECK(control.configure("free,-100,10,1400,body"));
            s.display->draw(snap, 1);
            CHECK(s.display->last_map().spheres >= 1 &&
                  (s.display->last_map().triangles > 100 || is_retro_skin(std::string(skin))));  // terminal: a wire globe
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                if (w == 1920) CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_map_kerbin.png"));
            const MapSceneLayout l = map_scene_layout(*s.canvas);
            const Rect screen(0, 0, w, h);
            for (const Rect& r : {l.view, l.viewport, l.data, l.follow, l.free, l.focus, l.reset, l.zoom_in, l.zoom_out})
                CHECK(screen.contains(r));
            CHECK(l.view.contains(l.viewport) && !l.view.collides(l.data));
            for (const Rect* r : {&l.follow, &l.free, &l.focus, &l.reset, &l.zoom_in, &l.zoom_out}) CHECK(l.data.contains(*r));
            auto kind_at = [&](const Rect& r) {
                auto hit = s.display->map_hit(r.centerx(), r.centery());
                return hit ? hit->kind : MapHit::Tab;
            };
            CHECK(kind_at(l.follow) == MapHit::Follow && kind_at(l.free) == MapHit::Free && kind_at(l.focus) == MapHit::Focus &&
                  kind_at(l.reset) == MapHit::Reset && kind_at(l.zoom_in) == MapHit::ZoomIn &&
                  kind_at(l.zoom_out) == MapHit::ZoomOut && kind_at(l.viewport) == MapHit::View);
            for (int i = 0; i < FLIGHT_SCENES; ++i) {
                const Rect& t = l.ribbon.tabs[size_t(i)];
                CHECK(screen.contains(t));
                const auto hit = s.display->map_hit(t.centerx(), t.centery());
                CHECK(hit && hit->kind == MapHit::Tab && hit->index == i);
            }
            // An older plugin: what kRPC gives, and the scene says so.
            Snapshot old = demo(0);
            old.map.reset();
            old.map_problem = "No such procedure MapView";
            control.reset();
            s.display->draw(old, 1);
            CHECK(s.display->last_map().drawn && s.display->last_map().source == "krpc");
            CHECK(seen.count("kRPC ONLY: UPDATE KSPSerialIO.Hmi FOR KSP'S MAP DATA") == 1);
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                if (w == 1920) CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_map_krpc.png"));
            s.display->set_map_control(nullptr);
        }
}

TEST(map_view_keeps_the_focused_body_visible_without_a_look_and_under_cluster_pins) {
    // The user, 2026-12-05, approaching the Mun: MAP VIEW showed no Mun at all, only icons, the escape path and a
    // "MUN ·5" pin over where the Mun should be. A body without any colour map (no game look, no stock art) is drawn in
    // its game colour lifted to stay visible (here the game's colour is black), and no cluster pin covers the centre
    // of the focused body's disc: every skin, landscape and portrait. The shared fixture with Kerbin renamed to a
    // world without stock art and its colour black.
    std::string text(demo_map_text());
    for (size_t at = text.find("Kerbin"); at != std::string::npos; at = text.find("Kerbin", at)) text.replace(at, 6, "Tekto");
    const std::string colour = "color=4f86e0";
    CHECK(text.find(colour) != std::string::npos);
    text.replace(text.find(colour), colour.size(), "color=000000");
    auto parsed = parse_map_report(text);
    CHECK(parsed && parsed->body("Tekto") && OrbitArt::material_key("Tekto") == "tekto");
    if (!parsed) return;
    const auto report = std::make_shared<const MapReport>(std::move(*parsed));
    const std::pair<int, int> sizes[] = {{1920, 1080}, {1260, 840}, {1080, 1920}, {1680, 2520}};
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& [w, h] : sizes) {
            const std::string where = std::string(skin) + " " + std::to_string(w) + "x" + std::to_string(h);
            Screen s(w, h, skin);
            MapControl control;
            s.display->set_map_control(&control);
            s.display->set_flight_scene(FlightScene::Map);
            Snapshot snap = demo(0);
            snap.contract_events.reset();
            snap.map = report;
            snap.map_at = 1;
            auto brightness = [&](int x, int y) {
                const uint32_t p = s.pixel(std::clamp(x, 0, w - 1), std::clamp(y, 0, h - 1));
                return int((p >> 16) & 255) + int((p >> 8) & 255) + int(p & 255);
            };
            // Close: the whole disc is drawn, lit side and night side both above the black sky.
            CHECK(control.configure("free,-100,10,4000,body"));
            s.display->draw(snap, 1);
            s.canvas->flush();
            MapFrameInfo f = s.display->last_map();
            CHECK(f.focus_body == "Tekto" && f.focus_radius > 20);
            if (f.focus_radius > 20) {
                int lit = 0, total = 0;
                const double r = f.focus_radius * .8;
                for (double dy = -r; dy <= r; dy += r / 6)
                    for (double dx = -r; dx <= r; dx += r / 6) {
                        if (dx * dx + dy * dy > r * r) continue;
                        ++total;
                        lit += brightness(int(f.focus_centre.x + dx), int(f.focus_centre.y + dy)) > 36;
                    }
                const bool wire = is_retro_skin(std::string(skin));  // a wire globe: its disc is not filled
                if (!wire && !(total > 0 && lit * 10 >= total * 9))  // a few samples under the vessel's icons
                    check::fail(__FILE__, __LINE__, where + ": the body without a look is not all visible: " +
                                                        std::to_string(lit) + " of " + std::to_string(total));
            }
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                CHECK(save_png(s.surface, std::string(dir) + "/" + where.substr(0, where.find(' ')) + "_" + std::to_string(w) + "x" +
                                              std::to_string(h) + "_map_no_look.png"));
            // Far: the disc a few pixels across under the vessel's markers. The pin never covers its centre.
            CHECK(control.configure("free,-100,10,40000,body"));
            s.display->draw(snap, 1);
            s.canvas->flush();
            f = s.display->last_map();
            CHECK(f.focus_body == "Tekto" && f.focus_radius > 0 && f.focus_radius < 3 * 20);
            for (const auto& cl : f.clusters) {
                const double keep = std::max(f.focus_radius, 1.0);
                const double nx = std::clamp(double(f.focus_centre.x), double(cl.pin.x), double(cl.pin.right()));
                const double ny = std::clamp(double(f.focus_centre.y), double(cl.pin.y), double(cl.pin.bottom()));
                if (std::hypot(nx - f.focus_centre.x, ny - f.focus_centre.y) < keep)
                    check::fail(__FILE__, __LINE__, where + ": cluster pin " + cl.legend + " covers the focused body");
            }
            // The centre pixel itself shows the body (markers over a small disc are see-through), not black.
            if (!is_retro_skin(std::string(skin)) && brightness(int(f.focus_centre.x), int(f.focus_centre.y)) <= 36)
                check::fail(__FILE__, __LINE__, where + ": the focused body's centre is black");
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                CHECK(save_png(s.surface, std::string(dir) + "/" + where.substr(0, where.find(' ')) + "_" + std::to_string(w) + "x" +
                                              std::to_string(h) + "_map_small_focus.png"));
            s.display->set_map_control(nullptr);
        }
}

TEST(map_scene_shows_the_planet_and_a_suborbital_arc_near_the_surface) {
    // The user, 2026-12-04, just launched from the pad (MAP VIEW "looks weird": black space, two straight lines in a
    // V, no Kerbin). Fixtures from that game (tests/data/map_view_suborbital_v1.txt, map_view_pad_v1.txt): Kerbin
    // is always drawn (ray-cast when the eye is close), the arc stops at the surface with an IMPACT ring (no
    // periapsis inside the planet), and on the pad there is no orbit line at all.
    auto load = [](const char* name) {
        std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/" + name, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        auto r = parse_map_report(text.str());
        return r ? std::make_shared<const MapReport>(std::move(*r)) : std::shared_ptr<const MapReport>();
    };
    const auto flight = load("map_view_suborbital_v1.txt"), pad = load("map_view_pad_v1.txt");
    CHECK(flight && pad);
    if (!flight || !pad) return;
    for (const char* skin : {"classic", "ksp1", "apollo"}) {
        Screen s(1920, 1080, skin);
        MapControl control;
        s.display->set_map_control(&control);
        s.display->set_flight_scene(FlightScene::Map);
        Snapshot snap = demo(0);
        snap.contract_events.reset();
        snap.map = flight;
        snap.map_at = 1;
        auto marked = [&](const MapFrameInfo& f, const std::string& name) {
            for (const auto& [n, p] : f.marks)
                if (n == name) return true;
            return false;
        };
        auto shot = [&](const std::string& name) {
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_map_" + name + ".png"));
        };
        // FOLLOW GAME with the game in its flight view (0.19.38.0): Kerbin and the vessel's arc fill the view, seen
        // from where KSP's map framing looks (not 1200 km from the vessel: near the Mun that left a dot).
        auto fit = [](const MapReport& r) {
            const MapVessel* v = r.active();
            return v ? map_fit_distance(r, "vessel", r.body_position(v->body, r.ut), r.ut, r.camera ? r.camera->fov : 60) : 0.0;
        };
        s.display->draw(snap, 1);
        MapFrameInfo f = s.display->last_map();
        CHECK(f.drawn && f.following && f.framing && !f.game_map);
        CHECK_NEAR(f.distance / fit(*flight), 1, .02);
        CHECK(f.spheres >= 1 && f.patches == 1);
        CHECK(marked(f, "vessel") && marked(f, "body:Kerbin") && !marked(f, "Pe"));
        CHECK(!f.events.empty() && f.events[0].label == "IMPACT");
        CHECK(f.vessels_listed == 3 && f.vessels_total == 3);
        shot("suborbital_follow");
        // FREE, 60 km above the vessel: the eye is close to Kerbin, which is ray-cast and fills the view's bottom.
        CHECK(control.configure("free,90,25,60,vessel"));
        s.display->draw(snap, 1);
        f = s.display->last_map();
        CHECK(f.ray_spheres == 1 && f.spheres >= 1);
        CHECK(marked(f, "vessel") && marked(f, "impact") && marked(f, "Ap") && !marked(f, "Pe"));
        const Rect view = map_scene_layout(*s.canvas).viewport;
        int lit = 0, total = 0;
        auto* px = static_cast<const uint8_t*>(s.surface->pixels);
        for (int y = view.y + view.h * 3 / 4; y < view.bottom() - 2; y += 7)
            for (int x = view.x + 2; x < view.right() - 2; x += 7) {
                SDL_Color c{};
                SDL_GetRGB(*reinterpret_cast<const uint32_t*>(px + y * s.surface->pitch + x * 4), s.surface->format, &c.r, &c.g, &c.b);
                ++total;
                lit += c.r + c.g + c.b > 60;  // the sunlit planet, not the black sky
            }
        CHECK(total > 0 && lit > total * 9 / 10);
        shot("suborbital_close");
        // On the pad with an older plugin (flight camera, the landed vessel's patch still listed): no orbit line.
        MapControl follow;  // a fresh FOLLOW GAME (going back from FREE glides to the game's view over a moment)
        s.display->set_map_control(&follow);
        Snapshot ground = snap;
        ground.map = pad;
        s.display->draw(ground, 1);
        f = s.display->last_map();
        CHECK(f.following && f.framing && f.patches == 0 && f.events.empty());
        CHECK_NEAR(f.distance / fit(*pad), 1, .02);
        CHECK(marked(f, "vessel") && !marked(f, "impact") && f.spheres >= 1);
        shot("pad_follow");
        // The vessel on Kerbin's far side (the Pi, 2026-12-04: KSP's map framing looked at the pad through the
        // planet and MAP VIEW drew no vessel at all). KSP's MapNode fades icons behind a body to
        // MAPNODE_BEHINDBODY_OPACITY (0.5) instead of hiding them: the vessel and its Ap stay, dimmed, the arc
        // itself stays hidden behind the planet.
        CHECK(control.configure("free,-71,10,3600,vessel"));
        s.display->set_map_control(&control);
        s.display->draw(snap, 1);
        f = s.display->last_map();
        CHECK(!f.following && f.spheres >= 1);
        CHECK(marked(f, "vessel") && marked(f, "Ap"));
        CHECK(f.vessels >= 2);  // the active one and the relay beside it (the far relay is outside the view)
        shot("suborbital_far_side");
        s.display->set_map_control(nullptr);
    }
}

TEST(map_scene_draws_the_encounter_patch_where_ksp_does) {
    // The user, 2026-12-04: planning Kerbin -> Minmus with the game's map focused on Minmus, the Pi drew the Minmus
    // hyperbola far away at the moon's ghost. KSP's PatchRendering (CONIC_PATCH_DRAW_MODE 3, RELATIVE) draws a patch
    // around its body's CURRENT position when the camera focus is that body (or inside its system), and otherwise
    // where it really runs relative to the body's parent, point by point, with the body's ghost at the encounter.
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/map_view_v1.txt", std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    std::string base = text.str();
    const size_t cam = base.find("\ncamera ") + 1, cam_end = base.find('\n', cam);
    CHECK(cam > 0 && cam_end != std::string::npos);
    auto with_camera = [&](const std::string& line) {
        std::string t = base;
        t.replace(cam, cam_end - cam, line);
        auto r = parse_map_report(t);
        return r ? std::make_shared<const MapReport>(std::move(*r)) : std::shared_ptr<const MapReport>();
    };
    // 40,000 km from the Mun (or Kerbin), 60 degrees above its orbit plane.
    const std::string view = " map=1 fov=60 distance=6667 hdg=0 pitch=60 eye=0,-20000000,34641016 fwd=0,0.5,-0.866025404 "
                             "up=0,0.866025404,0.5";
    const auto mun = with_camera("camera focus=Mun kind=body" + view + " pivot=-10574292925.8,-8571224687.7,0");
    const auto kerbin = with_camera("camera focus=Kerbin kind=body" + view + " pivot=-10565458224.3,-8563103847.3,0");
    CHECK(mun && kerbin);
    if (!mun || !kerbin) return;
    Screen s(1920, 1080, "ksp1");
    MapControl control;
    s.display->set_map_control(&control);
    s.display->set_flight_scene(FlightScene::Map);
    // Nearest "Pe" pin to the Mun's own mark (pixels), or a large number.
    auto pe_near_mun = [&](const std::shared_ptr<const MapReport>& report) {
        Snapshot snap = demo(0);
        snap.contract_events.reset();
        snap.map = report;
        snap.map_at = 1;
        s.display->draw(snap, 1);
        const MapFrameInfo& f = s.display->last_map();
        std::optional<Pt> body;
        for (const auto& [n, p] : f.marks)
            if (n == "body:Mun") body = p;
        double best = 1e9;
        if (body)
            for (const auto& [n, p] : f.marks)
                if (n == "Pe") best = std::min(best, double(std::hypot(p.x - body->x, p.y - body->y)));
        return best;
    };
    CHECK(pe_near_mun(mun) < 40);     // focused on the Mun: the flyby drawn around it
    CHECK(pe_near_mun(kerbin) > 100);  // focused on Kerbin: the flyby where the Mun will be (its ghost)
    if (const char* dir = std::getenv("KSPHMI_SHOTS")) {
        pe_near_mun(mun);
        CHECK(save_png(s.surface, std::string(dir) + "/ksp1_map_flyby_mun_focus.png"));
    }
    s.display->set_map_control(nullptr);
}

TEST(map_scene_puts_the_mun_ghost_where_the_flyby_bends) {
    // The user, 2026-12-18, a Saturn V on its way to the Mun (3 patches: the Kerbin transfer, the Mun flyby, the
    // Kerbin orbit after the escape), FREE camera on the vessel: the Mun's ghost ring sat at the sphere-of-influence
    // entry, away from the flyby and its Pe. KSP draws it at the flyby's periapsis (PatchRendering UTcb = UTpe).
    // The shared fixture with its flight plan flown, 700 s after its UT (as test_core's mun_transfer_text).
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/map_view_v1.txt", std::ios::binary);
    std::string text, line;
    while (std::getline(in, line)) {
        if (line.rfind("node ", 0) == 0 || line.rfind("patch plan=0 ", 0) == 0) continue;
        if (line.rfind("v=1 ", 0) == 0) line.replace(line.find("ut=1000000"), 10, "ut=1000700");
        if (line.rfind("patch plan=1 ", 0) == 0) line.replace(0, 13, "patch plan=0 ");
        if (line.rfind("patch plan=0 i=0 ", 0) == 0) line.replace(line.find("from=maneuver"), 13, "from=initial");
        text += line + "\n";
    }
    auto parsed = parse_map_report(text);
    CHECK(parsed.has_value());
    if (!parsed) return;
    const auto report = std::make_shared<const MapReport>(std::move(*parsed));
    Screen s(1920, 1080, "ksp1");
    MapControl control;
    control.set_free(-1.0, 64 * PI / 180, 30000e3, MapControl::Focus::Vessel);  // 30 Mm out, 64 degrees up: the flyby in view
    s.display->set_map_control(&control);
    s.display->set_flight_scene(FlightScene::Map);
    Snapshot snap = demo(0);
    snap.contract_events.reset();
    snap.map = report;
    snap.map_at = 1;
    s.display->draw(snap, 1);
    const MapFrameInfo& f = s.display->last_map();
    CHECK_EQ(f.patches, 3);
    std::optional<Pt> ghost, encounter;
    for (const auto& [n, p] : f.marks) {
        if (n == "ghost:Mun") ghost = p;
        if (n == "encounter") encounter = p;
    }
    CHECK(ghost.has_value() && encounter.has_value());
    if (ghost && encounter) {
        double pe = 1e9;
        for (const auto& [n, p] : f.marks)
            if (n == "Pe") pe = std::min(pe, double(std::hypot(p.x - ghost->x, p.y - ghost->y)));
        const double entry = std::hypot(encounter->x - ghost->x, encounter->y - ghost->y);
        CHECK(pe < 20);         // the flyby's Pe hugs the ghost (179 km over a 200 km Mun)
        CHECK(entry > 2 * pe);  // and the sphere entry is well away from it
    }
    if (const char* dir = std::getenv("KSPHMI_SHOTS")) CHECK(save_png(s.surface, std::string(dir) + "/ksp1_map_mun_transfer.png"));
    s.display->set_map_control(nullptr);
}

namespace {
/// A synthetic Kerbin-like colour map (never the game's): noise continents, shallows, mountains, ice caps; alpha
/// 255 on water, 0 on land, as KSP's scaled maps keep their gloss.
std::vector<uint8_t> synthetic_planet_rgba(int w, int h) {
    // Fractal value noise in 3D (seamless on the sphere): nine octaves from continents down to 1-pixel coastlines.
    auto hash = [](int x, int y, int z, int o) {
        uint32_t v = uint32_t(x) * 73856093u ^ uint32_t(y) * 19349663u ^ uint32_t(z) * 83492791u ^ uint32_t(o) * 2654435761u;
        v ^= v >> 13, v *= 0x5bd1e995u, v ^= v >> 15;
        return double(v & 0xffffff) / double(0xffffff) * 2 - 1;
    };
    auto noise = [&](double x, double y, double z, int o) {
        const int xi = int(std::floor(x)), yi = int(std::floor(y)), zi = int(std::floor(z));
        auto fade = [](double t) { return t * t * (3 - 2 * t); };
        const double fx = fade(x - xi), fy = fade(y - yi), fz = fade(z - zi);
        double sum = 0;
        for (int c = 0; c < 8; ++c) {
            const int dx = c & 1, dy = c >> 1 & 1, dz = c >> 2 & 1;
            sum += hash(xi + dx, yi + dy, zi + dz, o) * (dx ? fx : 1 - fx) * (dy ? fy : 1 - fy) * (dz ? fz : 1 - fz);
        }
        return sum;
    };
    auto fbm = [&](double x, double y, double z, int salt) {
        double sum = 0, amp = .55, f = 1.6;
        for (int o = 0; o < 9; ++o, amp *= .52, f *= 2.03) sum += amp * noise(x * f + 17, y * f - 5, z * f + 3, o + salt);
        return sum;
    };
    std::vector<uint8_t> out(size_t(w) * size_t(h) * 4);
    for (int y = 0; y < h; ++y) {
        const double lat = 3.14159265 / 2 - (y + .5) / h * 3.14159265;
        for (int x = 0; x < w; ++x) {
            const double lon = (x + .5) / w * 6.2831853;
            const double px = std::cos(lat) * std::cos(lon), py = std::cos(lat) * std::sin(lon), pz = std::sin(lat);
            const double f = fbm(px, py, pz, 0) * 1.6, g = fbm(px, py, pz, 40);
            uint8_t r, gr, b, a;
            if (std::fabs(lat) > 1.30 + .05 * g) {
                r = 235, gr = 240, b = 245, a = 0;  // ice
            } else if (f > .05) {
                // Green lowlands, tan dry land, grey-white mountains.
                const double t = std::clamp(g * 1.4 + .5, 0.0, 1.0), high = std::clamp((f - .7) * 1.6, 0.0, 1.0);
                const double lr = 55 + 95 * t, lg = 110 + 25 * t, lb = 40 + 50 * t;
                r = uint8_t(lr + (175 - lr) * high), gr = uint8_t(lg + (170 - lg) * high), b = uint8_t(lb + (165 - lb) * high);
                a = 0;
            } else {
                const double shallow = std::clamp((f + .15) * 5, 0.0, 1.0);
                r = uint8_t(18 + 30 * shallow), gr = uint8_t(48 + 70 * shallow), b = uint8_t(105 + 60 * shallow);
                a = 255;
            }
            uint8_t* p = &out[(size_t(y) * w + x) * 4];
            p[0] = r, p[1] = gr, p[2] = b, p[3] = a;
        }
    }
    return out;
}
}  // namespace

TEST(map_view_draws_the_games_detail_look_with_lit_oceans) {
    // "In MAP VIEW Kerbin looks horrible; in the game it looks perfect" (user, 2026-12-04): the Pi drew a 256 x 128
    // map (or the stock illustration smeared into a map). Now the game's detail look (2048 x 1024 there; 1024 x 512
    // of synthetic land and sea here) with a soft sun glint on the water. KSPHMI_SHOTS keeps before / after frames.
    const int W = 1024, H = 512;
    const std::vector<uint8_t> rgba = synthetic_planet_rgba(W, H);
    BodyLook small;  // what the Pi had: the small look only
    small.width = 256, small.height = 128, small.hash = "5ma11000";
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 256; ++x)
            for (int k = 0; k < 3; ++k) {
                int sum = 0;
                for (int yy = 0; yy < 4; ++yy)
                    for (int xx = 0; xx < 4; ++xx) sum += rgba[(size_t(y * 4 + yy) * W + size_t(x * 4 + xx)) * 4 + size_t(k)];
                small.rgb.push_back(uint8_t(sum / 16));
            }
    auto looks = std::make_shared<BodyLooks>();
    (*looks)["Kerbin"] = std::make_shared<const BodyLook>(small);
    BodyDetail detail;
    detail.width = W, detail.height = H, detail.hash = "de7a1100";
    for (size_t i = 0; i < size_t(W) * H; ++i) {
        detail.argb.push_back(0xff000000u | uint32_t(rgba[i * 4]) << 16 | uint32_t(rgba[i * 4 + 1]) << 8 | rgba[i * 4 + 2]);
        detail.gloss.push_back(rgba[i * 4 + 3]);
    }
    auto details = std::make_shared<BodyDetails>();
    (*details)["Kerbin"] = std::make_shared<const BodyDetail>(detail);
    if (const char* dir = std::getenv("KSPHMI_SHOTS"))  // the synthetic map itself
        if (SDL_Surface* map = SDL_CreateRGBSurfaceWithFormatFrom(detail.argb.data(), W, H, 32, W * 4, SDL_PIXELFORMAT_ARGB8888)) {
            CHECK(save_png(map, std::string(dir) + "/synthetic_look_map.png"));
            SDL_FreeSurface(map);
        }
    const auto saved_looks = OrbitArt::looks();
    for (const char* skin : {"ksp1", "classic"}) {
        Screen s(1920, 1080, skin);
        MapControl control;
        s.display->set_map_control(&control);
        s.display->set_flight_scene(FlightScene::Map);
        Snapshot snap = demo(0);
        snap.contract_events.reset();
        snap.map_at = 1;
        snap.body_looks = looks;
        OrbitArt::set_details(std::make_shared<BodyDetails>());
        const Rect viewport = map_scene_layout(*s.canvas).viewport;
        // Detail (sum of colour steps between neighbours) and glint (bright, white-blue pixels) on the planet: the
        // middle of the view, where FREE's body focus puts it.
        const Rect view(viewport.centerx() - 200, viewport.centery() - 200, 400, 400);
        auto measure = [&](double* edges, int* glints) {
            *edges = 0, *glints = 0;
            for (int y = view.y; y < view.bottom(); ++y)
                for (int x = view.x; x + 1 < view.right(); ++x) {
                    const uint32_t p = s.pixel(x, y), q = s.pixel(x + 1, y);
                    const int r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
                    *edges += std::abs(int(p & 255) - int(q & 255)) + std::abs(int(p >> 8 & 255) - int(q >> 8 & 255));
                    *glints += b > 175 && g > 130 && r > 90 && b >= r;
                }
        };
        auto shot = [&](const std::string& name) {
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_map_look_" + name + ".png"));
        };
        for (const char* camera : {"free,80,10,1400,body", "free,60,5,1000,body"}) {
            const std::string tag = std::string(camera).find(",1000,") != std::string::npos ? "close" : "far";
            CHECK(control.configure(camera));
            OrbitArt::set_details(std::make_shared<BodyDetails>());
            s.display->draw(snap, 1);
            double edges_before = 0;
            int glints_before = 0;
            measure(&edges_before, &glints_before);
            shot(tag + "_before");
            const auto asked = wanted_body_details(monotonic());
            CHECK(std::find(asked.begin(), asked.end(), "Kerbin") != asked.end());  // MAP VIEW asks for it
            snap.body_details = details;
            s.display->draw(snap, 1);
            snap.body_details.reset();
            double edges_after = 0;
            int glints_after = 0;
            measure(&edges_after, &glints_after);
            shot(tag + "_after");
            CHECK(s.display->last_map().spheres >= 1);
            if (tag == "close") CHECK(s.display->last_map().ray_spheres == 1);
            if (!(edges_after > edges_before * 1.3))
                check::fail(__FILE__, __LINE__, std::string(skin) + " " + tag + ": no sharper with the detail look: " +
                                                    std::to_string(edges_before) + " -> " + std::to_string(edges_after));
            if (!(glints_after > glints_before + 40))
                check::fail(__FILE__, __LINE__, std::string(skin) + " " + tag + ": no glint on the water: " +
                                                    std::to_string(glints_before) + " -> " + std::to_string(glints_after));
        }
        s.display->set_map_control(nullptr);
    }
    OrbitArt::set_details(nullptr);
    OrbitArt::set_looks(saved_looks);
}

TEST(map_view_sphere_off_axis_is_whole_and_has_no_inner_rim) {
    // The Pi, 2026-12-04, orbiting Minmus (tests/data/map_view_minmus_v1.txt, FOLLOW GAME 308 km, 60 degree field):
    // the textured disc was cut by straight vertical edges and a dark circle sat inside it. Off the view's axis a
    // sphere projects to an ellipse larger than its angular radius; the rim, the halo and the cached square were a
    // circle of the angular radius. Now they follow the projected limb: no column where many rows stop at once.
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/map_view_minmus_v1.txt", std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    auto report = parse_map_report(text.str());
    CHECK(report.has_value());
    if (!report) return;
    const auto map = std::make_shared<const MapReport>(std::move(*report));
    for (const char* skin : {"ksp1", "classic"}) {
        Screen s(1920, 1080, skin);  // the Pi's size: the sphere goes through its cached texture
        MapControl control;
        s.display->set_map_control(&control);
        s.display->set_flight_scene(FlightScene::Map);
        Snapshot snap = demo(0);
        snap.contract_events.reset();
        snap.map = map;
        snap.map_at = 1;
        snap.map_camera.reset();
        s.display->draw(snap, 1);
        const MapFrameInfo& f = s.display->last_map();
        std::optional<Pt> at;
        for (const auto& [n, p] : f.marks)
            if (n == "body:Minmus") at = p;
        CHECK(at.has_value() && f.spheres >= 1);
        if (!at) continue;
        if (const char* dir = std::getenv("KSPHMI_SHOTS")) CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_map_minmus.png"));
        auto lit = [&](int x, int y) {
            const uint32_t p = s.pixel(x, y);
            return (p >> 16 & 255) + (p >> 8 & 255) + (p & 255) > 150;
        };
        // Rays from the centre: where the disc ends (dark sky), and any thin dark ring well inside it.
        auto luma = [&](double x, double y) {
            const uint32_t p = s.pixel(int(x), int(y));
            return .3 * (p >> 16 & 255) + .59 * (p >> 8 & 255) + .11 * (p & 255);
        };
        int rings = 0;
        double shortest = 1e9, longest = 0;
        for (int k = 0; k < 24; ++k) {
            const double a = 6.283185307179586 * k / 24, dx = std::cos(a), dy = std::sin(a);
            std::vector<double> b;
            for (int r = 0; r < 260; ++r) b.push_back(luma(at->x + dx * r, at->y + dy * r));
            int edge = 0;
            while (edge + 3 < int(b.size()) && !(b[size_t(edge)] < 25 && b[size_t(edge) + 1] < 25 && b[size_t(edge) + 2] < 25)) ++edge;
            shortest = std::min(shortest, double(edge)), longest = std::max(longest, double(edge));
            for (int r = 10; r + 6 < edge; ++r)
                if (b[size_t(r)] < .7 * std::min(b[size_t(r - 3)], b[size_t(r + 3)]) && b[size_t(r)] < .7 * std::min(b[size_t(r - 4)], b[size_t(r + 4)])) {
                    ++rings;
                    break;
                }
        }
        CHECK(shortest > 60);  // the disc is there all round
        if (rings > 3) check::fail(__FILE__, __LINE__, std::string(skin) + ": a dark circle inside the disc on " + std::to_string(rings) + " of 24 rays");
        s.display->set_map_control(nullptr);
    }
}

TEST(map_view_draws_the_games_relief_lit_by_the_sun) {
    // "Bodies must be real 3D bodies: Minmus' surface is not flat" (user, 2026-12-04). A synthetic relief (never the
    // game's): rolling highlands up to 4 km and 60 craters, on the Minmus dump (FOLLOW GAME, 308 km). With it the
    // light comes per texel from the terrain's slopes and the outline carries the mountains (true scale).
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/map_view_minmus_v1.txt", std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    auto report = parse_map_report(text.str());
    CHECK(report.has_value());
    if (!report) return;
    const auto map = std::make_shared<const MapReport>(std::move(*report));
    const int W = 512, H = 256;
    std::vector<int16_t> heights(size_t(W) * H);
    uint32_t seed = 7;
    auto rnd = [&] {
        seed = seed * 1664525u + 1013904223u;
        return double(seed >> 8) / double(1u << 24);
    };
    struct Crater {
        double lat, lon, r, depth;
    };
    std::vector<Crater> craters;
    for (int i = 0; i < 60; ++i) craters.push_back({std::asin(rnd() * 2 - 1), rnd() * 2 * PI - PI, .04 + .2 * rnd() * rnd(), 800 + 2500 * rnd()});
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const double lat = PI / 2 - (y + .5) / H * PI, lon = -PI + (x + .5) / W * 2 * PI;
            double h = 1500 + 1200 * std::sin(3 * lon + 1) * std::cos(2 * lat) + 900 * std::sin(5 * lat + 2 * lon);
            for (const Crater& k : craters) {
                const double d = std::acos(std::clamp(std::sin(lat) * std::sin(k.lat) + std::cos(lat) * std::cos(k.lat) * std::cos(lon - k.lon), -1.0, 1.0)) / k.r;
                if (d < 1.3) h += d < 1 ? -k.depth * (1 - d * d) + k.depth * .25 : k.depth * .25 * (1.3 - d) / .3;
            }
            heights[size_t(y) * W + size_t(x)] = int16_t(std::clamp(h, -30000.0, 30000.0));
        }
    std::string bytes;
    for (int16_t h : heights) bytes += char(uint16_t(h) & 255), bytes += char(uint16_t(h) >> 8);
    static const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string b64;
    for (size_t i = 0; i < bytes.size(); i += 3) {
        const uint32_t n = uint32_t(uint8_t(bytes[i])) << 16 | (i + 1 < bytes.size() ? uint32_t(uint8_t(bytes[i + 1])) << 8 : 0) |
                           (i + 2 < bytes.size() ? uint8_t(bytes[i + 2]) : 0);
        b64 += A[n >> 18 & 63], b64 += A[n >> 12 & 63];
        b64 += i + 1 < bytes.size() ? A[n >> 6 & 63] : '=';
        b64 += i + 2 < bytes.size() ? A[n & 63] : '=';
    }
    auto relief = parse_body_relief("v1 relief Minmus 512 256 5e1f0001 0 " + b64, 60000);
    CHECK(relief.has_value());
    if (!relief) return;
    auto reliefs = std::make_shared<BodyReliefs>();
    (*reliefs)["Minmus"] = std::make_shared<const BodyRelief>(std::move(*relief));
    // One colour map before and after (a plain synthetic look): only the light may change. Without a look the relief
    // also colours the map (0.19.22.0), smoother than the stock illustration it replaces.
    auto looks = std::make_shared<BodyLooks>();
    {
        BodyLook plain;
        plain.width = 64, plain.height = 32, plain.hash = "9a1e0001";
        for (int i = 0; i < 64 * 32; ++i) plain.rgb.insert(plain.rgb.end(), {150, 160, 150});
        (*looks)["Minmus"] = std::make_shared<const BodyLook>(plain);
    }
    for (const char* skin : {"ksp1", "classic"}) {
        Screen s(1920, 1080, skin);
        MapControl control;
        s.display->set_map_control(&control);
        s.display->set_flight_scene(FlightScene::Map);
        Snapshot snap = demo(0);
        snap.contract_events.reset();
        snap.map = map;
        snap.map_at = 1;
        snap.map_camera.reset();
        snap.body_looks = looks;
        // The contrast inside the disc: the mean step between neighbouring pixels near the Minmus mark.
        auto contrast = [&] {
            const MapFrameInfo& f = s.display->last_map();
            std::optional<Pt> at;
            for (const auto& [n, p] : f.marks)
                if (n == "body:Minmus") at = p;
            if (!at) return -1.0;
            double sum = 0;
            int count = 0;
            for (int y = int(at->y) - 60; y < int(at->y) + 60; ++y)
                for (int x = int(at->x) - 60; x < int(at->x) + 60; ++x) {
                    const uint32_t p = s.pixel(x, y), q = s.pixel(x, y + 1);
                    sum += std::abs(int(p >> 8 & 255) - int(q >> 8 & 255)), ++count;
                }
            return sum / count;
        };
        auto shot = [&](const std::string& name) {
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_map_relief_" + name + ".png"));
        };
        OrbitArt::set_reliefs(std::make_shared<BodyReliefs>());
        s.display->draw(snap, 1);
        const double smooth = contrast();
        shot("before");
        snap.body_reliefs = reliefs;
        s.display->draw(snap, 1);
        const double rough = contrast();
        shot("after");
        CHECK(smooth >= 0);
        if (!(rough > smooth * 1.1 + .2))
            check::fail(__FILE__, __LINE__, std::string(skin) + ": no relief in the light: " + std::to_string(smooth) + " -> " + std::to_string(rough));
        // Close: ray-cast, the same relief per pixel.
        CHECK(control.configure("free,-140,20,100,body"));
        snap.body_reliefs = nullptr;
        OrbitArt::set_reliefs(std::make_shared<BodyReliefs>());
        s.display->draw(snap, 1);
        shot("close_before");
        snap.body_reliefs = reliefs;
        s.display->draw(snap, 1);
        CHECK(s.display->last_map().ray_spheres == 1);
        shot("close_after");
        s.display->set_map_control(nullptr);
    }
    OrbitArt::set_reliefs(nullptr);
    OrbitArt::set_looks(nullptr);
}

TEST(texture_memory_stays_flat_across_scenes_and_map_cameras) {
    // The Pi, 2026-12-04: 4 GB of GPU buffers after 50 minutes of MAP VIEW and VESSEL 3D, then failed allocations.
    // MAP VIEW's sphere caches were render targets sized to the sphere's square, so every zoom or camera step made a
    // new target size (SDL's GL renderers keep one framebuffer per size, holding the last texture drawn into it).
    // Now: one view-sized target per cached body, at most three, freed with the scene; the totals repeat each cycle.
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/map_view_suborbital_v1.txt", std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    auto report = parse_map_report(text.str());
    CHECK(report.has_value());
    if (!report) return;
    const auto map = std::make_shared<const MapReport>(std::move(*report));
    for (const char* skin : {"classic", "ksp1", "apollo"}) {
        Screen s(1260, 840, skin);
        MapControl control;
        s.display->set_map_control(&control);
        Snapshot snap = demo(0);
        snap.contract_events.reset();
        snap.map = map;
        snap.map_at = 1;
        const gpu::Stats start = gpu::stats();
        gpu::Stats after_first{};
        double now = 1;
        for (int cycle = 0; cycle < 3; ++cycle) {
            for (int scene = 0; scene < FLIGHT_SCENES; ++scene) {
                s.display->set_flight_scene(FlightScene(scene));
                s.display->draw(snap, now += .05);
            }
            // MAP VIEW: FREE camera zooming from 4000 km down to 60 km while turning, then FOLLOW GAME again.
            s.display->set_flight_scene(FlightScene::Map);
            for (int step = 0; step < 24; ++step) {
                const double km = 4000 * std::pow(60.0 / 4000, step / 23.0);
                CHECK(control.configure("free," + std::to_string(-40 + 7 * step) + ",25," + std::to_string(km) + ",body"));
                s.display->draw(snap, now += .05);
            }
            const gpu::Stats in_map = gpu::stats();
            CHECK(in_map.target_sizes - start.target_sizes <= 1);  // the view-sized sphere cache only
            CHECK(in_map.textures - start.textures <= 3 + 2 + 17 + 40);  // spheres, rays, body maps, the rest
            control.configure("follow");
            s.display->set_flight_scene(FlightScene::Instruments);
            s.display->draw(snap, now += .05);
            const gpu::Stats left = gpu::stats();
            CHECK(left.bytes < in_map.bytes);  // MAP VIEW's caches went with the scene
            if (cycle == 0) after_first = left;
            if (cycle > 0) {
                CHECK_EQ(left.textures, after_first.textures);
                CHECK_EQ(left.bytes, after_first.bytes);
            }
        }
        s.display->set_map_control(nullptr);
    }
}

TEST(a_failed_art_upload_draws_no_stale_art_and_is_retried) {
    // The Pi, 2026-12-04: the GPU refused the KSP1 skin's "waiting for game" art and the MAP VIEW art stayed under it.
    const int W = 1260, H = 840;
    for (const char* skin : {"ksp1", "apollo"}) {
        Screen s(W, H, skin);
        Snapshot flight = demo(0);
        flight.contract_events.reset();
        s.display->set_flight_scene(FlightScene::Map);
        s.display->draw(flight, 1);
        std::vector<uint32_t> map_frame(size_t(W) * H);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) map_frame[size_t(y) * W + x] = s.pixel(x, y);
        Snapshot waiting;
        waiting.state = State::Connecting;
        const gpu::Stats before = gpu::stats();
        gpu::fail_next(W, H, 1);
        s.display->draw(waiting, 2);
        CHECK_EQ(gpu::stats().failed, before.failed + 1);
        Screen fresh(W, H, skin);
        fresh.display->draw(waiting, 2);
        long stale = 0;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const uint32_t m = map_frame[size_t(y) * W + x];
                stale += s.pixel(x, y) == m && fresh.pixel(x, y) != m;
            }
        CHECK(stale < long(W) * H / 200);  // MAP VIEW's ribbon, frames and buttons are gone
        // Not retried within a second, then built again: the frame matches a screen that never failed.
        s.display->draw(waiting, 2.5);
        CHECK_EQ(gpu::stats().failed, before.failed + 1);
        s.display->draw(waiting, 3.1);
        long differ = 0;
        for (int y = 0; y < H; y += 3)
            for (int x = 0; x < W; x += 3) differ += s.pixel(x, y) != fresh.pixel(x, y);
        CHECK(differ < long(W / 3) * (H / 3) / 100);
    }
}

namespace {
std::string base64_of(const std::string& bytes) {
    static const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string b64;
    for (size_t i = 0; i < bytes.size(); i += 3) {
        const uint32_t n = uint32_t(uint8_t(bytes[i])) << 16 | (i + 1 < bytes.size() ? uint32_t(uint8_t(bytes[i + 1])) << 8 : 0) |
                           (i + 2 < bytes.size() ? uint8_t(bytes[i + 2]) : 0);
        b64 += A[n >> 18 & 63], b64 += A[n >> 12 & 63];
        b64 += i + 1 < bytes.size() ? A[n >> 6 & 63] : '=';
        b64 += i + 2 < bytes.size() ? A[n & 63] : '=';
    }
    return b64;
}

/// Great-circle angle (radians) between two latitude / longitude points (radians).
double arc(double lat1, double lon1, double lat2, double lon2) {
    return std::acos(std::clamp(std::sin(lat1) * std::sin(lat2) + std::cos(lat1) * std::cos(lat2) * std::cos(lon1 - lon2), -1.0, 1.0));
}

/// The pad dump (tests/data/map_view_pad_v1.txt) with time running `warp` times faster, the vessel's latitude and
/// longitude (radians) straight from its position against the report's own lon0 / lon90 / north.
std::shared_ptr<const MapReport> pad_report(double warp, double* lat, double* lon) {
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/map_view_pad_v1.txt", std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    auto report = parse_map_report(text.str());
    if (!report || !report->active()) return nullptr;
    report->warp = warp, report->paused = false;
    const MapBody& k = *report->body("Kerbin");
    const Vec3 p = report->active()->pos;
    const double m = std::sqrt(dot(p, p));
    *lat = std::asin(dot(p, k.north) / m);
    *lon = std::atan2(dot(p, k.lon90), dot(p, k.lon0));
    return std::make_shared<const MapReport>(std::move(*report));
}
}  // namespace

TEST(map_view_puts_the_texture_landmark_under_the_vessel) {
    // The Pi, 2026-12-04 (plugin 0.19.21.0): the ship on the KSC pad drawn over open sea. A synthetic landmark (a red
    // disc 6 degrees across, never game geography) painted where KSP's own layout puts the vessel's latitude and
    // longitude (CBAttributeMapSO: u = 1 - (lon - 90) / 360, v = 1 at the north pole, image rows north first) must
    // lie round the vessel's icon after the body turned for 600 s of game time, far (mesh) and close (ray-cast).
    double lat = 0, lon = 0;
    const auto map = pad_report(10, &lat, &lon);
    CHECK(map != nullptr);
    if (!map) return;
    const int W = 1024, H = 512;
    BodyDetail look;
    look.width = W, look.height = H, look.hash = "1a4d0001";
    look.argb.assign(size_t(W) * H, 0xff2a6a3au);  // green land everywhere else
    const double R = 10 * PI / 180;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const double plat = PI / 2 - (y + .5) / H * PI;
            const double u = (x + .5) / W, plon = (1 - u) * 2 * PI + PI / 2;  // KSP: u = 1 - (lon - 90) / 360
            if (arc(plat, plon, lat, lon) < R) look.argb[size_t(y) * W + size_t(x)] = 0xffe02020u;
        }
    auto details = std::make_shared<BodyDetails>();
    (*details)["Kerbin"] = std::make_shared<const BodyDetail>(look);
    for (const char* skin : {"ksp1", "classic"}) {
        Screen s(1920, 1080, skin);
        MapControl control;
        s.display->set_map_control(&control);
        s.display->set_flight_scene(FlightScene::Map);
        Snapshot snap = demo(0);
        snap.contract_events.reset();
        snap.map = map;
        snap.map_at = 1;
        snap.map_camera.reset();
        snap.body_looks = std::make_shared<BodyLooks>();
        snap.body_details = details;
        snap.body_reliefs = std::make_shared<BodyReliefs>();
        const double now = 61, t = map->ut + 60 * map->warp;  // 60 s of real time at warp 10
        const Vec3 rel = map->vessel_position(*map->active(), t) - map->body_position("Kerbin", t);
        const double yaw = std::atan2(rel.y, rel.x) * 180 / PI, pitch = std::asin(rel.z / std::sqrt(dot(rel, rel))) * 180 / PI;
        for (const double km : {1500.0, 250.0}) {
            CHECK(control.configure("free," + std::to_string(yaw) + "," + std::to_string(pitch) + "," + std::to_string(km) + ",vessel"));
            s.display->draw(snap, now);
            s.display->draw(snap, now);
            const MapFrameInfo& f = s.display->last_map();
            std::optional<Pt> at;
            for (const auto& [n, p] : f.marks)
                if (n == "vessel") at = p;
            CHECK(at.has_value());
            if (!at) continue;
            if (km < 1000) CHECK(f.ray_spheres == 1);
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_map_landmark_" + std::to_string(int(km)) + ".png"));
            int red = 0, n = 0;
            for (int k = 0; k < 36; ++k) {  // a ring round the icon, inside the landmark
                const double a = 2 * PI * k / 36;
                const uint32_t p = s.pixel(int(at->x + 34 * std::cos(a)), int(at->y + 34 * std::sin(a)));
                const int r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
                red += r > g + 40 && r > b + 40, ++n;
            }
            if (red < n * 3 / 4)
                check::fail(__FILE__, __LINE__, std::string(skin) + " " + std::to_string(int(km)) + " km: the landmark is not under the vessel (" +
                                                    std::to_string(red) + " of " + std::to_string(n) + " red)");
        }
        s.display->set_map_control(nullptr);
    }
    OrbitArt::set_details(nullptr);
    OrbitArt::set_reliefs(nullptr);
    OrbitArt::set_looks(nullptr);
}

TEST(map_view_without_a_colour_map_draws_the_reliefs_coastlines) {
    // Kerbin's colour map never reached the Pi (Parallax keeps _MainTex a placeholder: plugin 0.19.21.0 gave up), so
    // the Pi wrapped the stock illustration round it: invented continents, the KSC pad over sea. Without a game
    // colour map the map is now coloured from the game's relief: a synthetic island (never game data) round the
    // vessel in a sea, so the vessel sits on land and the sea a little further off is blue.
    double lat = 0, lon = 0;
    const auto map = pad_report(10, &lat, &lon);
    CHECK(map != nullptr);
    if (!map) return;
    const int W = 512, H = 256;
    std::string bytes;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const double plat = PI / 2 - (y + .5) / H * PI, plon = -PI + (x + .5) / W * 2 * PI;
            const double d = arc(plat, plon, lat, lon) * 180 / PI;
            const int16_t h = int16_t(d < 12 ? 400 + 120 * (12 - d) : -1500);
            bytes += char(uint16_t(h) & 255), bytes += char(uint16_t(h) >> 8);
        }
    auto relief = parse_body_relief("v1 relief Kerbin 512 256 15a1d000 1 " + base64_of(bytes), 600000);
    CHECK(relief.has_value());
    if (!relief) return;
    auto reliefs = std::make_shared<BodyReliefs>();
    (*reliefs)["Kerbin"] = std::make_shared<const BodyRelief>(std::move(*relief));
    for (const char* skin : {"ksp1", "classic"}) {
        Screen s(1920, 1080, skin);
        MapControl control;
        s.display->set_map_control(&control);
        s.display->set_flight_scene(FlightScene::Map);
        Snapshot snap = demo(0);
        snap.contract_events.reset();
        snap.map = map;
        snap.map_at = 1;
        snap.map_camera.reset();
        snap.body_looks = std::make_shared<BodyLooks>();
        snap.body_details = std::make_shared<BodyDetails>();
        snap.body_reliefs = reliefs;
        const double now = 61, t = map->ut + 60 * map->warp;
        const Vec3 rel = map->vessel_position(*map->active(), t) - map->body_position("Kerbin", t);
        const double yaw = std::atan2(rel.y, rel.x) * 180 / PI, pitch = std::asin(rel.z / std::sqrt(dot(rel, rel))) * 180 / PI;
        for (const double km : {1500.0, 250.0}) {
            CHECK(control.configure("free," + std::to_string(yaw) + "," + std::to_string(pitch) + "," + std::to_string(km) + ",vessel"));
            s.display->draw(snap, now);
            s.display->draw(snap, now);
            std::optional<Pt> at;
            for (const auto& [n, p] : s.display->last_map().marks)
                if (n == "vessel") at = p;
            CHECK(at.has_value());
            if (!at) continue;
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_map_relief_coast_" + std::to_string(int(km)) + ".png"));
            // Ring radii: inside the 12 degree island (land: green over blue), and (far) well outside it (sea: blue).
            const double island = km > 1000 ? 30 : 90, sea = 110;
            int land = 0, water = 0;
            for (int k = 0; k < 36; ++k) {
                const double a = 2 * PI * k / 36;
                const uint32_t p = s.pixel(int(at->x + island * std::cos(a)), int(at->y + island * std::sin(a)));
                land += (p >> 8 & 255) > (p & 255);
                const uint32_t q = s.pixel(int(at->x + sea * std::cos(a)), int(at->y + sea * std::sin(a)));
                water += (q & 255) > (q >> 8 & 255) + 10;
            }
            if (land < 30 || (km > 1000 && water < 20))
                check::fail(__FILE__, __LINE__, std::string(skin) + " " + std::to_string(int(km)) + " km: island " + std::to_string(land) +
                                                    "/36 green, sea " + std::to_string(water) + "/36 blue");
        }
        s.display->set_map_control(nullptr);
    }
    OrbitArt::set_details(nullptr);
    OrbitArt::set_reliefs(nullptr);
    OrbitArt::set_looks(nullptr);
}

TEST(map_view_lights_the_games_normal_map) {
    // KSP's scaled planets are a colour map plus a normal map: that is what shows mountains from orbit. A synthetic
    // normal look (plugin 0.19.22.0 "Kerbin#normal": R east, G north, B up) of ridges running north-south must shade
    // a flat colour map in bands, far (shade texture over the mesh) and close (ray-cast).
    double lat = 0, lon = 0;
    const auto map = pad_report(10, &lat, &lon);
    CHECK(map != nullptr);
    if (!map) return;
    BodyDetail flat, normal;
    flat.width = 1024, flat.height = 512, flat.hash = "f1a70001";
    flat.argb.assign(size_t(flat.width) * flat.height, 0xff6a7a5au);
    normal.width = 1024, normal.height = 512, normal.hash = "b0b00001";
    for (int y = 0; y < normal.height; ++y)
        for (int x = 0; x < normal.width; ++x) {
            const double e = .7 * std::sin(x * 2 * PI / 48);  // ridges every 48 texels, slopes facing east and west
            const double z = std::sqrt(1 - e * e);
            auto enc = [](double c) { return uint32_t(std::lround(127.5 + 127.5 * c)); };
            normal.argb.push_back(0xff000000u | enc(e) << 16 | enc(0) << 8 | enc(z));
        }
    auto with = std::make_shared<BodyDetails>(), without = std::make_shared<BodyDetails>();
    (*with)["Kerbin"] = (*without)["Kerbin"] = std::make_shared<const BodyDetail>(flat);
    (*with)[std::string("Kerbin") + NORMAL_LOOK] = std::make_shared<const BodyDetail>(normal);
    for (const char* skin : {"ksp1", "classic"}) {
        Screen s(1920, 1080, skin);
        MapControl control;
        s.display->set_map_control(&control);
        s.display->set_flight_scene(FlightScene::Map);
        Snapshot snap = demo(0);
        snap.contract_events.reset();
        snap.map = map;
        snap.map_at = 1;
        snap.map_camera.reset();
        snap.body_looks = std::make_shared<BodyLooks>();
        snap.body_reliefs = std::make_shared<BodyReliefs>();
        const double now = 61, t = map->ut + 60 * map->warp;
        const Vec3 rel = map->vessel_position(*map->active(), t) - map->body_position("Kerbin", t);
        const double yaw = std::atan2(rel.y, rel.x) * 180 / PI, pitch = std::asin(rel.z / std::sqrt(dot(rel, rel))) * 180 / PI;
        for (const double km : {1500.0, 250.0}) {
            CHECK(control.configure("free," + std::to_string(yaw) + "," + std::to_string(pitch) + "," + std::to_string(km) + ",vessel"));
            auto contrast = [&] {
                std::optional<Pt> at;
                for (const auto& [n, p] : s.display->last_map().marks)
                    if (n == "vessel") at = p;
                if (!at) return -1.0;
                double sum = 0, sum2 = 0;  // the spread of green below the icon
                int count = 0;
                for (int y = int(at->y) + 40; y < int(at->y) + 140; ++y)
                    for (int x = int(at->x) - 150; x < int(at->x) + 150; ++x) {
                        const double g = s.pixel(x, y) >> 8 & 255;
                        sum += g, sum2 += g * g, ++count;
                    }
                const double mean = sum / count;
                return std::sqrt(std::max(0.0, sum2 / count - mean * mean));
            };
            snap.body_details = without;
            s.display->draw(snap, now);
            const double before = contrast();
            snap.body_details = with;
            s.display->draw(snap, now);
            s.display->draw(snap, now);
            const double after = contrast();
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_map_normals_" + std::to_string(int(km)) + ".png"));
            CHECK(before >= 0);
            if (!(after > before * 2 + 2))
                check::fail(__FILE__, __LINE__, std::string(skin) + " " + std::to_string(int(km)) + " km: no ridges from the normal map: " +
                                                    std::to_string(before) + " -> " + std::to_string(after));
        }
        s.display->set_map_control(nullptr);
    }
    OrbitArt::set_details(nullptr);
    OrbitArt::set_reliefs(nullptr);
    OrbitArt::set_looks(nullptr);
}

TEST(map_view_draws_the_games_cloud_layers_lit_by_the_sun) {
    // KSP's map view shows EVE's layer2D clouds over Kerbin; the Pi showed none (user, 2026-12-04). A synthetic EVE
    // layer (never game data: a white cloud disc 10 degrees across, alpha 255, clear elsewhere) turned 30 degrees and
    // turning once per 120000 s, reported 5000 s before the frame's game time, must be drawn where the layer's
    // propagated frame puts it: over the sub-camera point, white by day (the green map below), dark at night and never
    // brighter there than by day; far (mesh) and close (ray-cast). No cloud report (older plugin): as before.
    double lat = 0, lon = 0;
    const auto map = pad_report(10, &lat, &lon);
    CHECK(map != nullptr);
    if (!map) return;
    const MapBody& kerbin = *map->body("Kerbin");
    BodyDetail flat;
    flat.width = 1024, flat.height = 512, flat.hash = "f1a70002";
    flat.argb.assign(size_t(flat.width) * flat.height, 0xff2a6a3au);
    auto looks = std::make_shared<BodyDetails>();
    (*looks)["Kerbin"] = std::make_shared<const BodyDetail>(flat);
    const double now = 61, t = map->ut + 60 * map->warp;
    const Vec3 centre = map->body_position("Kerbin", t);
    const Vec3 sun = *unit(map->body_position(map->sun, t) - centre);
    Vec3 a0, a90;
    kerbin.axes(t - map->ut, &a0, &a90);
    struct Case {
        const char* name;
        Vec3 w;  // the camera's direction from Kerbin's centre
    };
    // A side view's sun direction: between the day pole and the equator so both cases are well away from the limb.
    for (const Case& k : {Case{"day", sun}, Case{"night", sun * -1}}) {
        CloudLayer layer;
        layer.name = "Kerbin-base-layer", layer.body = "Kerbin", layer.detail = std::string("Kerbin") + CLOUD_LOOK + layer.name;
        layer.altitude = 2200;
        layer.tint[0] = layer.tint[1] = layer.tint[2] = 2, layer.tint[3] = 1;
        const double q = 30 * PI / 180;  // a frame turned 30 degrees about the north axis, plus a tilt of the texture
        const double c[9] = {std::cos(q), -std::sin(q), 0, 0, 0, 1, -std::sin(q), -std::cos(q), 0};
        std::copy(c, c + 9, layer.c);
        layer.rate = 2 * PI / 120000;
        auto report = std::make_shared<CloudReport>();
        report->ut = t - 5000;
        report->layers.push_back(layer);
        // The cloud disc round the sub-camera point, in the texture as EVE samples it at time t.
        double m[9];
        cloud_frame(layer, report->ut, t, m);
        const double p[3] = {dot(k.w, a0), dot(k.w, a90), dot(k.w, kerbin.north)};
        const double target[3] = {m[0] * p[0] + m[1] * p[1] + m[2] * p[2], m[3] * p[0] + m[4] * p[1] + m[5] * p[2],
                                  m[6] * p[0] + m[7] * p[1] + m[8] * p[2]};
        BodyDetail tex;
        tex.width = 512, tex.height = 256, tex.hash = "c10d0001";
        for (int y = 0; y < tex.height; ++y)
            for (int x = 0; x < tex.width; ++x) {
                const double tv = (y + .5) / tex.height, phi = 2 * PI * ((x + .5) / tex.width - .5);
                const double d[3] = {std::sin(PI * tv) * std::sin(phi), std::cos(PI * tv), std::sin(PI * tv) * std::cos(phi)};
                const double cosine = d[0] * target[0] + d[1] * target[1] + d[2] * target[2];
                tex.argb.push_back(cosine > std::cos(10 * PI / 180) ? 0xfff4f4f4u : 0x00f4f4f4u);
            }
        auto with = std::make_shared<BodyDetails>(*looks);
        (*with)[layer.detail] = std::make_shared<const BodyDetail>(tex);
        for (const char* skin : {"ksp1", "classic"}) {
            Screen s(1920, 1080, skin);
            MapControl control;
            s.display->set_map_control(&control);
            s.display->set_flight_scene(FlightScene::Map);
            Snapshot snap = demo(0);
            snap.contract_events.reset();
            snap.map = map;
            snap.map_at = 1;
            snap.map_camera.reset();
            snap.body_looks = std::make_shared<BodyLooks>();
            snap.body_reliefs = std::make_shared<BodyReliefs>();
            const double yaw = std::atan2(k.w.y, k.w.x) * 180 / PI, pitch = std::asin(std::clamp(k.w.z, -1.0, 1.0)) * 180 / PI;
            for (const double km : {3000.0, 1000.0}) {
                CHECK(control.configure("free," + std::to_string(yaw) + "," + std::to_string(pitch) + "," + std::to_string(km) + ",body"));
                auto ring = [&] {  // mean RGB round the middle of the view (the sub-camera point)
                    const MapSceneLayout l = map_scene_layout(*s.canvas);
                    const int cx = l.viewport.centerx(), cy = l.viewport.centery();
                    double rgb[3] = {0, 0, 0};
                    for (int i = 0; i < 24; ++i) {
                        const double an = 2 * PI * i / 24;
                        const uint32_t px = s.pixel(int(cx + 18 * std::cos(an)), int(cy + 18 * std::sin(an)));
                        rgb[0] += (px >> 16 & 255) / 24.0, rgb[1] += (px >> 8 & 255) / 24.0, rgb[2] += (px & 255) / 24.0;
                    }
                    return std::array<double, 3>{rgb[0], rgb[1], rgb[2]};
                };
                snap.body_details = with;
                snap.body_clouds.reset();  // an older plugin: no clouds
                s.display->draw(snap, now);
                s.display->draw(snap, now);
                const auto off = ring();
                const std::string tag = std::string(skin) + "_" + k.name + "_" + std::to_string(int(km));
                if (const char* dir = std::getenv("KSPHMI_SHOTS")) CHECK(save_png(s.surface, std::string(dir) + "/map_clouds_off_" + tag + ".png"));
                snap.body_clouds = report;
                s.display->draw(snap, now);
                s.display->draw(snap, now);
                const auto on = ring();
                const MapFrameInfo& f = s.display->last_map();
                if (const char* dir = std::getenv("KSPHMI_SHOTS")) CHECK(save_png(s.surface, std::string(dir) + "/map_clouds_on_" + tag + ".png"));
                CHECK(f.cloud_shells == 1);
                if (km < 2000) CHECK(f.ray_spheres == 1);
                else CHECK(f.ray_spheres == 0);
                const double grey_on = (on[0] + on[1] + on[2]) / 3, grey_off = (off[0] + off[1] + off[2]) / 3;
                const std::string what = tag + ": off " + std::to_string(off[0]) + "," + std::to_string(off[1]) + "," + std::to_string(off[2]) +
                                         " on " + std::to_string(on[0]) + "," + std::to_string(on[1]) + "," + std::to_string(on[2]);
                if (std::string(k.name) == "day") {
                    // White cloud over the green land: bright and grey (red as high as green).
                    if (!(grey_on > grey_off + 60 && on[0] > 170 && std::fabs(on[0] - on[1]) < 25)) check::fail(__FILE__, __LINE__, "no day cloud: " + what);
                } else if (!(grey_on < 40)) {
                    check::fail(__FILE__, __LINE__, "night cloud lit: " + what);
                }
            }
            s.display->set_map_control(nullptr);
        }
    }
    OrbitArt::set_details(nullptr);
    OrbitArt::set_reliefs(nullptr);
    OrbitArt::set_looks(nullptr);
}

TEST(map_view_live_dump_shot) {
    // Offline reproduction of a Pi frame from live data kept OUT of the repository (game-derived): KSPHMI_LIVE_MAP =
    // a map_view() dump, KSPHMI_LIVE_RELIEF = a KSPHMIBodies.Relief text (~/.cache/ksphmi/looks/<body>-relief.txt),
    // KSPHMI_LIVE_LOOK / KSPHMI_LIVE_NORMAL = detail / normal look PNGs, KSPHMI_LIVE_CLOUDS = a KSPHMIBodies.Clouds text
    // with KSPHMI_LIVE_CLOUD_PNGS = its layers' PNGs (comma-separated, in the report's order); FOLLOW GAME at the dump's
    // camera, KSPHMI_LIVE_SIZE (default 1260x840), written to $KSPHMI_SHOTS/live_map.png with the vessel's mark and
    // the view's draw time. Skipped without KSPHMI_LIVE_MAP.
    const char* dump = std::getenv("KSPHMI_LIVE_MAP");
    const char* dir = std::getenv("KSPHMI_SHOTS");
    if (!dump || !dir) return;
    auto slurp = [](const char* path) {
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    auto report = parse_map_report(slurp(dump));
    CHECK(report.has_value());
    if (!report) return;
    const auto map = std::make_shared<const MapReport>(std::move(*report));
    const MapVessel* v = map->active();
    const std::string body = v ? v->body : "Kerbin";
    Snapshot snap = demo(0);
    snap.contract_events.reset();
    snap.map = map;
    snap.map_at = 1;
    snap.map_camera.reset();
    snap.body_looks = std::make_shared<BodyLooks>();
    auto details = std::make_shared<BodyDetails>();
    for (const auto& [env, name] : {std::pair<const char*, std::string>{"KSPHMI_LIVE_LOOK", body}, {"KSPHMI_LIVE_NORMAL", body + NORMAL_LOOK}})
        if (const char* path = std::getenv(env)) {
            const std::string png = slurp(path);
            auto d = make_body_detail(std::vector<uint8_t>(png.begin(), png.end()), "11ve0000");
            CHECK(d.has_value());
            if (d) (*details)[name] = std::make_shared<const BodyDetail>(std::move(*d));
        }
    if (const char* path = std::getenv("KSPHMI_LIVE_CLOUDS"))
        if (auto clouds = parse_cloud_report(slurp(path))) {
            std::stringstream pngs(std::getenv("KSPHMI_LIVE_CLOUD_PNGS") ? std::getenv("KSPHMI_LIVE_CLOUD_PNGS") : "");
            std::string file;
            for (const CloudLayer& l : clouds->layers) {
                if (!std::getline(pngs, file, ',')) break;
                const std::string png = slurp(file.c_str());
                auto d = make_cloud_detail(std::vector<uint8_t>(png.begin(), png.end()), fnv1a_hex(std::vector<uint8_t>(png.begin(), png.end())));
                CHECK(d.has_value());
                if (d) (*details)[l.detail] = std::make_shared<const BodyDetail>(std::move(*d));
            }
            snap.body_clouds = std::make_shared<const CloudReport>(std::move(*clouds));
        }
    snap.body_details = details;
    auto reliefs = std::make_shared<BodyReliefs>();
    if (const char* path = std::getenv("KSPHMI_LIVE_RELIEF"))
        if (auto r = parse_body_relief(slurp(path), map->body(body) ? map->body(body)->radius : 600000))
            (*reliefs)[body] = std::make_shared<const BodyRelief>(std::move(*r));
    snap.body_reliefs = reliefs;
    int W = 1260, H = 840;
    if (const char* size = std::getenv("KSPHMI_LIVE_SIZE")) std::sscanf(size, "%dx%d", &W, &H);
    Screen s(W, H, "ksp1");
    MapControl control;
    s.display->set_map_control(&control);
    s.display->set_flight_scene(FlightScene::Map);
    if (const char* cam = std::getenv("KSPHMI_LIVE_CAMERA")) CHECK(control.configure(cam));
    s.display->draw(snap, 1);
    s.display->draw(snap, 1);
    std::printf("live dump: view %.1f ms (cached), %d cloud shells, %zu triangles\n", s.display->last_map().ms,
                s.display->last_map().cloud_shells, s.display->last_map().triangles);
    s.display->draw(snap, 1.5);  // half a second later: the view moved (FOLLOW GAME), the sphere is drawn again
    std::printf("live dump: view %.1f ms (redrawn: %d spheres)\n", s.display->last_map().ms, s.display->last_map().sphere_renders);
    for (const auto& [n, p] : s.display->last_map().marks)
        if (n == "vessel") std::printf("live dump: vessel mark at %.0f, %.0f\n", p.x, p.y);
    CHECK(save_png(s.surface, std::string(dir) + "/live_map.png"));
    s.display->set_map_control(nullptr);
    OrbitArt::set_details(nullptr);
    OrbitArt::set_reliefs(nullptr);
    OrbitArt::set_looks(nullptr);
}

namespace {
/// A CAMERAS feed state: `count` cameras, a uniform `colour` frame of the chosen one (or none).
std::shared_ptr<const CameraFeedState> camera_state(int count, std::optional<uint32_t> colour, int seq = 1) {
    auto s = std::make_shared<CameraFeedState>();
    s->link = CameraFeedState::Link::Linked, s->listed = true;
    s->list.vessel = "Kerbal X";
    const char* kinds[] = {"dock", "claw", "rpm", "hullcam", "dock", "dock", "claw", "rpm", "dock"};
    for (int i = 0; i < count; ++i)
        s->list.cameras.push_back({"id" + std::to_string(i), kinds[i % 9], "Camera " + std::to_string(i + 1), "Part " + std::to_string(i + 1), 60});
    s->selected = count ? 0 : -1;
    s->status.state = "streaming";
    s->rate = 8, s->width = 64, s->height = 36;
    if (colour && count) {
        auto f = std::make_shared<CameraFrame>();
        f->id = "id0", f->seq = seq, f->w = 64, f->h = 36, f->received = 1.0, f->bytes = 1000;
        f->pixels.assign(64 * 36, 0xff000000u | *colour);
        s->frame = f, s->fps = 8, s->kb_per_frame = 1;
    }
    return s;
}
}  // namespace

TEST(cameras_scene_shows_the_picture_in_every_skin_and_reuses_its_texture) {
    // The CAMERAS flight scene (user, 2026-12-04): the picture letterboxed in the view, the list, PREV / NEXT and the
    // facts in every skin and size; the empty states; one streaming texture, uploaded once per new frame and freed
    // when the scene is left (the Pi's GPU texture rules).
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : SIZES) {
            const int w = size.first, h = size.second;
            Screen s(w, h, skin);
            std::set<std::string> seen;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                seen.insert(t);
                if (!Rect(0, 0, w, h).contains(r)) check::fail(__FILE__, __LINE__, std::string(skin) + ": off screen: " + t);
            };
            auto has = [&](const std::string& part) {
                for (const std::string& t : seen)
                    if (t.find(part) != std::string::npos) return true;
                return false;
            };
            const bool lettered = std::string(skin) == "apollo" || std::string(skin) == "steampunk";
            s.display->set_flight_scene(FlightScene::Cameras);
            const Snapshot snap = demo(0);
            auto feed = camera_state(3, 0x20c040u);
            s.display->set_cameras(feed);
            s.display->draw(snap, 1.05);
            CHECK(s.display->cameras_shown());
            const CamerasSceneLayout l = cameras_scene_layout(*s.canvas);
            const Rect shown = letterbox(l.viewport, 64.0 / 36);
            CHECK(l.viewport.contains(shown) && std::abs(shown.w * 36 - shown.h * 64) <= 64);
            // terminal: the feed is a one-bit green dither on the skin's background, never the feed's own colours
            const bool mono = is_retro_skin(std::string(skin));
            auto green = [&](int x, int y) {
                const uint32_t p = s.pixel(x, y);
                return ((p >> 8) & 255) >= ((p >> 16) & 255) && ((p >> 8) & 255) >= (p & 255);
            };
            // bit16 (decision D5): the feed in its own hues, quantised to the skin's ramps: a palette colour that is
            // not the background
            const bool ramps = std::string(skin) == "bit16";
            auto on_ramp = [&](int x, int y) {
                const uint32_t p = s.pixel(x, y);
                bool found = false;
                for (int i = 0; i < bit16::palette_size(); ++i) {
                    const Color k = bit16::palette()[i];
                    found = found || p == (uint32_t(k.r) << 16 | uint32_t(k.g) << 8 | k.b);
                }
                return found && p != s.pixel(l.viewport.x + 2, l.viewport.y + 2);
            };
            if (ramps) CHECK(on_ramp(shown.centerx(), shown.centery()) && green(shown.centerx(), shown.centery()));
            else if (mono) CHECK(green(shown.centerx(), shown.centery()) && green(l.viewport.x + 2, l.viewport.y + 2));
            else CHECK_EQ(s.pixel(shown.centerx(), shown.centery()), 0x20c040u);
            if (!mono) CHECK_EQ(s.pixel(l.viewport.x + 2, l.viewport.y + 2), 0u);  // letterbox bars are black
            CHECK(lettered || (has("Camera 1") && has("Part 1") && has("DOCKING PORT") && has("FRAME AGE") && has("8.0 FPS")));
            CHECK_EQ(s.display->camera_uploads(), 1);
            CHECK(s.display->camera_texture_live());
            const int textures = gpu::stats().textures;
            s.display->draw(snap, 1.10);  // the same frame: no upload
            CHECK_EQ(s.display->camera_uploads(), 1);
            s.display->set_cameras(camera_state(3, 0xc02040u, 2));
            s.display->draw(snap, 1.15);
            CHECK_EQ(s.display->camera_uploads(), 2);
            if (ramps) CHECK(on_ramp(shown.centerx(), shown.centery()) && !green(shown.centerx(), shown.centery()));
            else if (mono) CHECK(green(shown.centerx(), shown.centery()));
            else CHECK_EQ(s.pixel(shown.centerx(), shown.centery()), 0xc02040u);
            CHECK_EQ(gpu::stats().textures, textures);  // still the one texture
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                if (w == 1920) CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_cameras.png"));

            // The frame's own size; with the asked one when the plugin sends a smaller picture (its 640-wide fallback).
            CHECK(lettered || has("64x36  1 KB"));
            auto smaller = std::const_pointer_cast<CameraFeedState>(camera_state(3, 0xc02040u, 2));
            smaller->width = 128, smaller->height = 72;
            seen.clear();
            s.display->set_cameras(smaller);
            s.display->draw(snap, 1.2);
            CHECK(lettered || has("64x36 OF 128x72"));

            // Layout and hits: tabs, PREV / NEXT, the list rows, a touch on the picture.
            const Rect screen(0, 0, w, h);
            for (const Rect& r : {l.view, l.side, l.prev, l.next, l.list, l.info}) CHECK(screen.contains(r));
            CHECK(!l.view.collides(l.side) && l.side.contains(l.list) && !l.list.collides(l.info) && !l.prev.collides(l.list));
            for (const Rect& r : l.rows) CHECK(l.list.contains(r));
            for (int i = 0; i < FLIGHT_SCENES; ++i) {
                const Rect& t = l.ribbon.tabs[size_t(i)];
                const auto hit = s.display->cameras_hit(t.centerx(), t.centery());
                CHECK(hit && hit->kind == CamerasHit::Tab && hit->index == i);
            }
            CHECK(s.display->cameras_hit(l.prev.centerx(), l.prev.centery())->kind == CamerasHit::Prev);
            CHECK(s.display->cameras_hit(l.next.centerx(), l.next.centery())->kind == CamerasHit::Next);
            CHECK(s.display->cameras_hit(l.viewport.centerx(), l.viewport.centery())->kind == CamerasHit::Next);
            const auto pick = s.display->cameras_hit(l.rows[1].centerx(), l.rows[1].centery());
            CHECK(pick && pick->kind == CamerasHit::Pick && pick->index == 1);
            if (l.rows.size() > 3) CHECK(!s.display->cameras_hit(l.rows[3].centerx(), l.rows[3].centery()));

            // The empty states.
            auto empty = [&](std::shared_ptr<CameraFeedState> st, const Snapshot& sn, const char* text) {
                seen.clear();
                s.display->set_cameras(st);
                s.display->draw(sn, 2);
                CHECK(lettered || has(text));
                if (!lettered && !has(text)) check::fail(__FILE__, __LINE__, std::string(skin) + ": missing " + text);
            };
            empty(std::make_shared<CameraFeedState>(*camera_state(0, std::nullopt)), snap, "NO CAMERAS ON THIS VESSEL");
            auto link = std::make_shared<CameraFeedState>();
            link->link = CameraFeedState::Link::Unreachable, link->problem = "TCP 50004: Connection refused";
            empty(link, snap, "NO CAMERA LINK");
            CHECK(lettered || has("0.19.26.0"));
            empty(std::make_shared<CameraFeedState>(*camera_state(2, std::nullopt)), snap, "WAITING FOR THE FIRST FRAME");
            Snapshot ksp2 = snap;
            ksp2.game = "ksp2";
            empty(std::make_shared<CameraFeedState>(*camera_state(2, 0x112233u)), ksp2, "NO CAMERAS IN KSP 2");
            // Many cameras: the list pages to keep the chosen one shown.
            auto many = std::make_shared<CameraFeedState>(*camera_state(9, 0x20c040u));
            many->selected = 8;
            empty(many, snap, "Camera 9");
            // Leaving the scene frees the picture's texture.
            s.display->set_flight_scene(FlightScene::Instruments);
            s.display->draw(snap, 3);
            s.display->draw(snap, 3.1);
            CHECK(!s.display->camera_texture_live());
        }
    CHECK_EQ(camera_list_first(4, 9, 8), 8);
    CHECK_EQ(camera_list_first(4, 9, 5), 4);
    CHECK_EQ(camera_list_first(6, 3, 2), 0);
    CHECK_EQ(camera_age_text(.12), "120 ms");
    CHECK_EQ(camera_age_text(2.44), "2.4 s");
    CHECK_EQ(camera_age_text(-1), "--");
}

// ------------------------------------------------------------------------------------------------ game art (0.19.23.0)
TEST(ksp1_draws_the_games_own_icons_and_other_skins_keep_theirs) {
    // "With the KSP1 Stock skin the HMI must use the same icons as the game" (user, 2026-12-04): MAP VIEW, ORBIT and the
    // NavBall draw KSP's own sprites (here the SYNTHETIC atlas of tests/data/game_art_v1.txt, never the game's art);
    // every other skin, and ksp1 without the art (an older plugin), keeps the drawn icons. KSPHMI_SHOTS keeps
    // before / after frames. Launch sites, KSC and waypoints (plugin 0.19.23.0 map report) show in every skin.
    const auto art = load_game_art_file(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/game_art_v1.txt");
#ifdef KSPHMI_HAVE_ZLIB
    CHECK(art != nullptr);
#endif
    if (!art) return;
    for (const char* skin : {"ksp1", "classic", "ksp2"}) {
        for (FlightScene scene : {FlightScene::Map, FlightScene::Instruments, FlightScene::Orbit}) {
            Screen s(1920, 1080, skin);
            MapControl control;
            s.display->set_map_control(&control);
            s.display->set_flight_scene(scene);
            Snapshot snap = demo(0);
            snap.contract_events.reset();
            snap.map_at = 1;
            if (scene == FlightScene::Map) CHECK(control.configure("free,100,25,2600,body"));
            auto frame = [&] {
                s.display->draw(snap, 1);
                s.canvas->flush();
                std::vector<uint32_t> px;
                for (int y = 0; y < s.canvas->h; ++y)
                    for (int x = 0; x < s.canvas->w; ++x) px.push_back(s.pixel(x, y));
                return px;
            };
            const std::string name = std::string(skin) + "_" + (scene == FlightScene::Map ? "map" : scene == FlightScene::Orbit ? "orbit" : "instruments");
            const auto before = frame();
            const MapFrameInfo drawn = s.display->last_map();
            if (const char* dir = std::getenv("KSPHMI_SHOTS")) CHECK(save_png(s.surface, std::string(dir) + "/game_icons_" + name + "_before.png"));
            s.display->set_game_art(art);
            const auto after = frame();
            if (const char* dir = std::getenv("KSPHMI_SHOTS")) CHECK(save_png(s.surface, std::string(dir) + "/game_icons_" + name + "_after.png"));
            size_t changed = 0;
            for (size_t i = 0; i < before.size(); ++i) changed += before[i] != after[i];
            const bool ksp1 = std::string(skin) == "ksp1";
            if (ksp1 != (changed > 200))
                check::fail(__FILE__, __LINE__, name + ": " + std::to_string(changed) + " pixels changed with the game art");
            if (scene == FlightScene::Map) {
                CHECK(drawn.game_icons == 0);
                CHECK((s.display->last_map().game_icons > 5) == ksp1);
                CHECK(drawn.sites == 4 && s.display->last_map().sites == 4);  // the hidden Desert site is not drawn
            }
            s.display->set_map_control(nullptr);
        }
    }
}

TEST(countdowns_read_as_clocks_in_every_skin) {
    // Owner's countdown rule (2026-12-05, batch 4 condition 1): every countdown reads m:ss below one hour and
    // h:mm:ss from one hour, never "T- 9m 39s" (NEXT EVENTS, ORBIT and MAP pins, node windows, Classic tiles and
    // NavBall) nor Apollo's seven-segment "0:09:39". Lengths of time (PERIOD, BURN TIME, "burn 8s") keep 9m 39s.
    const std::regex worded(R"((^|[^A-Z])(T-|T- |T |START IN )\d+(h|m|s)\b)", std::regex::icase);
    const std::regex clock(R"(^T- ?\d+:\d\d(:\d\d)?\b)", std::regex::icase);
    const std::regex hour_zero(R"(^0:\d\d:\d\d$)");
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const double node : {579.0, 3725.0}) {
            const std::string who = std::string(skin) + " node " + std::to_string(int(node));
            const std::string want = node < 3600 ? "9:39" : "1:02:05";
            Screen s(2520, 1680, skin);
            std::vector<std::string> texts, segments;
            s.canvas->on_text = [&](const std::string& t, const Rect&) { texts.push_back(t); };
            s.canvas->on_segments = [&](const std::string& t, const Rect&) { segments.push_back(t); };
            auto has = [&](const std::vector<std::string>& in, const std::function<bool(const std::string&)>& ok) {
                return std::any_of(in.begin(), in.end(), ok);
            };
            auto no_worded = [&](const char* where) {
                for (const std::string& t : texts)
                    if (std::regex_search(t, worded))
                        check::fail(__FILE__, __LINE__, who + " " + where + ": countdown not a clock: " + t);
                for (const std::string& t : segments)
                    if (std::regex_match(t, hour_zero))
                        check::fail(__FILE__, __LINE__, who + " " + where + ": seven-segment 0:mm:ss: " + t);
            };
            auto clocked = [&](const std::string& t) {
                return std::regex_search(t, clock) && t.find(want) != std::string::npos;
            };
            Snapshot snap = demo(0);
            snap.contract_events.reset();
            CHECK(snap.nav.has_value());
            if (!snap.nav) continue;
            snap.nav->node_time = node;
            // INSTRUMENTS: NEXT EVENTS, ORBIT inset pins, node windows / NavBall lines, Classic tiles
            s.display->draw(snap, monotonic());
            no_worded("INSTRUMENTS");
            const std::string sk = skin;
            if (sk == "apollo") {  // NEXT EVENTS in seven segments, no "T-" inside the window (S-011: no TIME TO NODE)
                const auto n = std::count(segments.begin(), segments.end(), want);
                if (n < 1) check::fail(__FILE__, __LINE__, who + ": Apollo windows lack " + want);
            } else {  // NEXT EVENTS "T-9:39" (KSP1/KSP2/Steampunk) or the Classic NavBall's "T-9:39"
                if (!has(texts, [&](const std::string& t) { return t.find("T-" + want) != std::string::npos; }))
                    check::fail(__FILE__, __LINE__, who + ": no node countdown " + want);
            }
            if (sk == "classic") {
                CHECK(has(texts, [&](const std::string& t) { return t.rfind("START IN ", 0) == 0 && t.find(':') != std::string::npos; }));
                CHECK(has(texts, [&](const std::string& t) { return std::regex_match(t, std::regex(R"(T-\d+:\d\d)")); }));  // tiles
            }
            // the inset's pins (Ap, Pe, node): "T-12:17" plates; Apollo / Steampunk letter them through their hooks
            CHECK(has(texts, [&](const std::string& t) { return std::regex_search(t, clock); }));
            if (node < 3600) {
                // ORBIT scene: pins and the data column
                texts.clear(), segments.clear();
                s.display->set_flight_scene(FlightScene::Orbit);
                s.display->draw(snap, monotonic());
                no_worded("ORBIT");
                // (Steampunk letters its ORBIT scene one character at a time: only the no-worded check applies)
                if (sk != "steampunk" && !has(texts, clocked)) {
                    std::string all;
                    for (const auto& t : texts) if (t.find(':') != std::string::npos) all += " | " + t;
                    check::fail(__FILE__, __LINE__, who + ": ORBIT scene has no T-" + want + all);
                }
                // MAP VIEW: pin labels and NEXT EVENTS
                texts.clear(), segments.clear();
                MapControl control;
                s.display->set_map_control(&control);
                s.display->set_flight_scene(FlightScene::Map);
                Snapshot map = demo(0);
                map.map_at = 1;
                map.contract_events.reset();
                s.display->draw(map, 1);
                CHECK(s.display->map_shown());
                no_worded("MAP VIEW");
                CHECK(has(texts, [&](const std::string& t) { return std::regex_search(t, clock); }));
                s.display->set_map_control(nullptr);
            }
        }
}

// -------------------------------------------------------------------------------------------- main screen portrait
namespace {

/// The main screen's portrait canvas (two displays): the 2520x1680 BOE turned 90 degrees, INSTRUMENTS / GLANCE's
/// portrait layouts (set_main_portrait) and the main screen's scenes (all but COCKPIT and MECHJEB).
struct PortraitMain {
    ScreenLayout layout;
    Screen screen;
    explicit PortraitMain(const std::string& skin, int rotation = 90)
        : layout(screen_layout(2520, 1680, rotation, 1.0, false, true)), screen(layout.scene_px_w, layout.scene_px_h, skin) {
        set_main_portrait(*screen.canvas);
        screen.canvas->main_of_two = true;  // main.cpp: the main screen's role (no scene indicator, no ribbon)
        uint32_t mask = 0;
        for (FlightScene f : scenes_except({FlightScene::Cockpit, FlightScene::MechJeb})) mask |= 1u << static_cast<int>(f);
        screen.canvas->scene_mask = mask;
    }
    /// A pointer at scene pixel (x, y): to the panel through the rotation and back (main.cpp Screen::to_scene).
    std::pair<int, int> tap(double x, double y, int rotation) const {
        const int k = screen.canvas->pixels();  // a pixel skin: (x, y) is a logical pixel, k real pixels wide
        const double cx = layout.scene.x + (x + .5) * k * layout.scene.w / layout.scene_px_w;
        const double cy = layout.scene.y + (y + .5) * k * layout.scene.h / layout.scene_px_h;
        const Point2 p = canvas_to_panel(cx, cy, 2520, 1680, rotation);
        const auto [fx, fy] = finger_to_canvas(float(p.first / 2520), float(p.second / 1680), 2520, 1680, rotation);
        return {int((fx - layout.scene.x) * layout.scene_px_w / layout.scene.w) / k,
                int((fy - layout.scene.y) * layout.scene_px_h / layout.scene.h) / k};
    }
};

bool deck_skin(const std::string& skin) { return skin != "classic" && skin != "steampunk"; }

/// The main screen's scenes with a portrait layout, in the order the render tests draw them.
const std::vector<FlightScene> MAIN_PORTRAIT_SCENES = {FlightScene::Instruments, FlightScene::Glance, FlightScene::Orbit,
                                                       FlightScene::Map, FlightScene::Vessel, FlightScene::Cameras,
                                                       FlightScene::Docking, FlightScene::Contracts};

/// Each string's smallest drawn height in units (on_text boxes) over a draw of `scene`. MAP VIEW's own labels (pins
/// placed where the view has room, the same sizes in units on every canvas) are left out: only its panels count.
int logical_slack(const Screen& s) { return s.canvas->pixels() > 1 ? 1 : 0; }
/// How much smaller than in landscape a portrait text may be. A pixel skin has four bitmap faces and nothing between
/// them, so a text that needs less width steps a whole face down: from 5x7 to the 3x5 tiny face (5 / 7 = 0.71) is
/// allowed there, a 2x figure drawn at 1x (0.5) is not.
double portrait_floor(const Screen& s, double base) { return pixel_skin(s.display->skin()) ? .7 : base; }
std::map<std::string, double> text_heights(Screen& s, FlightScene scene, const Snapshot& snap) {
    std::map<std::string, double> out;
    const Rect skip = scene == FlightScene::Map ? map_scene_layout(*s.canvas).viewport : Rect();
    s.canvas->on_text = [&](const std::string& t, const Rect& r) {
        if (skip.w > 0 && skip.contains(r)) return;
        const double h = r.h / s.canvas->u;
        auto it = out.find(t);
        if (it == out.end() || h < it->second) out[t] = h;
    };
    s.display->set_flight_scene(scene);
    s.display->draw(snap, 2);
    s.canvas->on_text = nullptr;
    return out;
}

}  // namespace

// The change readout (docs/hmi.rst "Change readout") in every skin, on one landscape screen and on the main screen's
// portrait canvas: inside the screen and its slot, clear of every other text of the header (landscape KSP and retro
// skins: it covers slots B and C on purpose), and only after an edit with figures that moved.
TEST(vab_change_readout_sits_in_a_free_part_of_every_header) {
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const bool tall : {false, true}) {
            std::unique_ptr<Screen> flat;
            std::unique_ptr<PortraitMain> main;
            if (tall) main = std::make_unique<PortraitMain>(skin);
            else flat = std::make_unique<Screen>(2520, 1680, skin, repo_config());
            Screen& s = tall ? main->screen : *flat;
            const std::string where = std::string(skin) + (tall ? " portrait" : " landscape");
            int drawn = 0;
            Rect slot, box;
            std::vector<std::pair<std::string, Rect>> before, inside;
            s.display->on_ship_change = [&](const Rect& sl, const Rect& b) { ++drawn, slot = sl, box = b; };
            s.canvas->on_text = [&](const std::string& t, const Rect& r) { (drawn ? inside : before).emplace_back(t, r); };
            s.display->draw(vab_after_an_edit(5), 5);
            CHECK(drawn == 1);
            if (drawn != 1) continue;
            const Rect screen(0, 0, s.canvas->w, s.canvas->h);
            if (!screen.contains(box)) check::fail(__FILE__, __LINE__, where + ": the readout leaves the screen");
            if (!slot.inflate(1, 1).contains(box)) check::fail(__FILE__, __LINE__, where + ": the readout leaves its slot");
            const bool covers = !tall && std::string(skin) != "classic" && std::string(skin) != "apollo" &&
                                std::string(skin) != "steampunk";
            for (const auto& [t, r] : before) {
                if (!r.collides(box)) continue;
                if (covers && slot.inflate(1, 1).contains(r)) continue;  // VAB / CONSTRUCTION and the clock, for 10 s
                check::fail(__FILE__, __LINE__, where + ": the readout covers '" + t + "'");
            }
            // its own text: the tag and at least the mission delta-v, inside the box
            bool dv = false;
            for (const auto& [t, r] : inside) {
                if (!box.inflate(1, 1).contains(r)) check::fail(__FILE__, __LINE__, where + ": '" + t + "' leaves the box");
                dv = dv || t == "+212 m/s";
            }
            CHECK(dv);
            // no readout: without a change, while KSP recomputes (pending), in flight, or once nothing moved
            Snapshot none = vab_after_an_edit(5);
            none.ship_change.reset();
            Snapshot pending = vab_after_an_edit(5);
            pending.ship = sample_ship("pending");
            Snapshot same = vab_after_an_edit(5);
            same.ship_change = std::make_shared<const ShipChange>(ShipChange{same.ship, same.ship, 5});
            for (const Snapshot* snap : {&none, &pending, &same}) {
                drawn = 0;
                s.display->draw(*snap, 5);
                CHECK(drawn == 0);
            }
            s.canvas->on_text = nullptr;
        }
    // the touch screen of two displays draws its own editor panel: no readout there
    Screen touch(1080, 1920, "ksp2", repo_config());
    set_touch_portrait(*touch.canvas);
    int drawn = 0;
    touch.display->on_ship_change = [&](const Rect&, const Rect&) { ++drawn; };
    touch.display->draw(vab_after_an_edit(5), 5);
    CHECK(drawn == 0);
}

// KSPHMI_SHOTS=DIR saves the change readout after an edit in every skin, on one landscape screen and on the main
// screen's portrait canvas (two displays): SKIN_vab_change_WxH.png.
TEST(vab_change_readout_screenshots_on_request) {
    const char* dir = std::getenv("KSPHMI_SHOTS");
    if (!dir) return;
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        {
            Screen s(2520, 1680, skin, repo_config());
            s.display->draw(vab_after_an_edit(5), 5);
            CHECK(save_png(s.surface, std::string(dir) + "/" + skin + "_vab_change_landscape.png"));
        }
        PortraitMain m(skin);
        m.screen.display->draw(vab_after_an_edit(5), 5);
        CHECK(save_png(m.screen.surface, std::string(dir) + "/" + skin + "_vab_change_portrait.png"));
    }
}

TEST(main_portrait_layouts_fill_the_main_screen) {
    const ScreenLayout l = screen_layout(2520, 1680, 90, 1.0, false, true);
    CHECK_EQ(l.scene.x, 0);
    CHECK_EQ(l.scene.y, 0);
    CHECK_EQ(l.scene.w, 1680);
    CHECK_EQ(l.scene.h, 2520);
    PortraitMain m("classic");
    CHECK(main_portrait(*m.screen.canvas));
    CHECK(std::fabs(m.screen.canvas->u - 1680.0 / MAIN_PORTRAIT_WIDTH_U) < 1e-9);
    CHECK(has_main_portrait_layout(FlightScene::Instruments) && has_main_portrait_layout(FlightScene::Glance));
    for (const FlightScene f : MAIN_PORTRAIT_SCENES) CHECK(has_main_portrait_layout(f));
    CHECK(!has_main_portrait_layout(FlightScene::Cockpit) && !has_main_portrait_layout(FlightScene::MechJeb));
    // the landscape canvas (one screen, or the main screen's other scenes) keeps its layouts
    Screen flat(2520, 1680);
    CHECK(!main_portrait(*flat.canvas));
    flat.canvas->main_portrait = true;
    CHECK(!main_portrait(*flat.canvas));  // only taller than wide
}

TEST(main_portrait_instruments_panels_tile_the_canvas_and_grow_the_navball) {
    for (const bool deck : {false, true}) {
        PortraitMain m(deck ? "ksp1" : "classic");
        const Canvas& c = *m.screen.canvas;
        const InstrumentsPortrait p = instruments_portrait(c, deck);
        const Rect screen(0, 0, c.w, c.h);
        const Rect panels[] = {p.telemetry, p.navball, p.orbit, p.vessel, p.resources, p.events, p.staging};
        for (const Rect& r : panels) {
            CHECK(screen.contains(r));
            CHECK(r.w > 20 * c.u && r.h > 15 * c.u);
        }
        for (size_t i = 0; i < std::size(panels); ++i)
            for (size_t j = i + 1; j < std::size(panels); ++j) CHECK(!panels[i].collides(panels[j]));
        CHECK(c.h - p.staging.bottom() <= 2 * c.u);  // the panels fill the height
        CHECK(c.h - p.vessel.bottom() <= 2 * c.u);
        const FlightLayout f = flight_layout(c, deck);
        CHECK(f.orbit == p.orbit && f.vessel == p.vessel && f.navball == p.navball);
        // R-013's popup docks over VESSEL, as tall as the landscape panel (over the foot of ORBIT)
        const Rect pop = contract_popup_rect(c, deck);
        CHECK(screen.contains(pop) && pop.contains(p.vessel) && pop.h >= 34 * c.u - 1);
        // the NavBall's globe and the ORBIT panel are larger (physical size: both canvases' unit) than in landscape
        Screen flat(2520, 1680);
        const FlightLayout l = flight_layout(*flat.canvas, deck);
        // Classic / Steampunk: the classic and plain globes; Apollo / KSP1 / KSP2: the plain and flight-deck ones
        for (const auto& [classic, flight_deck] : {std::pair<bool, bool>{!deck, false}, {false, deck}}) {
            const double tall = Navball::globe_geometry(c, f.navball, classic, flight_deck).r / c.u;
            const double wide = Navball::globe_geometry(*flat.canvas, l.navball, classic, flight_deck).r / flat.canvas->u;
            if (tall < wide * 1.08) check::fail(__FILE__, __LINE__, "the portrait globe is not larger: " + std::to_string(tall) + " vs " + std::to_string(wide));
        }
        CHECK(std::min(f.orbit.w, f.orbit.h) / c.u > std::min(l.orbit.w, l.orbit.h) / flat.canvas->u * 1.1);
    }
}

TEST(main_portrait_instruments_and_glance_render_inside_the_canvas_in_every_skin) {
    Snapshot ksp2_game = demo(30);
    ksp2_game.game = "ksp2";
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        const std::string sk = skin;
        PortraitMain m(skin);
        Screen& s = m.screen;
        const double u = s.canvas->u;
        const InstrumentsPortrait p = instruments_portrait(*s.canvas, deck_skin(sk));
        // INSTRUMENTS' text lies in the header or in one panel; GLANCE's below its ribbon in one of its modules
        const Rect left = span(p.resources, p.staging), right = span(p.orbit, p.vessel);
        Screen flat(2520, 1680, skin);
        flat.canvas->scene_mask = s.canvas->scene_mask;
        for (const FlightScene scene : MAIN_PORTRAIT_SCENES) {
            std::vector<Rect> zones;
            if (scene == FlightScene::Instruments) zones = {p.band, p.telemetry, p.navball, left, right};
            else if (scene == FlightScene::Orbit) {
                const OrbitSceneLayout o = orbit_scene_layout(*s.canvas);
                zones = {o.ribbon.ribbon, o.view, o.data};
            } else if (scene == FlightScene::Vessel) {
                const VesselSceneLayout o = vessel_scene_layout(*s.canvas);
                zones = {o.ribbon.ribbon, o.view, o.data};
            } else if (scene == FlightScene::Cameras) {
                const CamerasSceneLayout o = cameras_scene_layout(*s.canvas);
                zones = {o.ribbon.ribbon, o.view, o.side};
            } else if (scene == FlightScene::Docking) {
                const DockingSceneLayout o = docking_scene_layout(*s.canvas);
                zones = {o.ribbon.ribbon, o.view, o.ports, o.approach, o.alignment};
                for (const Rect& r : o.lamps) zones.push_back(r);
            } else if (scene == FlightScene::Contracts) {
                const ContractsSceneLayout o = contracts_scene_layout(*s.canvas);
                zones = {o.ribbon.ribbon, o.summary, o.list};
            } else if (scene == FlightScene::Map) {
                const MapSceneLayout o = map_scene_layout(*s.canvas);
                zones = {o.ribbon.ribbon, o.view, o.data};
            } else {
                const GlanceSceneLayout g = glance_scene_layout(*s.canvas);
                zones = {g.ribbon.ribbon, g.caution, g.event, g.height, g.apsis[0], g.apsis[1], g.apsis[2], g.throttle,
                         g.resource, g.sas};
            }
            for (const Snapshot& snap : {demo(30), demo_eva(0), demo_eva(30), ksp2_game}) {
                const std::string who = sk + " " + flight_scene_name(scene) + (snap.eva() ? " eva" : "") + " " + snap.game;
                s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                    if (!Rect(0, 0, s.canvas->w, s.canvas->h).contains(r))
                        check::fail(__FILE__, __LINE__, who + ": text outside the canvas: " + t);
                    if (r.bottom() <= 12.0 * u) return;  // the header
                    bool inside = false;
                    for (const Rect& z : zones) inside = inside || z.inflate(2, 2).contains(r);
                    if (!inside)
                        check::fail(__FILE__, __LINE__, who + ": text outside its panel: " + t + " at " + std::to_string(r.x) +
                                                            "," + std::to_string(r.y));
                };
                s.display->set_flight_scene(scene);
                s.display->draw(snap, 2);
                s.canvas->on_text = nullptr;
                // nothing lettered smaller (in units, one physical size) than the landscape layout letters it
                const auto tall = text_heights(s, scene, snap), wide = text_heights(flat, scene, snap);
                for (const auto& [t, h] : tall) {
                    if (t.size() < 3) continue;  // Steampunk / Apollo letter tracked labels one glyph at a time
                    const auto it = wide.find(t);
                    // terminal's monospaced face is wider: a fitted text may shrink a little more there
                    if (it != wide.end() && h < it->second * portrait_floor(s, is_retro_skin(std::string(skin)) ? .85 : .9) - .05)
                        check::fail(__FILE__, __LINE__, who + ": smaller than in landscape: " + t + " " + std::to_string(h) +
                                                            "u vs " + std::to_string(it->second) + "u");
                }
            }
        }
        if (const char* dir = std::getenv("KSPHMI_SHOTS")) {
            for (const FlightScene scene : MAIN_PORTRAIT_SCENES) {
                s.display->set_flight_scene(scene);
                s.display->draw(demo(30), 2);
                s.canvas->flush();
                save_png(s.surface, std::string(dir) + "/" + sk + "_main_portrait_" + flight_scene_name(scene) + ".png");
            }
        }
    }
}

TEST(main_portrait_buttons_are_lamps_and_no_indicator_or_ribbon_in_every_skin) {
    // User, 2026-12-05: the touch screen picks the main screen's scene, so the main screen draws no scene indicator
    // (arrows, "INSTRUMENTS 1/8") and no ribbon, and a click where they were (on one screen) changes nothing.
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        const std::string sk = skin;
        PortraitMain m(skin);
        Screen& s = m.screen;
        Display& d = *s.display;
        const Rect nav = flight_layout(*s.canvas, deck_skin(sk)).navball;
        d.set_flight_scene(FlightScene::Instruments);
        d.draw(demo(30), 2);
        const auto buttons = instrument_buttons(*s.canvas, sk, false);
        CHECK(buttons.size() >= 10);
        for (size_t i = 0; i < buttons.size(); ++i) {
            CHECK(nav.contains(buttons[i].face));
            for (size_t j = i + 1; j < buttons.size(); ++j) CHECK(!buttons[i].hit.collides(buttons[j].hit));
        }
        CHECK(scene_indicator(*s.canvas, sk).box.w == 0);
        s.canvas->main_of_two = false;  // where one screen's indicator and ribbon tabs would be
        const SceneIndicator si = scene_indicator(*s.canvas, sk);
        const auto one_screen_tabs = ribbon_tab_hits(*s.canvas, sk);
        s.canvas->main_of_two = true;
        CHECK(si.box.w >= 30 * s.canvas->u);
        // the vessel name is lettered in the header's first row, from its left, where the indicator was
        {
            Rect name;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                std::string flat;
                for (char ch : t) if (ch != ' ') flat += char(std::toupper(static_cast<unsigned char>(ch)));
                // Steampunk letters tracked capitals one glyph per call: its name starts with a lone "D"
                if ((flat.find("DEMOORBITER") != std::string::npos || flat == "D") && name.w == 0) name = r;
                if (flat.find("INSTRUMENTS") != std::string::npos && r.bottom() <= 12 * s.canvas->u)
                    check::fail(__FILE__, __LINE__, sk + ": scene name in the main screen's header: " + t);
            };
            d.draw(demo(30), 2);
            s.canvas->on_text = nullptr;
            if (!(name.w > 0 && name.x < 6 * s.canvas->u && name.y < 4 * s.canvas->u))
                check::fail(__FILE__, __LINE__, sk + ": the vessel name is not at the header's left: " + std::to_string(name.x) +
                                                    "," + std::to_string(name.y) + " " + std::to_string(name.w));
        }
        for (const int rotation : {90, 270}) {
            for (const auto& b : buttons)
                for (const auto& [px, py] : {std::pair<double, double>{b.face.centerx(), b.face.centery()},
                                             {b.face.x + 2.0, b.face.y + 2.0}, {b.face.right() - 3.0, b.face.bottom() - 3.0}}) {
                    // D-007: the rows are status lamps on the main screen; a click there reaches its face through
                    // the rotation but sends nothing (the touch screen works them)
                    const auto [x, y] = m.tap(px, py, rotation);
                    if (!b.hit.contains(Rect(x, y, 1, 1)))
                        check::fail(__FILE__, __LINE__, sk + ": a click missed the face of " + ctl_legend(b.ctl));
                    if (d.instruments_hit(x, y))
                        check::fail(__FILE__, __LINE__, sk + ": a click on the main screen acted: " + ctl_legend(b.ctl));
                }
            for (const Rect& arrow : {si.prev, si.next}) {
                const auto [x, y] = m.tap(arrow.centerx(), arrow.centery(), rotation);
                CHECK(!d.scene_step_hit(x, y));
            }
        }
        d.set_flight_scene(FlightScene::Glance);
        d.draw(demo(30), 2);
        CHECK(d.glance_shown());
        const RibbonLayout r = ribbon_layout(*s.canvas);
        const auto hits = ribbon_tab_hits(*s.canvas, sk);
        CHECK(r.ribbon.h == 0 && std::abs(r.ribbon.bottom() + 1.6 * s.canvas->u - 12.4 * s.canvas->u) <= 1);
        for (int i = 0; i < FLIGHT_SCENES; ++i) {
            CHECK(r.tabs[size_t(i)].w == 0 && hits[size_t(i)].w == 0);
            const Rect& t = one_screen_tabs[size_t(i)];
            if (t.w <= 0) continue;
            for (const int rotation : {90, 270}) {
                const auto [x, y] = m.tap(t.centerx(), t.centery(), rotation);
                if (d.ribbon_tab_hit(x, y))
                    check::fail(__FILE__, __LINE__, sk + ": a ribbon tab click on the main screen: " + flight_scene_name(static_cast<FlightScene>(i)));
            }
        }
        // GLANCE's modules sit below the ribbon, inside the canvas, without overlaps
        const GlanceSceneLayout g = glance_scene_layout(*s.canvas);
        const Rect mods[] = {g.caution, g.event, g.height, g.apsis[0], g.apsis[1], g.apsis[2], g.throttle, g.resource, g.sas};
        for (size_t i = 0; i < std::size(mods); ++i) {
            CHECK(mods[i].y > r.ribbon.bottom());
            CHECK(Rect(0, 0, s.canvas->w, s.canvas->h).contains(mods[i]));
            for (size_t j = i + 1; j < std::size(mods); ++j) CHECK(!mods[i].collides(mods[j]));
        }
    }
}

TEST(main_portrait_controls_are_status_lamps_without_key_hints_in_every_skin) {
    // D-007 (dual-display review 2026-12-05): the main screen has no touch and the Pi no keyboard, so its scenes letter
    // no key caps (Ctrl+...) or touch / numpad hints, and draw their controls as lamps: unlit Classic faces are the
    // dark well (theme::BG), not the raised slate; KSP1 / KSP2's unlit faces have no rail rim. One screen with the shortcuts on keeps both.
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        const std::string sk = skin;
        PortraitMain m(skin);
        Screen& s = m.screen;
        Screen flat(2520, 1680, skin);
        flat.canvas->shortcut_hints = true;  // [input] hmi_shortcuts on: only then are the Ctrl caps drawn
        auto hints = [](Screen& screen, FlightScene scene) {
            std::vector<std::string> found;
            screen.canvas->on_text = [&](const std::string& t, const Rect&) {
                std::string compact;
                for (char ch : t) if (ch != ' ') compact += char(std::toupper(static_cast<unsigned char>(ch)));
                if (compact.find("CTRL+") != std::string::npos || compact.find("NUMPAD") != std::string::npos ||
                    compact.find("DRAG:") != std::string::npos)
                    found.push_back(t);
            };
            screen.display->set_flight_scene(scene);
            screen.display->draw(demo(30), 2);
            screen.canvas->on_text = nullptr;
            return found;
        };
        for (const FlightScene scene : MAIN_PORTRAIT_SCENES)
            for (const std::string& t : hints(s, scene))
                check::fail(__FILE__, __LINE__, sk + " " + flight_scene_name(scene) + ": a key hint on the main screen: " + t);
        // one screen keeps its key caps (Classic letters them on the live canvas; Apollo / Steampunk letter one glyph
        // per call and KSP1 / KSP2 paint their scene art on a cached canvas of their own, unseen by on_text)
        if (sk == "classic" && (hints(flat, FlightScene::Orbit).empty() || hints(flat, FlightScene::Map).empty()))
            check::fail(__FILE__, __LINE__, sk + ": no key caps on one screen");
        // INSTRUMENTS' SAS mode row: RET is unlit in demo(30) (PRO is the mode)
        s.display->set_flight_scene(FlightScene::Instruments);
        s.display->draw(demo(30), 2);
        s.canvas->flush();
        const Rect ret = instrument_face(instrument_buttons(*s.canvas, sk, false), ctl_at(Ctl::Mode0, 2));
        CHECK(ret.w > 0);
        auto sum_at = [](const Screen& screen, int x, int y) {
            const uint32_t p = screen.pixel(x, y);
            return int((p >> 16) & 255) + int((p >> 8) & 255) + int(p & 255);
        };
        const uint32_t rim = s.pixel(ret.x, ret.centery());  // a button's rail is its outermost pixel column
        const int sum = sum_at(s, ret.x, ret.centery());
        if (sk == "classic") CHECK_EQ(s.pixel(ret.x + 2, ret.centery()), 0x0a0e14u);
        if ((sk == "ksp1" || sk == "ksp2") && sum >= 200)
            check::fail(__FILE__, __LINE__, sk + ": an unlit SAS mode keeps a button's rail rim: " + std::to_string(rim));
        // the same face on one screen is still a button (Classic's raised slate, KSP's rail rim)
        flat.display->set_flight_scene(FlightScene::Instruments);
        flat.display->draw(demo(30), 2);
        flat.canvas->flush();
        const Rect one = instrument_face(instrument_buttons(*flat.canvas, sk, false), ctl_at(Ctl::Mode0, 2));
        if (sk == "classic") CHECK_EQ(flat.pixel(one.x + 2, one.centery()), 0x252e36u);
        if ((sk == "ksp1" || sk == "ksp2") && sum_at(flat, one.x, one.centery()) < 200)
            check::fail(__FILE__, __LINE__, sk + ": one screen's SAS mode lost its rail rim");
    }
}

TEST(main_portrait_orbit_scene_fills_the_canvas_and_its_lamps_do_not_act) {
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        const std::string sk = skin;
        PortraitMain m(skin);
        Screen& s = m.screen;
        Display& d = *s.display;
        const OrbitSceneLayout l = orbit_scene_layout(*s.canvas);
        const Rect screen(0, 0, s.canvas->w, s.canvas->h);
        for (const Rect& r : {l.view, l.data, l.side, l.system, l.side_key, l.system_key}) CHECK(screen.contains(r));
        CHECK(l.view.y > l.ribbon.ribbon.bottom() && !l.view.collides(l.data));
        CHECK(l.data.contains(l.side) && l.data.contains(l.system) && !l.side.collides(l.system));
        CHECK(s.canvas->h - l.data.bottom() <= 2 * s.canvas->u + 1);
        // the view is larger (in units) than the landscape scene's
        Screen flat(2520, 1680, skin);
        const OrbitSceneLayout w = orbit_scene_layout(*flat.canvas);
        CHECK(std::min(l.view.w, l.view.h) / s.canvas->u > std::min(w.view.w, w.view.h) / flat.canvas->u);
        d.set_flight_scene(FlightScene::Orbit);
        d.draw(demo(30), 2);
        CHECK(d.orbit_scene_shown());
        for (const int rotation : {90, 270}) {
            for (const auto& [r, kind] : {std::pair<Rect, OrbitHit::Kind>{l.side, OrbitHit::Side}, {l.system, OrbitHit::System}}) {
                const auto [x, y] = m.tap(r.centerx(), r.centery(), rotation);
                const auto hit = orbit_scene_hit(l, x, y);  // the layout's lamp, through the rotation
                if (!hit || hit->kind != kind) check::fail(__FILE__, __LINE__, sk + ": a click missed an ORBIT lamp");
                if (d.orbit_hit(x, y)) check::fail(__FILE__, __LINE__, sk + ": an ORBIT lamp acted on the main screen");  // D-007
            }
            CHECK(l.ribbon.tabs[size_t(FlightScene::Glance)].w == 0);  // no ribbon: the touch screen picks the scene
        }
    }
}

TEST(main_portrait_map_scene_fills_the_canvas_and_its_lamps_do_not_act) {
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        const std::string sk = skin;
        PortraitMain m(skin);
        Screen& s = m.screen;
        Display& d = *s.display;
        const MapSceneLayout l = map_scene_layout(*s.canvas);
        const Rect screen(0, 0, s.canvas->w, s.canvas->h);
        // No touch on the main screen: FOCUS / RESET VIEW / ZOOM (actions) are not drawn; the mode lamps stay.
        CHECK(l.focus.w == 0 && l.reset.w == 0 && l.zoom_in.w == 0 && l.zoom_out.w == 0);
        const Rect buttons[] = {l.follow, l.free};
        for (const Rect& r : buttons) CHECK(screen.contains(r) && l.data.contains(r));
        for (size_t i = 0; i < std::size(buttons); ++i)
            for (size_t j = i + 1; j < std::size(buttons); ++j) CHECK(!buttons[i].collides(buttons[j]));
        CHECK(l.view.y > l.ribbon.ribbon.bottom() && !l.view.collides(l.data) && l.view.contains(l.viewport));
        CHECK(s.canvas->h - l.data.bottom() <= 2 * s.canvas->u + 1);
        // the view is larger (in units) than the landscape scene's, and the buttons as wide
        Screen flat(2520, 1680, skin);
        const MapSceneLayout w = map_scene_layout(*flat.canvas);
        CHECK(std::min(l.viewport.w, l.viewport.h) / s.canvas->u > std::min(w.viewport.w, w.viewport.h) / flat.canvas->u);
        CHECK(l.follow.w / s.canvas->u >= w.follow.w / flat.canvas->u - .1);
        d.set_flight_scene(FlightScene::Map);
        d.draw(demo(30), 2);
        CHECK(d.map_shown());
        using K = MapHit::Kind;
        const std::pair<Rect, K> hits[] = {{l.follow, K::Follow}, {l.free, K::Free}, {l.viewport, K::View}};
        for (const int rotation : {90, 270}) {
            for (const auto& [r, kind] : hits) {
                const auto [x, y] = m.tap(r.centerx(), r.centery(), rotation);
                const auto hit = map_scene_hit(l, x, y);  // the layout's lamp, through the rotation
                if (!hit || hit->kind != kind) check::fail(__FILE__, __LINE__, sk + ": a click missed a MAP VIEW lamp");
                // D-007: only the view itself answers on the main screen, its lamps do not act
                const auto acted = d.map_hit(x, y);
                if (kind == K::View ? !acted || acted->kind != K::View : bool(acted))
                    check::fail(__FILE__, __LINE__, sk + ": a MAP VIEW lamp acted on the main screen");
            }
            CHECK(l.ribbon.tabs[size_t(FlightScene::Glance)].w == 0);  // no ribbon: the touch screen picks the scene
        }
    }
}

// ------------------------------------------------------------------------------------------------ SCANSAT scene
namespace {

/// The SCANSAT scene's snapshot as the poller fills it for `ctl`: the demo report (the shared fixture's values),
/// SCANsat's maps of what the control asks (demo_scansat_map, drawn as SCANsat draws one: never game data) and the
/// site readout of its focus.
Snapshot scansat_snapshot(ScansatControl& ctl, double ut = 30) {
    Snapshot s = demo(ut);
    if (!s.scansat) s.scansat = std::make_shared<const ScansatReport>(demo_scansat_report());
    const ScansatWants w = ctl.wants(s.scansat.get(), true);
    if (w.map) s.scansat_map = demo_scansat_map(*w.map);
    if (w.zoom) s.scansat_zoom = demo_scansat_map(*w.zoom);
    if (w.site) s.scansat_site = demo_scansat_site(w.site_lat, w.site_lon);
    return s;
}

bool any_text_has(const std::set<std::string>& seen, const std::string& part) {
    for (const std::string& t : seen)
        if (t.find(part) != std::string::npos) return true;
    return false;
}

}  // namespace

TEST(scansat_scene_shows_scansats_map_and_its_points_in_every_skin) {
    // SCANSAT (user, 2026-12-11: "the map rendered in the HMI screen, similar to how Scan sat map is displayed in
    // game"): SCANsat's own map, the ZOOM inset, POINTS OF INTEREST nearest first, SELECTED SITE, SCANNERS and
    // COVERAGE; every text inside the screen, the frames apart, the map 2:1, and a press on each key, on a row, on the
    // map and on each ribbon tab gives its action. KSPHMI_SHOTS writes SKIN_scansat.png and SKIN_scansat_polar.png.
    CHECK(step_scene(FlightScene::Map, 1) == FlightScene::Scansat);
    CHECK(step_scene(FlightScene::Scansat, 1) == FlightScene::Glance);
    CHECK(parse_flight_scene("scansat") == FlightScene::Scansat);
    using K = ScansatHit::Kind;
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const auto& size : SIZES) {
            const std::string sk = skin;
            Screen s(size.first, size.second, skin);
            Display& d = *s.display;
            ScansatControl& ctl = d.scansat_control();
            const Rect screen(0, 0, s.canvas->w, s.canvas->h);
            std::set<std::string> seen;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                seen.insert(t);
                if (!screen.contains(r)) check::fail(__FILE__, __LINE__, sk + ": off screen: " + t);
            };
            d.set_flight_scene(FlightScene::Scansat);
            const Snapshot snap = scansat_snapshot(ctl);
            for (int i = 0; i < 2; ++i) d.draw(snap, 2);
            CHECK(d.scansat_shown());
            const ScansatSceneLayout l = scansat_scene_layout(*s.canvas);
            const Rect frames[] = {l.map_frame, l.zoom_frame, l.poi_frame, l.site_frame, l.scanners, l.coverage};
            for (size_t i = 0; i < std::size(frames); ++i) {
                if (!screen.contains(frames[i]) || frames[i].w <= 0) check::fail(__FILE__, __LINE__, sk + ": a frame off screen");
                for (size_t j = i + 1; j < std::size(frames); ++j)
                    if (frames[i].collides(frames[j])) check::fail(__FILE__, __LINE__, sk + ": SCANSAT frames overlap");
            }
            CHECK(l.map_frame.contains(l.map) && l.zoom_frame.contains(l.zoom));
            CHECK(std::abs(l.map.w - 2 * l.map.h) <= 2 && std::abs(l.zoom.w - 2 * l.zoom.h) <= 2);
            CHECK(l.map.w > l.zoom.w);  // the body's map is the scene's largest picture
            CHECK(!l.poi_rows.empty() && l.site_rows.size() == 6);
            // the frames' titles (most skins letter titles one tracked capital at a time: classic draws them whole)
            if (sk == "classic")
                for (const char* t : {"POINTS OF INTEREST", "SELECTED SITE", "SCANNERS", "COVERAGE"})
                    if (!any_text_has(seen, t)) check::fail(__FILE__, __LINE__, sk + ": SCANSAT lacks " + t);
            const bool lettered = sk == "apollo" || sk == "steampunk";
            if (!lettered && !any_text_has(seen, "KSC")) check::fail(__FILE__, __LINE__, sk + ": SCANSAT lacks KSC");
            // every key and row
            auto at = [&](const Rect& r) { return d.scansat_hit(r.centerx(), r.centery()); };
            auto is = [&](const std::optional<ScansatHit>& h, K k, int index, const char* what) {
                if (!h || h->kind != k || h->index != index) check::fail(__FILE__, __LINE__, sk + ": a press missed " + what);
            };
            for (int i = 0; i < 4; ++i) is(at(l.types[size_t(i)]), K::Type, i, "a map type");
            for (int i = 0; i < 3; ++i) is(at(l.projections[size_t(i)]), K::Projection, i, "a projection");
            is(at(l.resource), K::Resource, 0, "ORE"), is(at(l.colour), K::Colour, 0, "COLOUR");
            const K zoom[4] = {K::ZoomOut, K::ZoomIn, K::Vessel, K::Target};
            for (int i = 0; i < 4; ++i) is(at(l.zoom_keys[size_t(i)]), zoom[i], 0, "a ZOOM key");
            is(at(l.prev), K::Prev, 0, "PREV"), is(at(l.next), K::Next, 0, "NEXT");
            const auto row = at(l.poi_rows[0]);
            is(row, K::Poi, 0, "the first point of interest");
            if (row) CHECK(std::abs(row->lat - 0.1023) < 1e-6 && std::abs(row->lon + 74.5751) < 1e-6);  // KSC, nearest
            const auto point = d.scansat_hit(l.map.centerx(), l.map.centery());
            is(point, K::MapPoint, 0, "the map");
            if (point) CHECK(std::abs(point->lat) < 1 && std::abs(point->lon) < 1);  // a rect map is centred on 0, 0
            const RibbonLayout ribbon = ribbon_layout(*s.canvas);
            for (int i = 0; i < FLIGHT_SCENES; ++i) is(at(ribbon.tabs[size_t(i)]), K::Tab, i, "a ribbon tab");
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                if (size.first == 2520) CHECK(save_png(s.surface, std::string(dir) + "/" + sk + "_scansat.png"));
            // A polar biome map, grey, focused on the vessel: drawn too (and nothing off screen).
            ScansatHit h;
            h.kind = K::Projection, h.index = int(ScansatProjection::Polar), ctl.apply(h, snap.scansat.get());
            h.kind = K::Type, h.index = int(ScansatMapType::Biome), ctl.apply(h, snap.scansat.get());
            h.kind = K::Colour, ctl.apply(h, snap.scansat.get());
            h.kind = K::Vessel, ctl.apply(h, snap.scansat.get());
            const Snapshot polar = scansat_snapshot(ctl);
            for (int i = 0; i < 2; ++i) d.draw(polar, 3);
            CHECK(d.scansat_shown());
            if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                if (size.first == 2520) CHECK(save_png(s.surface, std::string(dir) + "/" + sk + "_scansat_polar.png"));
        }
}

TEST(scansat_scene_tells_why_it_has_no_map_and_the_set_target_answer) {
    // No report yet, SCANsat missing, KSP 2: a headline instead of the map; the SET TARGET answer for a few seconds.
    Snapshot s = demo(30);
    s.scansat = nullptr;
    CHECK_EQ(scansat_notice(s).headline, "READING SCANSAT...");
    auto missing = std::make_shared<ScansatReport>();
    missing->status = ScansatReport::Status::Missing;
    s.scansat = missing;
    CHECK_EQ(scansat_notice(s).headline, "SCANSAT NOT INSTALLED");
    s.game = "ksp2";
    CHECK_EQ(scansat_notice(s).headline, "NO SCANSAT IN KSP 2");
    CHECK_EQ(scansat_reply_text("target.set 1 2", "ok"), "LANDING TARGET SET");
    CHECK_EQ(scansat_reply_text("target.clear", "ok"), "LANDING TARGET CLEARED");
    CHECK(scansat_reply_text("target.set 1 2", "off").find("HmiScansatTarget") != std::string::npos);
    for (const char* skin : {"classic", "ksp1", "bit8"}) {
        Screen sc(1920, 1080, skin);
        Display& d = *sc.display;
        std::set<std::string> seen;
        sc.canvas->on_text = [&](const std::string& t, const Rect&) { seen.insert(t); };
        d.set_flight_scene(FlightScene::Scansat);
        Snapshot m = demo(30);
        m.scansat = missing;
        d.draw(m, 2);
        CHECK(any_text_has(seen, "SCANSAT NOT INSTALLED"));
        // the plugin's "off" answer is shown while fresh
        seen.clear();
        Snapshot o = scansat_snapshot(d.scansat_control());
        ScansatReply reply;
        reply.seq = 1, reply.command = "target.set 1 2", reply.reply = "off";
        o.scansat_reply = reply;
        d.draw(o, 2);
        CHECK(any_text_has(seen, "SET TARGET IS OFF"));
    }
}

TEST(main_portrait_scansat_scene_fills_the_canvas_and_its_keys_do_not_act) {
    // Two displays: SCANSAT on the portrait main screen; its keys are on the touch screen's MAIN SCREEN sheet, so a
    // press here does nothing (D-007), and the map is larger (in units) than in landscape.
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        const std::string sk = skin;
        PortraitMain m(skin);
        Screen& s = m.screen;
        Display& d = *s.display;
        const ScansatSceneLayout l = scansat_scene_layout(*s.canvas);
        const Rect screen(0, 0, s.canvas->w, s.canvas->h);
        const Rect frames[] = {l.map_frame, l.zoom_frame, l.poi_frame, l.site_frame, l.scanners, l.coverage};
        for (size_t i = 0; i < std::size(frames); ++i) {
            if (!screen.contains(frames[i])) check::fail(__FILE__, __LINE__, sk + ": a portrait frame off screen");
            for (size_t j = i + 1; j < std::size(frames); ++j)
                if (frames[i].collides(frames[j])) check::fail(__FILE__, __LINE__, sk + ": portrait SCANSAT frames overlap");
        }
        Screen flat(2520, 1680, skin);
        const ScansatSceneLayout w = scansat_scene_layout(*flat.canvas);
        CHECK(l.map.w / s.canvas->u > w.map.w / flat.canvas->u);
        std::set<std::string> off;
        s.canvas->on_text = [&](const std::string& t, const Rect& r) {
            if (!screen.contains(r)) off.insert(t);
        };
        d.set_flight_scene(FlightScene::Scansat);
        const Snapshot snap = scansat_snapshot(d.scansat_control());
        for (int i = 0; i < 2; ++i) d.draw(snap, 2);
        CHECK(d.scansat_shown() && off.empty());
        for (const Rect& r : {l.types[0], l.zoom_keys[1], l.next, l.map})
            if (d.scansat_hit(r.centerx(), r.centery())) check::fail(__FILE__, __LINE__, sk + ": a SCANSAT key acted on the main screen");
        if (const char* dir = std::getenv("KSPHMI_SHOTS"))
            CHECK(save_png(s.surface, std::string(dir) + "/" + sk + "_scansat_portrait.png"));
    }
}

TEST(main_portrait_vessel_scene_fills_the_canvas_and_its_lamps_do_not_act) {
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        const std::string sk = skin;
        PortraitMain m(skin);
        Screen& s = m.screen;
        Display& d = *s.display;
        const VesselSceneLayout l = vessel_scene_layout(*s.canvas);
        const Rect screen(0, 0, s.canvas->w, s.canvas->h);
        for (const Rect& r : {l.view, l.data, l.key, l.drawing, l.view3d}) CHECK(screen.contains(r));
        for (const Rect& r : l.modes) CHECK(l.view.contains(r) && !r.collides(l.view3d) && !r.collides(l.key));
        CHECK(l.view.y > l.ribbon.ribbon.bottom() && !l.view.collides(l.data) && l.view.contains(l.drawing));
        CHECK(s.canvas->h - l.data.bottom() <= 2 * s.canvas->u + 1);
        // the drawing is larger (in units) than the landscape scene's, the buttons as large
        Screen flat(2520, 1680, skin);
        const VesselSceneLayout w = vessel_scene_layout(*flat.canvas);
        CHECK(l.drawing.w / s.canvas->u > w.drawing.w / flat.canvas->u);
        CHECK(l.drawing.h / s.canvas->u >= w.drawing.h / flat.canvas->u);
        CHECK(l.modes[0].w / s.canvas->u >= w.modes[0].w / flat.canvas->u - .1);
        d.set_flight_scene(FlightScene::Vessel);
        d.draw(demo(30), 2);
        CHECK(d.vessel_scene_shown());
        for (const int rotation : {90, 270}) {
            for (int i = 0; i < VESSEL_MODES; ++i) {
                const Rect& r = l.modes[size_t(i)];
                const auto [x, y] = m.tap(r.centerx(), r.centery(), rotation);
                const auto hit = vessel_scene_hit(l, x, y);  // the layout's lamp, through the rotation
                if (!hit || hit->kind != VesselHit::Mode || hit->index != i)
                    check::fail(__FILE__, __LINE__, sk + ": a click missed a VESSEL mode lamp");
                if (d.vessel_hit(x, y)) check::fail(__FILE__, __LINE__, sk + ": a VESSEL lamp acted on the main screen");
            }
            const auto [vx, vy] = m.tap(l.view3d.centerx(), l.view3d.centery(), rotation);
            const auto view = vessel_scene_hit(l, vx, vy);
            CHECK(view && view->kind == VesselHit::View);
            CHECK(!d.vessel_hit(vx, vy));  // D-007
            CHECK(l.ribbon.tabs[size_t(FlightScene::Glance)].w == 0);  // no ribbon: the touch screen picks the scene
        }
    }
}

TEST(main_portrait_cameras_scene_shows_the_picture_across_the_width_and_its_lamps_do_not_act) {
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        const std::string sk = skin;
        PortraitMain m(skin);
        Screen& s = m.screen;
        Display& d = *s.display;
        const double u = s.canvas->u;
        const CamerasSceneLayout l = cameras_scene_layout(*s.canvas);
        const Rect screen(0, 0, s.canvas->w, s.canvas->h);
        for (const Rect& r : {l.view, l.side, l.list, l.info}) CHECK(screen.contains(r));
        // No touch on the main screen: no PREV / NEXT and no key hints; the list starts under the title.
        CHECK(l.prev.w == 0 && l.next.w == 0 && l.prev_key.w == 0 && l.next_key.w == 0);
        CHECK(l.view.y > l.ribbon.ribbon.bottom() && !l.view.collides(l.side) && l.side.contains(l.list));
        CHECK(!l.list.collides(l.info) && l.rows.size() >= 6);
        for (const Rect& r : l.rows) CHECK(l.list.contains(r));
        CHECK(s.canvas->h - l.side.bottom() <= 2 * u + 1);
        // KSP's 16:9 picture fills the viewport's width (the canvas's), about as large as the landscape scene's
        const Rect shown = letterbox(l.viewport, 16.0 / 9);
        CHECK(shown.w >= l.viewport.w - 2 && l.view.w >= s.canvas->w - 3 * u);
        Screen flat(2520, 1680, skin);
        flat.canvas->scene_mask = s.canvas->scene_mask;
        const CamerasSceneLayout w = cameras_scene_layout(*flat.canvas);
        CHECK(shown.w / u > letterbox(w.viewport, 16.0 / 9).w / flat.canvas->u * .98);
        // with a feed: nothing lettered smaller than in landscape, the facts inside the panel
        const Snapshot snap = demo(0);
        auto feed = camera_state(3, 0x20c040u);
        d.set_cameras(feed);
        flat.display->set_cameras(feed);
        s.canvas->on_text = [&](const std::string& t, const Rect& r) {
            if (r.bottom() > 12.0 * u && !l.side.inflate(2, 2).contains(r) && !l.view.inflate(2, 2).contains(r) &&
                !l.ribbon.ribbon.inflate(2, 2).contains(r))
                check::fail(__FILE__, __LINE__, sk + ": text outside its panel: " + t);
        };
        d.set_flight_scene(FlightScene::Cameras);
        d.draw(snap, 1.05);
        s.canvas->on_text = nullptr;
        CHECK(d.cameras_shown());
        if (!is_retro_skin(sk)) CHECK_EQ(s.pixel(shown.centerx(), shown.centery()), 0x20c040u);  // terminal: dithered green
        const auto tall = text_heights(s, FlightScene::Cameras, snap), wide = text_heights(flat, FlightScene::Cameras, snap);
        for (const auto& [t, h] : tall) {
            const auto it = wide.find(t);
            if (t.size() >= 3 && it != wide.end() && h < it->second * portrait_floor(s, .9) - .05)
                check::fail(__FILE__, __LINE__, sk + ": smaller than in landscape: " + t);
        }
        for (const int rotation : {90, 270}) {
            using K = CamerasHit::Kind;
            for (const auto& [r, kind] : {std::pair<Rect, K>{l.viewport, K::Next}}) {
                const auto [x, y] = m.tap(r.centerx(), r.centery(), rotation);
                const auto hit = cameras_scene_hit(l, d.cameras(), x, y);  // the layout's lamp, through the rotation
                if (!hit || hit->kind != kind) check::fail(__FILE__, __LINE__, sk + ": a click missed a CAMERAS lamp");
                if (d.cameras_hit(x, y)) check::fail(__FILE__, __LINE__, sk + ": a CAMERAS lamp acted on the main screen");
            }
            const auto [px, py] = m.tap(l.rows[1].centerx(), l.rows[1].centery(), rotation);
            const auto pick = cameras_scene_hit(l, d.cameras(), px, py);
            CHECK(pick && pick->kind == CamerasHit::Pick && pick->index == 1);
            CHECK(!d.cameras_hit(px, py));  // D-007: the list picks nothing on the main screen
            CHECK(l.ribbon.tabs[size_t(FlightScene::Glance)].w == 0);  // no ribbon: the touch screen picks the scene
        }
        if (const char* dir = std::getenv("KSPHMI_SHOTS")) {
            s.canvas->flush();
            save_png(s.surface, std::string(dir) + "/" + sk + "_main_portrait_cameras_feed.png");
        }
    }
}

TEST(main_portrait_docking_scene_fills_the_canvas_without_a_ribbon) {
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        const std::string sk = skin;
        PortraitMain m(skin);
        Screen& s = m.screen;
        Display& d = *s.display;
        const double u = s.canvas->u;
        const DockingSceneLayout l = docking_scene_layout(*s.canvas);
        const Rect screen(0, 0, s.canvas->w, s.canvas->h);
        std::vector<Rect> panels = {l.view, l.ports, l.approach, l.alignment};
        for (const Rect& r : l.lamps) panels.push_back(r);
        for (size_t i = 0; i < panels.size(); ++i) {
            CHECK(screen.contains(panels[i]) && panels[i].y > l.ribbon.ribbon.bottom());
            for (size_t j = i + 1; j < panels.size(); ++j) CHECK(!panels[i].collides(panels[j]));
        }
        CHECK(l.view.contains(l.well));
        if (s.canvas->h - l.lamps[0].bottom() > 2 * u + 3)
            check::fail(__FILE__, __LINE__, sk + ": lamps end at " + std::to_string(l.lamps[0].bottom()));
        // the indicator's well is at least as large (its smaller side, in units) as the landscape one, the data
        // panels and the lamps at least as wide
        Screen flat(2520, 1680, skin);
        const DockingSceneLayout w = docking_scene_layout(*flat.canvas);
        const double fu = flat.canvas->u;
        CHECK(std::min(l.well.w, l.well.h) / u >= std::min(w.well.w, w.well.h) / fu - .2);
        CHECK(l.ports.w / u >= w.ports.w / fu && l.approach.w / u >= w.approach.w / fu - .8);
        // a pixel skin's logical canvas: a lamp's width is rounded to whole logical pixels on both screens
        const double round = pixel_skin(sk) ? 1.0 / u : 0;
        CHECK(l.lamps[0].w / u >= w.lamps[0].w / fu - round && l.lamps[0].h / u >= w.lamps[0].h / fu - .1 - round);
        d.set_flight_scene(FlightScene::Docking);
        d.draw(demo(30), 2);
        CHECK(d.docking_shown());
        // no ribbon on the main screen (the touch screen picks its scene): no tab, nothing to click
        for (int i = 0; i < FLIGHT_SCENES; ++i) CHECK(l.ribbon.tabs[size_t(i)].w == 0);
    }
}

TEST(main_portrait_contracts_scene_fills_the_canvas_and_next_page_does_not_act) {
    ContractsReport many = *demo_contracts_report(0);
    for (int i = 0; i < 4; ++i)
        for (size_t k = 0; k < 6; ++k) many.contracts.push_back(many.contracts[k]);
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        const std::string sk = skin;
        PortraitMain m(skin);
        Screen& s = m.screen;
        Display& d = *s.display;
        const double u = s.canvas->u;
        const ContractsSceneLayout l = contracts_scene_layout(*s.canvas);
        const Rect screen(0, 0, s.canvas->w, s.canvas->h);
        CHECK(screen.contains(l.summary) && screen.contains(l.list) && !l.summary.collides(l.list));
        CHECK(l.summary.y > l.ribbon.ribbon.bottom() && s.canvas->h - l.list.bottom() <= 2 * u + 1 + logical_slack(s));
        CHECK(l.next.w == 0 && l.summary.contains(l.page) && l.cells.size() == 5);  // no NEXT PAGE key there
        // the readouts are wider than the landscape strip's, and never under NEXT PAGE
        Screen flat(2520, 1680, skin);
        const ContractsSceneLayout w = contracts_scene_layout(*flat.canvas);
        for (size_t i = 0; i < l.cells.size(); ++i) {
            CHECK(l.summary.contains(l.cells[i]) && !l.cells[i].collides(l.page) && !l.cells[i].collides(l.next));
            CHECK(l.cells[i].w / u >= w.cells[i].w / flat.canvas->u);
            for (size_t j = i + 1; j < l.cells.size(); ++j) CHECK(!l.cells[i].collides(l.cells[j]));
        }
        // the cards: one column as wide as the list, each on one page inside it
        Snapshot snap = demo(0);
        snap.contracts = std::make_shared<const ContractsReport>(many);
        const auto pages = contract_pages(l.list, u, contracts_by_deadline(many));
        size_t cards = 0;
        for (const auto& page : pages)
            for (const ContractCard& card : page) {
                ++cards;
                CHECK(l.list.contains(card.r) && card.r.w >= l.list.w - 4 * u);
            }
        CHECK_EQ(cards, many.contracts.size());
        // nothing lettered smaller than in landscape with many contracts
        const auto tall = text_heights(s, FlightScene::Contracts, snap), wide = text_heights(flat, FlightScene::Contracts, snap);
        for (const auto& [t, h] : tall) {
            const auto it = wide.find(t);
            if (t.size() >= 3 && it != wide.end() && h < it->second * portrait_floor(s, .9) - .05)
                check::fail(__FILE__, __LINE__, sk + ": smaller than in landscape: " + t);
        }
        d.set_flight_scene(FlightScene::Contracts);
        d.draw(snap, 2);
        CHECK(d.contracts_shown());
        for (const int rotation : {90, 270}) {
            for (const Rect& r : {l.page, l.list}) {
                const auto [x, y] = m.tap(r.centerx(), r.centery(), rotation);
                const auto hit = contracts_scene_hit(l, x, y);  // the layout's lamp, through the rotation
                if (!hit || hit->kind != ContractsHit::NextPage) check::fail(__FILE__, __LINE__, sk + ": a click missed NEXT PAGE");
                if (d.contracts_hit(x, y)) check::fail(__FILE__, __LINE__, sk + ": NEXT PAGE acted on the main screen");  // D-007
            }
            CHECK(l.ribbon.tabs[size_t(FlightScene::Glance)].w == 0);  // no ribbon: the touch screen picks the scene
        }
        if (const char* dir = std::getenv("KSPHMI_SHOTS")) {
            s.canvas->flush();
            save_png(s.surface, std::string(dir) + "/" + sk + "_main_portrait_contracts_many.png");
        }
    }
}

TEST(main_portrait_facility_screens_fill_the_canvas_in_every_skin) {
    // Outside flight the main screen's facility screens (the Space Center, each building, the Tracking Station) use
    // the portrait canvas too: the SPACE PROGRAM strip, the building's data and the checklist across the width.
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        const std::string sk = skin;
        PortraitMain m(skin);
        Screen& s = m.screen;
        const double u = s.canvas->u;
        Screen flat(2520, 1680, skin);
        const TrackingLayout t = tracking_layout(*s.canvas, 12.0 * u), tw = tracking_layout(*flat.canvas, 12.0 * u);
        const Rect screen(0, 0, s.canvas->w, s.canvas->h);
        for (const Rect& r : {t.status, t.map, t.fleet}) CHECK(screen.contains(r) && r.w >= s.canvas->w - 6 * u);
        CHECK(!t.status.collides(t.map) && !t.map.collides(t.fleet) && s.canvas->h - t.fleet.bottom() <= 2 * u + 1 + logical_slack(s));
        CHECK(std::min(t.map.w, t.map.h) / u >= std::min(tw.map.w, tw.map.h) / flat.canvas->u - .5);
        for (const auto& view : views()) {
            for (const bool fleet : {true, false}) {
                Snapshot snap = demo_tracking(0);
                snap.scene = view.key;
                if (!fleet) snap.fleet.reset();
                CHECK(has_main_portrait_screen(snap));
                const std::string who = sk + " " + view.key + (fleet ? "" : " (no fleet)");
                bool any = false;
                s.canvas->on_text = [&](const std::string& text, const Rect& r) {
                    any = true;
                    if (!screen.contains(r)) check::fail(__FILE__, __LINE__, who + ": text outside the canvas: " + text);
                };
                s.display->draw(snap, 100.2);
                s.canvas->on_text = nullptr;
                CHECK(any);
                const auto tall = text_heights(s, FlightScene::Instruments, snap);
                const auto wide = text_heights(flat, FlightScene::Instruments, snap);
                for (const auto& [text, h] : tall) {
                    const auto it = wide.find(text);
                    if (text.size() >= 3 && it != wide.end() && h < it->second * portrait_floor(s, is_retro_skin(std::string(skin)) ? .85 : .9) - .05)
                        check::fail(__FILE__, __LINE__, who + ": smaller than in landscape: " + text + " " +
                                                            std::to_string(h) + "u vs " + std::to_string(it->second) + "u");
                }
                if (const char* dir = std::getenv("KSPHMI_SHOTS"))
                    if (fleet) {
                        s.display->draw(snap, 100.2);
                        s.canvas->flush();
                        save_png(s.surface, std::string(dir) + "/" + sk + "_main_portrait_" + view.key + ".png");
                    }
            }
        }
    }
}

TEST(main_portrait_waiting_screens_fill_the_canvas_in_every_skin) {
    // Every waiting screen (LINK SEARCH, LINK LOST, NOT IN FLIGHT, the SIMULATOR's LINK SEARCH) uses the main screen's
    // portrait canvas too (none is letterboxed any more): every string inside the canvas, the build line shown, the
    // text spread down the canvas and never smaller than on the landscape screen.
    std::string build = build_id();
    build.erase(std::remove(build.begin(), build.end(), ' '), build.end());
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        const std::string sk = skin;
        PortraitMain m(skin);
        Screen& s = m.screen;
        Screen flat(2520, 1680, skin);
        const Rect screen(0, 0, s.canvas->w, s.canvas->h);
        for (const char* kind : {"search", "lost", "noflight", "sim"}) {
            const Snapshot snap = demo_waiting(kind);
            CHECK(snap.state != State::Flight && snap.link_lost == (std::string(kind) == "lost"));
            CHECK(has_main_portrait_screen(snap));
            const std::string who = sk + " " + kind;
            std::string all;
            double lowest = 0, middle = 0;
            s.canvas->on_text = [&](const std::string& text, const Rect& r) {
                all += text;
                lowest = std::max(lowest, double(r.bottom()));
                if (r.y > s.canvas->h * .45 && r.bottom() < s.canvas->h * .8) middle = std::max(middle, double(r.y));
                if (!screen.contains(r)) check::fail(__FILE__, __LINE__, who + ": text outside the canvas: " + text);
            };
            s.display->draw(snap, 2);
            s.canvas->on_text = nullptr;
            all.erase(std::remove(all.begin(), all.end(), ' '), all.end());
            if (all.find(build) == std::string::npos) check::fail(__FILE__, __LINE__, who + ": no build line");
            // from the header to the foot: the build / network lines near the bottom, text in the middle
            if (lowest < s.canvas->h - 8 * s.canvas->u) check::fail(__FILE__, __LINE__, who + ": nothing at the foot");
            if (middle <= 0) check::fail(__FILE__, __LINE__, who + ": nothing in the middle of the canvas");
            const auto tall = text_heights(s, FlightScene::Instruments, snap);
            const auto wide = text_heights(flat, FlightScene::Instruments, snap);
            for (const auto& [text, h] : tall) {
                // a sentence wrapped on the narrow canvas: each line against the landscape sentence holding it
                auto it = wide.find(text);
                if (it == wide.end())
                    it = std::find_if(wide.begin(), wide.end(),
                                      [&](const auto& w) { return w.first.find(text) != std::string::npos; });
                if (text.size() >= 3 && it != wide.end() && h < it->second * portrait_floor(s, .9) - .05)
                    check::fail(__FILE__, __LINE__, who + ": smaller than in landscape: " + text + " " +
                                                        std::to_string(h) + "u vs " + std::to_string(it->second) + "u");
            }
            if (const char* dir = std::getenv("KSPHMI_SHOTS")) {
                s.display->draw(snap, 2);
                s.canvas->flush();
                save_png(s.surface, std::string(dir) + "/" + sk + "_main_portrait_waiting_" + kind + ".png");
            }
        }
    }
}

TEST(main_portrait_editor_fills_the_canvas_in_every_skin) {
    // The VAB / SPH editor (a ship report) on the main screen's portrait canvas: construction (delta-v, destinations,
    // vehicle) and the actions / crew / cargo pages, every panel inside the canvas without overlaps, no text smaller
    // than in landscape.
    std::ifstream file(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/editor_report_v1.txt");
    std::stringstream text;
    text << file.rdbuf();
    const auto parsed = parse_ship_report(text.str());
    CHECK(parsed.has_value());
    if (!parsed) return;
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        const std::string sk = skin;
        PortraitMain m(skin);
        Screen& s = m.screen;
        Screen flat(2520, 1680, skin, repo_config());
        Screen tallr(s.canvas->real_w(), s.canvas->real_h(), skin, repo_config());
        set_main_portrait(*tallr.canvas);
        tallr.canvas->scene_mask = s.canvas->scene_mask;
        const Rect screen(0, 0, tallr.canvas->w, tallr.canvas->h);
        for (const char* mode : {"construction", "actions", "crew", "cargo"}) {
            for (const char* variant : {"", "kerbalx", "pending"}) {
                if (*variant && std::string(mode) != "construction") continue;
                auto data = *variant ? *sample_ship(variant) : *parsed;
                data.editor_mode = mode;
                Snapshot snap = vab(std::make_shared<const ShipReport>(data));
                snap.received = 0;
                CHECK(has_main_portrait_screen(snap));
                const std::string who = sk + " " + mode + " " + variant;
                std::vector<std::pair<std::string, Rect>> panels;
                tallr.display->on_vab_panel = [&](const std::string& name, const Rect& r) { panels.emplace_back(name, r); };
                tallr.canvas->on_text = [&](const std::string& t, const Rect& r) {
                    if (!screen.contains(r)) check::fail(__FILE__, __LINE__, who + ": text outside the canvas: " + t);
                };
                tallr.display->draw(snap, 0);
                tallr.canvas->on_text = nullptr;
                tallr.display->on_vab_panel = nullptr;
                CHECK(!panels.empty());
                for (size_t i = 0; i < panels.size(); ++i) {
                    if (!screen.contains(panels[i].second))
                        check::fail(__FILE__, __LINE__, who + ": panel outside the canvas: " + panels[i].first);
                    for (size_t j = i + 1; j < panels.size(); ++j)
                        if (panels[i].first != panels[j].first && panels[i].second.collides(panels[j].second) &&
                            !panels[i].second.contains(panels[j].second) && !panels[j].second.contains(panels[i].second))
                            check::fail(__FILE__, __LINE__, who + ": panels overlap: " + panels[i].first + " / " + panels[j].first);
                }
                const auto tall = text_heights(tallr, FlightScene::Instruments, snap);
                const auto wide = text_heights(flat, FlightScene::Instruments, snap);
                for (const auto& [t, h] : tall) {
                    const auto it = wide.find(t);
                    if (t.size() >= 3 && it != wide.end() && h < it->second * portrait_floor(s, .9) - .05)
                        check::fail(__FILE__, __LINE__, who + ": smaller than in landscape: " + t + " " +
                                                            std::to_string(h) + "u vs " + std::to_string(it->second) + "u");
                }
                if (const char* dir = std::getenv("KSPHMI_SHOTS")) {
                    tallr.display->draw(snap, 0);
                    tallr.canvas->flush();
                    save_png(tallr.surface, std::string(dir) + "/" + sk + "_main_portrait_editor_" + mode + variant + ".png");
                }
            }
        }
    }
}

// ------------------------------------------------------------------------------------------------------------------
// Layout audit (visual QA, 2026-12-05; docs/design-reviews/visual-qa-20261205.md): every scene, skin and screen
// shape is drawn with Canvas::on_box / on_layout_text and the reported texts, frames and keys must keep the layout
// rules: a key's legend and a frame's title stay inside their own box, nothing crosses a frame's border or sits on
// its title band, keys do not overlap each other, texts do not overlap each other and nothing leaves the canvas.
// KSPHMI_LAYOUT_CASE=substring runs only the matching cases; KSPHMI_LAYOUT_REPORT=FILE writes every defect.
namespace {

struct LayoutAudit {
    struct Item {
        enum What { Text, Box } what = Text;
        std::string s;
        Rect r;                   ///< a text's ink box, a box's rect
        Canvas::LayoutBox box;    ///< Box: itself
        bool owned = false;
        Canvas::LayoutBox owner;  ///< Text: the frame / key lettering it
        Rect clip;
        int order = 0;
    };
    std::vector<Item> items;
    int tol = 2, w = 0, h = 0;
    const Canvas* canvas = nullptr;

    /// The capitals' ink of a text box (line box minus ascender room and descender).
    static Rect ink(const Rect& r) {
        const int top = r.y + int(r.h * .2), bottom = r.y + int(std::ceil(r.h * .8));
        return Rect(r.x + 1, top, std::max(1, r.w - 2), std::max(1, bottom - top));
    }
    void attach(Canvas& c) {
        canvas = &c, w = c.w, h = c.h;
        tol = std::max(2, int(.25 * c.u));
        c.on_box = [this](const Canvas::LayoutBox& b) {
            for (const Item& i : items)  // a box drawn again (art then live, a second frame)
                if (i.what == Item::Box && i.box.kind == b.kind && i.r == b.r && i.box.band == b.band && i.s == b.title) return;
            Item i;
            i.what = Item::Box, i.box = b, i.r = b.r, i.s = b.title, i.order = int(items.size());
            items.push_back(i);
        };
        c.on_layout_text = [this](const std::string& s, const Rect& r, const Canvas::LayoutBox* o) {
            if (s.find_first_not_of(' ') == std::string::npos || r.w <= 0 || r.h <= 0) return;
            const Rect k = ink(r);
            for (const Item& i : items)  // the same text again, or its shadow a pixel or two away
                if (i.what == Item::Text && i.s == s && std::abs(i.r.x - k.x) <= 3 && std::abs(i.r.y - k.y) <= 3) return;
            Item i;
            i.what = Item::Text, i.s = s, i.r = k, i.order = int(items.size());
            if (o) i.owned = true, i.owner = *o;
            const Rect cl = canvas->clip();
            i.clip = cl.w > 0 && cl.h > 0 ? cl : Rect(0, 0, w, h);
            items.push_back(i);
        };
    }
    static void detach(Canvas& c) { c.on_box = nullptr, c.on_layout_text = nullptr; }

    static std::string at(const Rect& r) {
        return std::to_string(r.x) + "," + std::to_string(r.y) + " " + std::to_string(r.w) + "x" + std::to_string(r.h);
    }
    bool hidden(const Item& x) const {
        for (const Item& c : items)
            if (c.what == Item::Box && c.box.kind == Canvas::LayoutBox::Cover && c.order > x.order &&
                c.r.contains(Rect(x.r.centerx(), x.r.centery(), 1, 1)))
                return true;
        // Text drawn outside the clip is not on screen (ORBIT and MAP clip their markers to the panel).
        return x.what == Item::Text && !x.clip.collides(x.r);
    }
    /// `a` crosses `b` by more than the tolerance in both directions.
    bool overlaps(const Rect& a, const Rect& b) const {
        const Rect i = a.clip(b);
        return i.w > tol && i.h > tol;
    }
    bool within(const Rect& outer, const Rect& inner) const { return outer.inflate(2 * tol, 2 * tol).contains(inner); }

    std::vector<std::string> defects() const {
        std::vector<std::string> out;
        std::vector<const Item*> texts, frames, keys;
        for (const Item& i : items) {
            if (hidden(i)) continue;
            if (i.what == Item::Text) texts.push_back(&i);
            else if (i.box.kind == Canvas::LayoutBox::Frame) frames.push_back(&i);
            else if (i.box.kind == Canvas::LayoutBox::Key && i.r.w > 0) keys.push_back(&i);
        }
        const Rect screen(0, 0, w, h);
        auto q = [](const std::string& s) { return "'" + s + "'"; };
        for (const Item* t : texts) {
            if (!within(screen, t->r)) out.push_back("off screen: " + q(t->s) + " at " + at(t->r));
            else if (!within(t->clip, t->r)) out.push_back("cut by its clip: " + q(t->s) + " at " + at(t->r));
            if (t->owned) {
                const Rect area = t->owner.label.w > 0 ? t->owner.label : t->owner.r;
                if (area.w > 0 && !within(area, t->r))
                    out.push_back(std::string(t->owner.kind == Canvas::LayoutBox::Key ? "legend outside its key " : "title outside its band ") +
                                  q(t->owner.title) + ": " + q(t->s) + " at " + at(t->r) + " in " + at(area));
            }
        }
        // Frames: their contents inside the border and off the title band.
        for (const Item* f : frames) {
            auto check_item = [&](const Rect& x, const std::string& what) {
                if (f->r.w > 0 && (x.contains(f->r) || f->r.contains(x) && x == f->r)) return;
                if (f->r.w > 0 && overlaps(x, f->r) && !within(f->r, x))
                    out.push_back(what + " crosses the border of frame " + q(f->s) + " " + at(f->r) + " at " + at(x));
                // On the band: straddling its edge (an item wholly inside the band is a header-row chip by design; it
                // must still keep off the title, which the overlap checks below see).
                if (f->box.band.w > 0 && overlaps(x, f->box.band) && !(f->r.w > 0 && x.contains(f->r)) &&
                    !x.contains(f->box.band) && !within(f->box.band, x))
                    out.push_back(what + " across the title band of " + q(f->s) + " " + at(f->box.band) + " at " + at(x));
            };
            for (const Item* t : texts) {
                if (t->owned && t->owner.kind == Canvas::LayoutBox::Frame) continue;  // a title: checked above
                if (t->owned) continue;  // a legend: its key is checked
                if (t->s == f->s) continue;  // the title lettered again (a caution tab)
                check_item(t->r, "text " + q(t->s));
            }
            for (const Item* k : keys) check_item(k->r, "key " + q(k->s));
            for (const Item* g : frames) {
                if (g == f || g->r.w <= 0 || g->r == f->r || g->s == f->s) continue;
                // Steampunk's name plate sits on its own group's top rail (a plate drawn apart from the frame).
                const Rect& b = f->box.band;
                if (f->r.w == 0 && g->r.x <= b.x && g->r.right() >= b.right() && b.y <= g->r.y && b.bottom() >= g->r.y)
                    continue;
                check_item(g->r, "frame " + q(g->s));
            }
        }
        // Keys do not overlap; free text does not straddle a key's edge.
        for (size_t i = 0; i < keys.size(); ++i) {
            for (size_t j = i + 1; j < keys.size(); ++j) {
                const Rect &a = keys[i]->r, &b = keys[j]->r;
                if (a == b || a.contains(b) || b.contains(a)) continue;
                if (overlaps(a, b)) out.push_back("keys overlap: " + q(keys[i]->s) + " " + at(a) + " / " + q(keys[j]->s) + " " + at(b));
            }
            for (const Item* t : texts)
                if (!t->owned && overlaps(t->r, keys[i]->r) && !within(keys[i]->r, t->r))
                    out.push_back("text " + q(t->s) + " over the edge of key " + q(keys[i]->s) + " " + at(keys[i]->r) + " at " + at(t->r));
        }
        // Texts do not overlap each other (a shadow under its own text is one text).
        for (size_t i = 0; i < texts.size(); ++i)
            for (size_t j = i + 1; j < texts.size(); ++j) {
                const Item &a = *texts[i], &b = *texts[j];
                if (a.s == b.s && std::abs(a.r.x - b.r.x) <= 3 && std::abs(a.r.y - b.r.y) <= 3) continue;
                // One key's legend in the art and again on its lit face (which covers the art) is one legend.
                if (a.owned && b.owned && a.owner.kind == b.owner.kind && a.owner.r == b.owner.r) continue;
                if (overlaps(a.r, b.r)) out.push_back("texts overlap: " + q(a.s) + " " + at(a.r) + " / " + q(b.s) + " " + at(b.r));
            }
        return out;
    }
};

/// Collects defects per case; fails once at the end with every defect listed (and in KSPHMI_LAYOUT_REPORT).
struct AuditRun {
    std::map<std::string, std::vector<std::string>> found;  // case -> defects
    int cases = 0;
    const char* only = std::getenv("KSPHMI_LAYOUT_CASE");
    bool wanted(const std::string& who) const { return !only || who.find(only) != std::string::npos; }
    void take(const std::string& who, const LayoutAudit& a) {
        ++cases;
        std::vector<std::string> d = a.defects();
        std::sort(d.begin(), d.end());
        d.erase(std::unique(d.begin(), d.end()), d.end());
        if (!d.empty()) found[who] = d;
    }
    void finish(const char* file, int line) {
        size_t n = 0;
        std::string all;
        for (const auto& [who, list] : found)
            for (const auto& d : list) all += who + ": " + d + "\n", ++n;
        if (const char* path = std::getenv("KSPHMI_LAYOUT_REPORT")) {
            std::ofstream f(path);
            f << all;
        }
        std::printf("layout audit: %d cases, %zu with defects, %zu defects\n", cases, found.size(), n);
        if (n) {
            size_t shown = 0;
            for (const auto& [who, list] : found)
                for (const auto& d : list)
                    if (shown++ < 60) check::fail(file, line, who + ": " + d);
            if (shown > 60) check::fail(file, line, std::to_string(shown - 60) + " more layout defects (KSPHMI_LAYOUT_REPORT=FILE)");
        }
    }
};

const char* const AUDIT_SKINS[] = {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"};

/// Draws `snap` twice on `s` (the art pass, then live frames) with the audit attached.
void audit_draw(AuditRun& run, const std::string& who, Screen& s, const Snapshot& snap, double now = 100.0) {
    LayoutAudit a;
    a.attach(*s.canvas);
    s.display->draw(snap, now);
    const size_t first = a.items.size();
    s.display->draw(snap, now + .1);
    LayoutAudit::detach(*s.canvas);
    if (std::getenv("KSPHMI_LAYOUT_DUMP")) {  // every text box seen, to diff one case between two platforms
        std::printf("DUMP %s first=%zu\n", who.c_str(), first);
        for (const auto& i : a.items)
            if (i.what == LayoutAudit::Item::Text) std::printf("  %d '%s' %s\n", i.order, i.s.c_str(), LayoutAudit::at(i.r).c_str());
    }
    run.take(who, a);
}

Snapshot audit_waiting(const std::string& kind) { return demo_waiting(kind); }

}  // namespace

TEST(layout_audit_every_scene_keeps_texts_and_keys_inside_their_frames) {
    AuditRun run;
    const std::pair<int, int> sizes[] = {{1920, 1080}, {2520, 1680}, {1600, 1200}};
    const char* waits[] = {"search", "lost", "noflight", "sim"};
    // Single screen, landscape.
    for (const char* skin : AUDIT_SKINS)
        for (const auto& size : sizes) {
            const std::string base = std::string(skin) + " " + std::to_string(size.first) + "x" + std::to_string(size.second) + " ";
            for (int f = 0; f < FLIGHT_SCENES; ++f) {
                const FlightScene scene = static_cast<FlightScene>(f);
                const std::string who = base + flight_scene_name(scene);
                if (!run.wanted(who)) continue;
                Screen s(size.first, size.second, skin);
                MechJebInput mj;
                CockpitInput ci;
                s.display->set_mechjeb_input(&mj);
                s.display->set_cockpit_input(&ci);
                s.display->set_flight_scene(scene);
                audit_draw(run, who, s, demo(600));
            }
            for (int p = 1; p < MJ_PAGE_COUNT; ++p) {
                const std::string who = base + "mechjeb " + mj_page_name(static_cast<MjPage>(p));
                if (!run.wanted(who)) continue;
                Screen s(size.first, size.second, skin);
                MechJebInput mj;
                mj.set_page(static_cast<MjPage>(p));
                s.display->set_mechjeb_input(&mj);
                s.display->set_flight_scene(FlightScene::MechJeb);
                audit_draw(run, who, s, demo(600));
            }
            const std::vector<std::pair<std::string, Snapshot>> others = {
                {"eva", demo_eva(30)}, {"descent", demo_descent(30)}, {"tracking demo", demo_tracking(30)}};
            for (const auto& [name, snap] : others) {
                for (const FlightScene scene : {FlightScene::Instruments, FlightScene::Cockpit, FlightScene::Map}) {
                    const std::string who = base + name + " " + flight_scene_name(scene);
                    if (!run.wanted(who)) continue;
                    Screen s(size.first, size.second, skin);
                    CockpitInput ci;
                    s.display->set_cockpit_input(&ci);
                    s.display->set_flight_scene(scene);
                    audit_draw(run, who, s, snap);
                }
            }
            for (const auto& view : views()) {
                const std::string who = base + "facility " + view.key;
                if (!run.wanted(who)) continue;
                Screen s(size.first, size.second, skin);
                audit_draw(run, who, s, demo_facility(view.key));
            }
            for (const char* scene : {"vab", "sph"})
                for (const char* mode : {"actions", "crew"}) {
                    const std::string who = base + "editor " + scene + " " + mode;
                    if (!run.wanted(who)) continue;
                    Screen s(size.first, size.second, skin);
                    audit_draw(run, who, s, demo_facility(scene, mode));
                }
            for (const char* wait : waits) {
                const std::string who = base + "waiting " + wait;
                if (!run.wanted(who)) continue;
                Screen s(size.first, size.second, skin);
                audit_draw(run, who, s, audit_waiting(wait));
            }
        }
    // Two screens: the main screen in portrait.
    for (const char* skin : AUDIT_SKINS) {
        const std::string base = std::string(skin) + " main portrait ";
        for (const FlightScene scene : scenes_except({FlightScene::Cockpit, FlightScene::MechJeb})) {
            const std::string who = base + flight_scene_name(scene);
            if (!run.wanted(who)) continue;
            PortraitMain m(skin);
            m.screen.display->set_flight_scene(scene);
            audit_draw(run, who, m.screen, demo(600));
        }
        for (const auto& view : views()) {
            const std::string who = base + "facility " + view.key;
            if (!run.wanted(who)) continue;
            PortraitMain m(skin);
            audit_draw(run, who, m.screen, demo_facility(view.key));
        }
        for (const char* mode : {"construction", "actions", "crew"}) {
            const std::string who = base + "editor vab " + mode;
            if (!run.wanted(who)) continue;
            PortraitMain m(skin);
            audit_draw(run, who, m.screen, demo_facility("vab", mode));
        }
        for (const char* wait : waits) {
            const std::string who = base + "waiting " + wait;
            if (!run.wanted(who)) continue;
            PortraitMain m(skin);
            audit_draw(run, who, m.screen, audit_waiting(wait));
        }
        {
            const std::string who = base + "descent";
            if (run.wanted(who)) {
                PortraitMain m(skin);
                m.screen.display->set_flight_scene(FlightScene::Instruments);
                audit_draw(run, who, m.screen, demo_descent(30));
            }
        }
    }
    // Two screens: the touch screen's portrait COCKPIT / MECHJEB and its facility panel.
    for (const char* skin : AUDIT_SKINS) {
        const std::string base = std::string(skin) + " touch ";
        for (const auto& [name, snap] : std::vector<std::pair<std::string, Snapshot>>{{"", demo(600)}, {"eva ", demo_eva(30)}, {"descent ", demo_descent(30)}}) {
            const std::string who = base + name + "cockpit";
            if (!run.wanted(who)) continue;
            PortraitTouch t(skin);
            CockpitInput ci;
            t.screen.display->set_cockpit_input(&ci);
            t.screen.display->set_flight_scene(FlightScene::Cockpit);
            audit_draw(run, who, t.screen, snap);
        }
        for (int p = 0; p < MJ_PAGE_COUNT; ++p) {
            const std::string who = base + "mechjeb " + mj_page_name(static_cast<MjPage>(p));
            if (!run.wanted(who)) continue;
            PortraitTouch t(skin);
            MechJebInput mj;
            mj.set_page(static_cast<MjPage>(p));
            t.screen.display->set_mechjeb_input(&mj);
            t.screen.display->set_flight_scene(FlightScene::MechJeb);
            audit_draw(run, who, t.screen, demo(600));
        }
        for (const char* scene : {"space_center", "mission_control", "tracking_station", "vab", "sph", "", "mainmenu"})
            for (const char* state : {"idle", "pending", "reply"}) {
                const std::string who = base + "panel " + (*scene ? scene : "waiting") + " " + state;
                if (!run.wanted(who)) continue;
                TouchPanelScreen t(skin);
                FacilityInput input;
                t.screen.display->set_facility_input(&input);
                Snapshot snap = std::string(scene).empty() ? Snapshot{} : demo_facility(scene);
                if (std::string(scene) == "mainmenu") snap = Snapshot{}, snap.state = State::NoVessel, snap.scene = "mainmenu";
                snap.server = "kRPC 192.168.1.20:50000";
                const TouchPanelLayout l = touch_panel_layout(*t.screen.canvas, touch_panel_kind(snap));
                input.update(snap, 0);
                if (std::string(state) != "idle" && !l.buttons.empty()) input.press(l.buttons.front().key, snap, 99.5);
                if (std::string(state) == "reply" && !l.buttons.empty()) {
                    snap.facility_reply = FacilityReply{7, touch_key_target(l.buttons.front().key), "disabled", ""};
                    input.update(snap, 99.6);
                }
                audit_draw(run, who, t.screen, snap);
            }
    }
    // Contract popups over a flight scene.
    {
        ContractEvent done;
        done.seq = 1, done.kind = ContractEvent::Kind::Completed;
        done.contract = "Position satellite in a specific highly elliptical, polar orbit of the Mun with a long title.";
        done.funds = 73002, done.reputation = 18, done.science = 4.5;
        const auto events = std::make_shared<const std::vector<ContractEvent>>(std::vector<ContractEvent>{done});
        for (const char* skin : AUDIT_SKINS)
            for (const auto& size : sizes) {
                const std::string who = std::string(skin) + " " + std::to_string(size.first) + "x" + std::to_string(size.second) + " contract popup";
                if (!run.wanted(who)) continue;
                Screen s(size.first, size.second, skin);
                Snapshot snap = demo(0);
                snap.contract_events = events;
                s.display->draw(snap, 99);
                audit_draw(run, who, s, snap, 100);
            }
    }
    // The touch screen's control strip, its scene picker and the MAIN SCREEN sheet (overlay canvas, theme colours).
    {
        const ScreenLayout l = screen_layout(1920, 1080, 90, 1.0, true, true);
        SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, l.w, l.h, 32, SDL_PIXELFORMAT_ARGB8888);
        SDL_Renderer* r = SDL_CreateSoftwareRenderer(surface);
        {
            Canvas c(r, l.w, l.h, false);
            ControlStrip strip;
            const auto main_scenes = scenes_except({FlightScene::Cockpit, FlightScene::MechJeb});
            strip.layout(l.strip, l.picker, main_scenes);
            for (const FlightScene scene : main_scenes)
                for (const char* what : {"strip", "picker", "controls", "scenes"}) {
                    const std::string who = std::string("overlay ") + what + " " + flight_scene_name(scene);
                    if (!run.wanted(who)) continue;
                    LayoutAudit a;
                    a.attach(c);
                    strip.set_picker_open(std::string(what) == "picker");
                    paint_control_strip(c, strip, StripView{scene, FlightScene::Cockpit});
                    if (std::string(what) == "controls" || std::string(what) == "scenes") {
                        SheetView v;
                        v.main_scene = scene, v.scenes = main_scenes, v.cameras = {"Dock cam", "Hull cam"}, v.camera = 0;
                        TouchSheet sheet;
                        sheet.open(scene, 0);
                        if (std::string(what) == "scenes") sheet.set_tab(TouchSheet::Tab::Scenes);
                        sheet.layout(sheet_area_of(l), v);
                        paint_touch_sheet(c, sheet);
                    }
                    c.flush();
                    LayoutAudit::detach(c);
                    run.take(who, a);
                }
            strip.set_picker_open(false);
        }
        SDL_DestroyRenderer(r);
        SDL_FreeSurface(surface);
    }
    run.finish(__FILE__, __LINE__);
}

TEST(main_portrait_editor_has_no_page_strip_the_touch_screen_has_the_keys) {
    // User, 2026-12-05: the main screen's portrait editor drops the BUILD / ACTIONS / CREW & CARGO strip (the touch
    // screen's editor panel has those keys); the single landscape screen keeps it.
    for (const char* skin : {"ksp1", "ksp2"})
        for (const char* mode : {"construction", "actions", "crew"}) {
            auto strip_drawn = [&](Screen& s) {
                std::set<std::string> texts;
                s.canvas->on_text = [&](const std::string& t, const Rect&) { texts.insert(t); };
                s.display->draw(demo_facility("vab", mode), 100);
                s.display->draw(demo_facility("vab", mode), 100.1);
                s.canvas->on_text = nullptr;
                return texts.count("CREW & CARGO") > 0;
            };
            PortraitMain m(skin);
            Screen flat(2520, 1680, skin);
            if (strip_drawn(m.screen)) check::fail(__FILE__, __LINE__, std::string(skin) + " " + mode + ": strip in portrait");
            if (!strip_drawn(flat)) check::fail(__FILE__, __LINE__, std::string(skin) + " " + mode + ": no strip in landscape");
        }
}

TEST(touch_editor_panel_lists_contracts_and_launch_takes_two_presses) {
    // User, 2026-12-05: the VAB / SPH touch panel lists the active contracts (title, next requirement, deadline and
    // rewards, only what the game told), pages them with MORE CONTRACTS, keeps the page keys and SPACE CENTER, and has
    // a LAUNCH! key: the first press arms it (red, countdown), the second sends "launch" with confirm.
    TouchPanelScreen t("ksp1");
    Screen& s = t.screen;
    const TouchPanelLayout l = touch_panel_layout(*s.canvas, TouchPanel::Editor);
    std::map<TouchKey, Rect> key;
    for (const TouchButton& b : l.buttons) key[b.key] = b.r;
    for (TouchKey k : {TouchKey::Launch, TouchKey::SpaceCenter, TouchKey::PageBuild, TouchKey::PageActions,
                       TouchKey::PageCrew, TouchKey::ContractsNext})
        CHECK(key.count(k) && key[k].w >= 90 && key[k].h >= 90);
    CHECK(touch_contracts_per_page(l) >= 3);
    Snapshot vab = demo_facility("vab");
    CHECK(vab.fleet && touch_contracts(vab).size() == 3);
    FacilityInput input;
    s.display->set_facility_input(&input);
    input.update(vab, 0);
    std::set<std::string> texts;
    s.canvas->on_text = [&](const std::string& x, const Rect&) { texts.insert(x); };
    s.display->draw(vab, 1);
    CHECK(texts.count("RESCUE BILL KERMAN FROM ORBIT OF KERBIN") && texts.count("NEXT: RENDEZVOUS WITH BILL KERMAN"));
    bool due = false;
    for (const auto& x : texts) due = due || x.rfind("DUE IN 9D 3H", 0) == 0;
    CHECK(due);
    int dues = 0;  // "Explore the Mun" has no deadline: only two contracts say DUE IN
    for (const auto& x : texts) dues += x.rfind("DUE IN", 0) == 0;
    CHECK_EQ(dues, 2);
    // LAUNCH!: first press arms, nothing sent; the second within ARM s sends launch confirm.
    CHECK(touch_key_enabled(TouchKey::Launch, vab) && !touch_key_enabled(TouchKey::Launch, demo_facility("space_center")));
    CHECK(input.press(TouchKey::Launch, vab, 10).empty() && input.launch_armed(10.5));
    CHECK(input.press(TouchKey::Launch, vab, 10.05).empty() && input.launch_armed(10.5));  // a double tap only arms it
    texts.clear();
    s.display->draw(vab, 10.5);
    bool armed_drawn = false;
    for (const auto& x : texts) armed_drawn = armed_drawn || x.find("ARMED") != std::string::npos;
    CHECK(armed_drawn);
    auto cmds = input.press(TouchKey::Launch, vab, 12);
    CHECK(cmds.size() == 1 && cmds[0].kind == Command::GoFacility && cmds[0].key == "launch" && cmds[0].value == 1);
    CHECK(!input.launch_armed(12.1));
    // Too late: the arming lapses and the next press arms again.
    FacilityInput late;
    CHECK(late.press(TouchKey::Launch, vab, 20).empty() && late.press(TouchKey::Launch, vab, 20 + FacilityInput::ARM + .1).empty());
    CHECK(facility_reply_text(FacilityReply{1, "launch", "ok", ""}).find("LAUNCH") == 0);
    CHECK(facility_reply_text(FacilityReply{1, "launch", "refused", "empty_craft"}).find("EMPTY") != std::string::npos);
    // Paging: more contracts than a page holds.
    auto many = std::make_shared<Fleet>(*vab.fleet);
    for (int i = 0; i < 9; ++i) many->contract_list.push_back({"Contract " + std::to_string(i), std::nullopt, 100, std::nullopt, std::nullopt, ""});
    Snapshot paged = vab;
    paged.fleet = many;
    CHECK(touch_key_enabled(TouchKey::ContractsNext, paged));
    texts.clear();
    s.display->draw(paged, 30);
    CHECK(texts.count("PAGE 1 / " + std::to_string((12 + touch_contracts_per_page(l) - 1) / touch_contracts_per_page(l))));
    input.press(TouchKey::ContractsNext, paged, 31);
    texts.clear();
    s.display->draw(paged, 31.1);
    CHECK(texts.count("PAGE 2 / " + std::to_string((12 + touch_contracts_per_page(l) - 1) / touch_contracts_per_page(l))));
    s.canvas->on_text = nullptr;
    // Sandbox (no contracts) and the game not answering say so instead of an empty list.
    Snapshot sandbox = vab;
    auto none = std::make_shared<Fleet>();
    sandbox.fleet = none;
    texts.clear();
    s.canvas->on_text = [&](const std::string& x, const Rect&) { texts.insert(x); };
    s.display->draw(sandbox, 40);
    s.canvas->on_text = nullptr;
    CHECK(texts.count("NO CONTRACTS IN THIS GAME MODE"));
    if (const char* dir = std::getenv("KSPHMI_SHOTS")) CHECK(save_png(s.surface, std::string(dir) + "/touch_editor_contracts.png"));
}

TEST(ctrl_hints_are_drawn_only_where_the_shortcuts_work) {
    // [input] hmi_shortcuts is off by default: one screen names no Ctrl key; with the shortcuts on it does. Apollo and
    // Steampunk engrave their lettering without reporting it, so the ribbon's left end is compared as pixels too.
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"}) {
        const bool lettered = std::string(skin) == "apollo" || std::string(skin) == "steampunk";
        std::map<FlightScene, std::vector<uint32_t>> without;
        for (bool on : {false, true}) {
            Screen s(1920, 1080, skin);
            s.canvas->shortcut_hints = on;
            std::set<std::string> hints;
            s.canvas->on_layout_text = [&](const std::string& t, const Rect&, const Canvas::LayoutBox*) {
                if (t.rfind("Ctrl", 0) == 0 || t.find("CTRL") != std::string::npos || t.rfind("^", 0) == 0) hints.insert(t);
            };
            const RibbonLayout r = ribbon_layout(*s.canvas);
            for (const FlightScene scene : scenes_except({FlightScene::Instruments})) {
                const std::string who = std::string(skin) + " " + flight_scene_name(scene);
                hints.clear();
                s.display->set_flight_scene(scene);
                s.display->draw(demo(600), 100);
                if (!on && !hints.empty()) check::fail(__FILE__, __LINE__, who + ": Ctrl hint " + *hints.begin());
                if (on && !lettered && hints.empty()) check::fail(__FILE__, __LINE__, who + ": no Ctrl hint");
                std::vector<uint32_t> px;
                for (int y = r.ribbon.y; y < r.ribbon.bottom(); ++y)
                    for (int x = r.ribbon.x; x < r.tabs[0].x; ++x) px.push_back(s.pixel(x, y));
                if (!on) without[scene] = px;
                else if (px == without[scene]) check::fail(__FILE__, __LINE__, who + ": the ribbon caption stays the same");
            }
        }
    }
}

TEST(mechjeb_engaged_ascent_lights_only_engage_autopilot) {
    // ascent.enabled says the autopilot runs, not which launch started it: only ENGAGE AUTOPILOT turns green.
    int engage = 0;
    for (const MjActionInfo& a : mj_actions())
        if (std::string(a.confirm) == "ascent.enabled" && a.expect == 1 && a.lit) ++engage;
    CHECK_EQ(engage, 1);
    CHECK(mj_actions()[size_t(MjAction::Engage)].lit);
    for (const char* skin : {"classic", "ksp1"}) {
        Screen s(1920, 1080, skin);
        MechJebInput input;
        input.set_page(MjPage::Ascent);
        s.display->set_flight_scene(FlightScene::MechJeb);
        s.display->set_mechjeb_input(&input);
        Snapshot off = demo(30), on = off;
        auto r = std::make_shared<MechJebReport>(*off.mechjeb);
        r->values["ascent.enabled"] = "0";
        off.mechjeb = r;
        const MechJebLayout l = mechjeb_layout(*s.canvas, MjPage::Ascent, mechjeb_path(on));
        std::map<int, std::vector<uint32_t>> before;
        for (const Snapshot* snap : {&off, &on}) {
            s.display->draw(*snap, 1);
            for (const MjItem& item : l.items) {
                if (item.ctl.kind != MjControl::Action || item.ctl.index > int(MjAction::LaunchTargetPlane)) continue;
                std::vector<uint32_t> px;
                for (int y = item.face.y; y < item.face.bottom(); ++y)
                    for (int x = item.face.x; x < item.face.right(); ++x) px.push_back(s.pixel(x, y));
                if (snap == &off) before[item.ctl.index] = px;
                else CHECK_EQ(before[item.ctl.index] != px, item.ctl.index == int(MjAction::Engage));
            }
        }
    }
}

TEST(main_screen_of_two_draws_no_action_keys_and_no_key_hints) {
    // User, 2026-12-05: the main screen of two displays has no touch and no keyboard: action keys without a state
    // (CAMERAS PREV / NEXT, CONTRACTS NEXT PAGE, MAP VIEW FOCUS / RESET VIEW / ZOOM) and every key hint chip (Ctrl+6,
    // CTRL -, Alt+n) are gone on every main scene in every skin; mode lamps (FOLLOW GAME / FREE) stay. One landscape
    // screen keeps the action keys (its Ctrl hints: ctrl_hints_are_drawn_only_where_the_shortcuts_work).
    const std::set<std::string> actions = {"PREV", "NEXT", "NEXTPAGE", "FOCUS", "RESETVIEW", "ZOOMIN", "ZOOMOUT"};
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const FlightScene scene : scenes_except({FlightScene::Cockpit, FlightScene::MechJeb})) {
            const std::string who = std::string(skin) + " " + flight_scene_name(scene);
            auto drawn = [&](Screen& s) {
                std::string all;
                std::set<std::string> texts;
                s.canvas->on_layout_text = [&](const std::string& t, const Rect&, const Canvas::LayoutBox* o) {
                    // keys by their legend ("K:"), free text as drawn (a FOCUS data row is no key)
                    std::string k = o && o->kind == Canvas::LayoutBox::Key ? "K:" + o->title : t;
                    k.erase(std::remove(k.begin(), k.end(), ' '), k.end());
                    texts.insert(k);
                };
                s.display->set_flight_scene(scene);
                s.display->draw(demo(600), 100);
                s.display->draw(demo(600), 100.1);
                s.canvas->on_layout_text = nullptr;
                return texts;
            };
            PortraitMain m(skin);
            const auto main = drawn(m.screen);
            for (const auto& t : main) {
                if (t.rfind("K:", 0) == 0 && actions.count(t.substr(2)))
                    check::fail(__FILE__, __LINE__, who + ": action key on the main screen: " + t);
                const bool hint = t.rfind("Ctrl", 0) == 0 || t.rfind("CTRL", 0) == 0 || t.rfind("Alt+", 0) == 0 ||
                                  t.find("CTRL") != std::string::npos;
                if (hint) check::fail(__FILE__, __LINE__, who + ": key hint on the main screen: " + t);
            }
            if (scene == FlightScene::Map)  // the mode lamps stay (a lamp or an indicator, as the skin draws it)
                CHECK((main.count("K:FOLLOWGAME") || main.count("FOLLOWGAME")) && (main.count("K:FREE") || main.count("FREE")));
            if (scene == FlightScene::Cameras) {
                Screen flat(1920, 1080, skin);
                CHECK(drawn(flat).count("K:PREV"));
            }
        }
}

namespace {
/// Pixels of the frame that look like the synthetic Kerbin's magenta seas.
int synthetic_planet_pixels(const Screen& s, const Rect& box) {
    int n = 0;
    for (int y = std::max(0, box.y); y < std::min(s.canvas->h, box.bottom()); ++y)
        for (int x = std::max(0, box.x); x < std::min(s.canvas->w, box.right()); ++x) {
            const uint32_t p = s.pixel(x, y);
            const int r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
            n += r > 90 && b > 90 && g + 50 < std::min(r, b);
        }
    return n;
}
}  // namespace

TEST(waiting_screens_draw_the_planet_only_from_the_games_cached_look) {
    // User, 2026-12-05: the LINK SEARCH / NOT IN FLIGHT screens drew the built-in stock Kerbin. Now the planet comes
    // only from the game's own look in the look cache (here a synthetic one), drawn with MAP VIEW's sphere renderer;
    // with an empty cache or the simulator as the source no planet is drawn and its caption goes with it. Every skin,
    // landscape and the main screen's portrait canvas. KSPHMI_SHOTS=DIR saves each frame.
    if (!png_supported()) return;
    const char* dir = std::getenv("KSPHMI_SHOTS");
    for (const char* skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"})
        for (const bool tall : {false, true})
            for (const char* kind : {"search", "noflight", "sim"})
                for (const bool cached : {false, true}) {
                    const std::string sk = skin;
                    const std::string who = sk + (tall ? " portrait " : " landscape ") + kind + (cached ? " cached" : " empty");
                    std::unique_ptr<FakeLookCache> looks;
                    if (cached) looks = std::make_unique<FakeLookCache>();
                    std::unique_ptr<PortraitMain> m;
                    std::unique_ptr<Screen> flat;
                    if (tall) m = std::make_unique<PortraitMain>(skin);
                    else flat = std::make_unique<Screen>(1920, 1080, skin);
                    Screen& s = tall ? m->screen : *flat;
                    bool caption = false;
                    s.canvas->on_text = [&](const std::string& t, const Rect&) {
                        caption = caption || t.find("ILLUSTRATION") != std::string::npos;
                    };
                    const Snapshot snap = demo_waiting(kind);
                    s.display->draw(snap, 2);
                    s.display->draw(snap, 2.1);
                    s.canvas->flush();
                    s.canvas->on_text = nullptr;
                    const bool want = cached && std::string(kind) != "sim";
                    CHECK(WaitingGlobe::shown(snap) == want);
                    const Rect whole(0, 0, s.canvas->w, s.canvas->h);
                    const int planet = synthetic_planet_pixels(s, whole);
                    if (pixel_skin(sk)) continue;  // pixel skin: its own sprite globe whatever is cached
                    if (is_retro_skin(sk)) {  // one hue: a wire globe whatever is cached, never the game's planet
                        CHECK_EQ(planet, 0);
                        continue;
                    }
                    if (sk == "classic" && caption != want)  // the other skins letter it in their cached art
                        check::fail(__FILE__, __LINE__, who + ": caption " + (caption ? "shown" : "missing"));
                    if (sk == "apollo") {
                        // green phosphor: bright green texels in the dial's middle
                        const double u = s.canvas->u, cx = s.canvas->w / 2.0, cy = (tall ? 56 : 34) * u;
                        int phosphor = 0;
                        for (int y = int(cy - 4 * u); y < int(cy + 4 * u); ++y)
                            for (int x = int(cx - 4 * u); x < int(cx + 4 * u); ++x) {
                                const uint32_t p = s.pixel(x, y);
                                const int r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
                                phosphor += g > 120 && r < 90 && b < 120;
                            }
                        if (want ? phosphor < 100 : phosphor > 0)
                            check::fail(__FILE__, __LINE__, who + ": " + std::to_string(phosphor) + " phosphor pixels");
                    } else if (want ? planet < 400 : planet > 0) {
                        check::fail(__FILE__, __LINE__, who + ": " + std::to_string(planet) + " planet pixels");
                    }
                    if (dir) save_png(s.surface, std::string(dir) + "/waiting_globe_" + sk + (tall ? "_portrait_" : "_") + kind +
                                                     (cached ? "_cached" : "_empty") + ".png");
                }
}

TEST(waiting_globe_is_map_views_sphere_with_clouds_and_a_terminator) {
    // render_globe (mapscene.cpp): transparent round the glow, the colour map lit from the upper left (the right
    // limb in the night), EVE cloud shells over it.
    GlobeLook look;
    look.body = "Kerbin";
    BodyDetail color;
    color.width = 64, color.height = 32, color.hash = "00000001";
    color.argb.assign(64 * 32, 0xff2060c0u);
    look.color = std::make_shared<const BodyDetail>(color);
    const int size = 200;
    const double radius = 80;
    auto img = render_globe(look, size, radius, Color{60, 120, 200});
    CHECK_EQ(img.size(), size_t(size * size));
    auto at = [&](const std::vector<uint32_t>& v, int x, int y) { return v[size_t(y) * size + size_t(x)]; };
    CHECK_EQ(at(img, 2, 2) >> 24, 0u);                // outside: transparent
    CHECK_EQ(at(img, 100, 100) >> 24, 255u);          // the disc: opaque
    auto lum = [](uint32_t p) { return int((p >> 16) & 255) + int((p >> 8) & 255) + int(p & 255); };
    CHECK(lum(at(img, 60, 80)) > 2 * lum(at(img, 172, 110)));  // day on the upper left, night on the right limb
    // A white cloud layer, half its texture covered: white appears on the lit disc.
    BodyDetail cloud;
    cloud.width = 64, cloud.height = 32, cloud.hash = "00000002";
    cloud.argb.resize(64 * 32);
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 64; ++x) cloud.argb[size_t(y) * 64 + size_t(x)] = x < 32 ? 0xffffffffu : 0x00ffffffu;
    look.clouds.push_back(std::make_shared<const BodyDetail>(cloud));
    auto cloudy = render_globe(look, size, radius, Color{60, 120, 200});
    int white = 0;
    for (int y = 40; y < 160; ++y)
        for (int x = 40; x < 140; ++x) {
            const uint32_t p = at(cloudy, x, y);
            white += ((p >> 16) & 255) > 150 && ((p >> 8) & 255) > 150 && (p & 255) > 150;
        }
    CHECK(white > 200);
}

// ------------------------------------------------------------------------------------------------------------------
// Visual QA of the dual portrait screens, 2026-12-06 (docs/design-reviews/visual-qa-dual-20261206.md): KSP1 / KSP2.

TEST(game_skin_waiting_panels_start_below_the_header_and_keep_its_margins) {
    // W-04, K1-01, K2-01: LINK SEARCH's frame started on the header's second row (y~172 vs ~179) and 48 px in while
    // the header starts at 12 px. Now every waiting frame starts below the second row, with the flight panels' 1.4u
    // margins, and LINK STATUS / CONNECTION end above the detail and foot lines. With and without a cached planet.
    for (const char* skin : {"ksp1", "ksp2"})
        for (const char* kind : {"search", "lost", "noflight", "sim"})
            for (const bool cached : {false, true}) {
                if (cached && !png_supported()) continue;
                std::unique_ptr<FakeLookCache> looks;
                if (cached) looks = std::make_unique<FakeLookCache>();
                PortraitMain m(skin);
                Screen& s = m.screen;
                const double u = s.canvas->u;
                const std::string who = std::string(skin) + " " + kind + (cached ? " cached" : " empty");
                std::vector<Canvas::LayoutBox> frames;
                s.canvas->on_box = [&](const Canvas::LayoutBox& b) {
                    if (b.kind == Canvas::LayoutBox::Frame && !b.title.empty()) frames.push_back(b);
                };
                const Snapshot snap = demo_waiting(kind);
                s.display->draw(snap, 2);
                s.canvas->flush();
                s.canvas->on_box = nullptr;
                const WaitingPortrait P = waiting_portrait(*s.canvas);
                int seen = 0;
                for (const auto& f : frames) {
                    if (f.title != "LINK SEARCH" && f.title != "LINK STATUS" && f.title != "CONNECTION") continue;
                    ++seen;
                    if (f.r.y < game_header_bottom(*s.canvas) + .5 * u)
                        check::fail(__FILE__, __LINE__, who + ": " + f.title + " starts on the header at y " + std::to_string(f.r.y));
                    if (std::abs(f.r.x - 1.4 * u) > 2 && std::abs(f.r.right() - (s.canvas->w - 1.4 * u)) > 2)
                        check::fail(__FILE__, __LINE__, who + ": " + f.title + " off the 1.4u margins");
                    if (f.r.bottom() > P.detail_y - 1.5 * u)
                        check::fail(__FILE__, __LINE__, who + ": " + f.title + " runs into the detail line");
                }
                CHECK_EQ(seen, 3);
            }
}

TEST(game_skin_waiting_caption_is_clear_of_the_dial_and_large_enough) {
    // W-01: with a cached planet the dial's vertical crosshair ran through "LINK SEARCH / ILLUSTRATION" (cap ~10 px
    // on the 1680x2520 panel). Portrait: the caption sits below the bezel, inside LINK SEARCH, at 2.6u or more.
    if (!png_supported()) return;
    for (const char* skin : {"ksp1", "ksp2"}) {
        FakeLookCache looks;
        PortraitMain m(skin);
        Screen& s = m.screen;
        const double u = s.canvas->u;
        Rect caption;
        s.canvas->on_layout_text = [&](const std::string& t, const Rect& r, const Canvas::LayoutBox*) {
            if (t.find("ILLUSTRATION") != std::string::npos) caption = r;
        };
        s.display->draw(demo_waiting("search"), 2);
        s.canvas->flush();
        s.canvas->on_layout_text = nullptr;
        const WaitingPortrait P = waiting_portrait(*s.canvas);
        CHECK(caption.h > 0);
        CHECK(caption.y > P.dial_y + 25.5 * u);           // below the bezel (1.2 x 24u + 1.5u), so below the crosshair
        CHECK(caption.bottom() < P.search.bottom() - .75 * u);  // inside LINK SEARCH's frame
        CHECK(caption.h >= 2.0 * u);  // a 2.6u font's line box
    }
}

TEST(game_skin_portrait_texts_on_the_waiting_screen_are_readable) {
    // K1-03, K2-44: the kRPC detail (~13 px cap), the network and build lines (~11 px) were too small on the main
    // panel. Every live text of the waiting screens now has a line box of 2.0u or more (a 2.5u font or larger).
    for (const char* skin : {"ksp1", "ksp2"})
        for (const char* kind : {"search", "lost", "noflight"}) {
            PortraitMain m(skin);
            Screen& s = m.screen;
            std::map<std::string, double> heights;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                const double h = r.h / s.canvas->u;
                if (!heights.count(t) || h < heights[t]) heights[t] = h;
            };
            s.display->draw(demo_waiting(kind), 2);
            s.canvas->on_text = nullptr;
            for (const auto& [t, h] : heights)
                if (h < 2.0) check::fail(__FILE__, __LINE__, std::string(skin) + " " + kind + ": \"" + t + "\" " + std::to_string(h) + "u");
        }
}

TEST(game_skin_header_second_row_frames_only_what_it_holds) {
    // K1-02, K2-27: outside flight the second header row's left ~70 % (slot C: KSP 1's odometer, the game clock) was
    // an empty frame. Without a clock the row's frame now holds only the status button; with one it spans the row.
    for (const char* skin : {"ksp1", "ksp2"}) {
        const Color bg = std::string(skin) == "ksp2" ? Color{10, 14, 23} : Color{41, 44, 48};
        const uint32_t bg_pixel = (uint32_t(bg.r) << 16) | (uint32_t(bg.g) << 8) | bg.b;
        for (const int which : {0, 1, 2}) {
            PortraitMain m(skin);
            Screen& s = m.screen;
            const double u = s.canvas->u;
            Snapshot snap = which == 0 ? demo_waiting("search") : demo_facility("vab");
            if (which == 2) snap.ut = 1234567;
            s.display->draw(snap, 2);
            s.canvas->flush();
            // the row's frame edge just inside its top, from the left margin to well short of the status button
            const int y = int(6.2 * u + 2), x0 = int(2 * u), x1 = int(s.canvas->w - 34 * u);
            int background = 0;
            for (int x = x0; x < x1; ++x) background += s.pixel(x, y) == bg_pixel;
            const bool framed = background < (x1 - x0) / 2;
            const std::string who = std::string(skin) + (which == 0 ? " waiting" : which == 1 ? " vab, no clock" : " vab, clock");
            if (framed != (which == 2)) check::fail(__FILE__, __LINE__, who + ": " + std::to_string(background) + " background pixels");
        }
    }
}

TEST(game_skin_editor_header_cost_and_stage_captions_on_the_main_portrait) {
    // K1-23, K2-34: the Spaceplane Hangar's header read "VAB · CONSTRUCTION". K1-24: COST without separators
    // ("23400.0" next to FUNDS 2,087,801 elsewhere). K1-24, K2-32, K2-33: stage captions, VEHICLE captions and the
    // basis line under 2.2u on the 1680x2520 panel.
    for (const char* skin : {"ksp1", "ksp2"})
        for (const char* scene : {"vab", "sph"}) {
            PortraitMain m(skin);
            Screen& s = m.screen;
            std::map<std::string, double> heights;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                const double h = r.h / s.canvas->u;
                if (!heights.count(t) || h < heights[t]) heights[t] = h;
            };
            s.display->draw(demo_facility(scene), 2);
            s.canvas->on_text = nullptr;
            const std::string who = std::string(skin) + " " + scene;
            const std::string where = std::string(scene) == "sph" ? "SPH \xC2\xB7 CONSTRUCTION" : "VAB \xC2\xB7 CONSTRUCTION";
            if (!heights.count(where)) check::fail(__FILE__, __LINE__, who + ": no \"" + where + "\" in the header");
            if (std::string(scene) != "vab") continue;  // the SPH shows the facility page
            CHECK(heights.count("23,400") == 1);
            CHECK(heights.count("23400.0") == 0);
            for (const char* t : {"STAGE", "DELTA-V", "TWR", "BURN", "MASS", "COST", "FUNDS"})
                if (!heights.count(t) || heights[t] < 1.8)
                    check::fail(__FILE__, __LINE__, who + ": " + t + " " + std::to_string(heights[t]) + "u");
        }
}

TEST(game_skin_one_resource_keeps_a_row_sized_bar) {
    // K1-14, K2-24: on EVA the single EVA PROPELLANT bar was stretched to the whole panel (~60-120 px) above its
    // label's line. A row is at most 6u, its bar centred on the label.
    for (const char* skin : {"ksp1", "ksp2"}) {
        PortraitMain m(skin);
        Screen& s = m.screen;
        std::vector<Rect> bars;
        s.display->on_gauge = [&](const std::string&, const Rect& r) { bars.push_back(r); };
        s.display->draw(demo_eva(), 2);
        s.display->on_gauge = nullptr;
        CHECK(!bars.empty());
        for (const Rect& b : bars) CHECK(b.h <= 3.0 * s.canvas->u);
    }
}

TEST(ksp2_tiles_letter_unitless_values_like_the_others) {
    // K2-05: INCLINATION and ECCENTRICITY (no unit word) were drawn smaller and lower than the tiles with a unit.
    PortraitMain m("ksp2");
    Screen& s = m.screen;
    std::map<std::string, Rect> boxes;
    s.canvas->on_text = [&](const std::string& t, const Rect& r) { boxes[t] = r; };
    const Snapshot snap = demo(2);
    s.display->draw(snap, 2);
    s.canvas->on_text = nullptr;
    const auto find = [&](const std::string& prefix) {
        for (const auto& [t, r] : boxes)
            if (t.rfind(prefix, 0) == 0) return r;
        return Rect();
    };
    const Rect inc = find(fmt::str("%.2f", snap.inclination)), alt = find(fmt::str("%.1f", snap.altitude / 1000));
    CHECK(inc.h > 0 && alt.h > 0);
    CHECK(std::abs(inc.h - alt.h) <= 2);
}

TEST(descent_impact_time_is_not_crossed_by_the_trajectory) {
    // Visual QA 2026-12-06 (CL-09, SP-11, K1-20, K2-30, SIM-06): the path coming down to the cross ran through
    // "T-2:32". The impact time now moves up or to the other side until the trajectory keeps clear of it.
    for (const char* skin : {"classic", "steampunk", "ksp1", "ksp2"})
        for (const auto& size : SIZES)
            for (const FlightScene scene : {FlightScene::Instruments, FlightScene::Orbit}) {
                Screen s(size.first, size.second, skin);
                s.display->set_flight_scene(scene);
                std::vector<Rect> tags;
                s.canvas->on_text = [&](const std::string& t, const Rect& r) {
                    if (t.rfind("T-", 0) == 0 && t.find(':') != std::string::npos) tags.push_back(r);
                };
                s.display->draw(demo_descent(3), monotonic());
                const Rect plot = scene == FlightScene::Orbit ? orbit_scene_layout(*s.canvas).view : s.display->last_orbit_rect;
                tags.erase(std::remove_if(tags.begin(), tags.end(), [&](const Rect& r) { return !plot.contains(r); }), tags.end());
                CHECK(std::string(skin) == "steampunk" || !tags.empty());  // its lettering reports spaced capitals
                for (const Rect& r : tags) {
                    int blue = 0;
                    for (int y = std::max(0, r.y); y < std::min(size.second, r.bottom()); ++y)
                        for (int x = std::max(0, r.x); x < std::min(size.first, r.right()); ++x) {
                            const uint32_t p = s.pixel(x, y);
                            const int R = int(p >> 16 & 255), G = int(p >> 8 & 255), B = int(p & 255);
                            blue += R < 130 && G > 150 && B > 200;  // the trajectory's ACCENT blue
                        }
                    if (blue > 2)
                        check::fail(__FILE__, __LINE__, std::string(skin) + ": trajectory through the impact time, " +
                                                            std::to_string(blue) + " px");
                }
            }
}

TEST(map_pin_under_the_active_vessel_rises_clear_of_it) {
    // Visual QA 2026-12-06 (AP-10, CL-07, SP-13, K1-10, K2-16): the vessel at periapsis hid the "Pe" pin. A pin the
    // vessel's icon (drawn last) would cover rises above it on a stalk; a later pin rises above a lifted one.
    for (const char* skin : {"classic", "apollo", "ksp2"})
        for (const auto& size : SIZES) {
            Screen s(size.first, size.second, skin);
            std::vector<std::pair<std::string, Rect>> texts;
            s.canvas->on_text = [&](const std::string& t, const Rect& r) { texts.push_back({t, r}); };
            MapControl control;
            s.display->set_map_control(&control);
            s.display->set_flight_scene(FlightScene::Map);
            Snapshot snap = demo(0);
            snap.map_at = 1;
            snap.contract_events.reset();
            s.display->draw(snap, 1);
            const MapFrameInfo& f = s.display->last_map();
            const double u = size.second / 100.0, half = 1.35 * u * 1.15;
            bool vessel = false;
            for (const auto& [name, p] : f.marks) {
                if (name != "vessel") continue;
                vessel = true;
                const Rect icon = Rect::f(p.x - half, p.y - half, 2 * half, 2 * half);
                for (const auto& [t, r] : texts)
                    if ((t == "Pe" || t == "Ap" || t == "AN" || t == "DN") && r.collides(icon))
                        check::fail(__FILE__, __LINE__, std::string(skin) + ": pin legend under the vessel: " + t);
            }
            CHECK(vessel);
        }
}

// ---------------------------------------------------------------------------------------------- terminal skin
namespace {
/// Pixels of `s` that are not green-dominant (g >= r and g >= b, 2 levels of tolerance): the one-hue rule (D1).
int off_hue_pixels(const Screen& s) {
    int bad = 0;
    for (int y = 0; y < s.surface->h; ++y)
        for (int x = 0; x < s.surface->w; ++x) {
            const uint32_t p = s.pixel(x, y);
            const int r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
            bad += g + 2 < r || g + 2 < b;
        }
    return bad;
}
/// A time at or after `from` at which the drawn terminal screen swaps at least one glyph.
double flicker_time(Display& d, double from) {
    for (double t = from; t < from + 30; t += .01)
        if (!d.retro_skin()->flicker_cells(t).empty()) return t;
    return -1;
}
}  // namespace

TEST(terminal_skin_is_one_hue_on_every_scene_with_rain_and_flicker) {
    CHECK(Display::known_skin("terminal") && is_retro_skin("terminal") && !is_retro_skin("ksp2"));
    CHECK(Display::auto_skin("") != "terminal" && Display::auto_skin("ksp2") != "terminal");  // auto never picks it
    auto check = [&](Screen& s, const std::string& who) {
        s.canvas->flush();
        const int bad = off_hue_pixels(s);
        if (bad) check::fail(__FILE__, __LINE__, who + ": " + std::to_string(bad) + " pixels of another hue");
        if (const char* dir = std::getenv("KSPHMI_SHOTS")) save_png(s.surface, std::string(dir) + "/terminal_hue_" + who + ".png");
    };
    const FlightScene scenes[] = {FlightScene::Instruments, FlightScene::Cockpit, FlightScene::Orbit,    FlightScene::Map,
                                  FlightScene::Vessel,      FlightScene::Docking, FlightScene::Contracts, FlightScene::Cameras,
                                  FlightScene::Glance,      FlightScene::MechJeb};
    for (int kind = 0; kind < 3; ++kind) {  // landscape, the main portrait screen, the touch portrait screen
        std::unique_ptr<Screen> flat;
        std::unique_ptr<PortraitMain> main;
        std::unique_ptr<PortraitTouch> touch;
        if (kind == 0) flat = std::make_unique<Screen>(1920, 1080, "terminal");
        if (kind == 1) main = std::make_unique<PortraitMain>("terminal");
        if (kind == 2) touch = std::make_unique<PortraitTouch>("terminal");
        Screen& s = kind == 0 ? *flat : kind == 1 ? main->screen : touch->screen;
        const std::string name = kind == 0 ? "landscape" : kind == 1 ? "main" : "touch";
        s.display->set_cameras(camera_state(3, 0xc02040u));  // a red feed: dithered to green
        for (FlightScene scene : scenes) {
            if (!(s.canvas->scene_mask & (1u << int(scene)))) continue;
            s.display->set_flight_scene(scene);
            Snapshot snap = demo(30);
            snap.periapsis = -5000, snap.vertical_speed = -200;  // a warning (PE SURFACE): red in the other skins
            s.display->draw(snap, snap.received + .2);
            check(s, name + "_" + flight_scene_name(scene));
            // stale data: the amber STALE tags and the dimmed values of the other skins
            s.display->draw(snap, snap.received + 10.7);
            check(s, name + "_" + flight_scene_name(scene) + "_stale");
        }
        // a frame with the glyph flicker active
        s.display->set_flight_scene(kind == 2 ? FlightScene::Cockpit : FlightScene::Instruments);
        Snapshot snap = demo(30);
        s.display->draw(snap, snap.received + .2);
        const double at = flicker_time(*s.display, snap.received + .2);
        CHECK(at > 0);
        s.display->draw(snap, at);
        CHECK(!s.display->retro_skin()->flicker_cells(at).empty());
        check(s, name + "_flicker");
        // the waiting screens: code rain behind the link texts
        for (const char* waiting : {"search", "lost", "noflight", "sim"}) {
            const Snapshot w = demo_waiting(waiting);
            for (double now : {2.0, 3.37}) {
                s.display->draw(w, now);
                check(s, name + "_waiting_" + waiting);
                const int cells = s.display->retro_skin()->rain_cells();
                CHECK(cells > 20 && cells <= RetroSkin::RAIN_CELL_CAP);
            }
        }
        s.display->draw(demo_facility("vab"), 2);
        check(s, name + "_vab");
        CHECK_EQ(s.display->retro_skin()->rain_cells(), 0);  // only the waiting screens rain
    }
}

TEST(terminal_controls_are_console_lettering_inside_their_touch_cells) {
    // The terminal skin's own controls (src/retro_terminal.cpp): every cockpit control reports a Key box in its
    // touch cell, the states are lettered ("[ON ]", "(*)", "[LOCKED]"), and no other skin letters them.
    for (const char* skin : {"terminal", "classic"}) {
        PortraitTouch touch(skin);
        Screen& s = touch.screen;
        s.display->set_flight_scene(FlightScene::Cockpit);
        std::vector<Canvas::LayoutBox> keys;
        std::string lettered;
        s.canvas->on_box = [&](const Canvas::LayoutBox& b) {
            if (b.kind == Canvas::LayoutBox::Key) keys.push_back(b);
        };
        s.canvas->on_layout_text = [&](const std::string& t, const Rect&, const Canvas::LayoutBox*) { lettered += t + "\n"; };
        const Snapshot snap = demo(30);
        s.display->draw(snap, snap.received + .2);
        s.canvas->flush();
        s.canvas->on_box = nullptr, s.canvas->on_layout_text = nullptr;
        const bool console = std::string(skin) == "terminal";
        for (const char* form : {"[ON ]", "(*)", "( )", "[LOCKED]", "[*]"})
            if ((lettered.find(form) != std::string::npos) != console)
                check::fail(__FILE__, __LINE__, std::string(skin) + (console ? " does not letter " : " letters ") + form);
        if (!console) continue;
        const CockpitLayout l = cockpit_layout(*s.canvas);
        int faces = 0;
        for (size_t i = 0; i < l.face.size(); ++i) {
            const Rect& f = l.face[i];
            if (f.w <= 0) continue;
            ++faces;
            bool keyed = false;
            for (const auto& k : keys) // the box is the touch cell, or (ARM, between its guard rules) a plate inside it over its centre
            keyed = keyed || (f.inflate(2, 2).contains(k.r) && k.r.contains(Rect(f.centerx(), f.centery(), 1, 1)));
            if (!keyed) check::fail(__FILE__, __LINE__, std::string("a cockpit control without its Key box: ") + ctl_legend(Ctl(i)));
            CHECK(f.w >= 90 - 1 && f.h >= 90 - 1);
        }
        CHECK(faces > 30);
    }
}

TEST(terminal_code_rain_keeps_clear_of_the_lettering_and_moves) {
    Screen s(1920, 1080, "terminal");
    const Snapshot w = demo_waiting("search");
    std::vector<std::pair<std::string, Rect>> texts;
    s.canvas->on_text = [&](const std::string& t, const Rect& r) { texts.emplace_back(t, r); };
    s.display->draw(w, 2.0);
    s.canvas->flush();
    s.canvas->on_text = nullptr;
    CHECK(!texts.empty());
    std::vector<uint32_t> first;
    for (int y = 0; y < 1080; ++y)
        for (int x = 0; x < 1920; ++x) first.push_back(s.pixel(x, y));
    s.display->draw(w, 2.5);
    s.canvas->flush();
    int moved = 0;
    for (int y = 0; y < 1080; ++y)
        for (int x = 0; x < 1920; ++x) moved += s.pixel(x, y) != first[size_t(y) * 1920 + size_t(x)];
    CHECK(moved > 2000);  // the columns fell
    // the same time gives the same picture (the rain is a function of `now` only)
    Screen again(1920, 1080, "terminal");
    again.display->draw(w, 2.0);
    again.canvas->flush();
    int differing = 0;
    for (int y = 0; y < 1080; ++y)
        for (int x = 0; x < 1920; ++x) differing += again.pixel(x, y) != first[size_t(y) * 1920 + size_t(x)];
    CHECK_EQ(differing, 0);
    CHECK_EQ(s.display->retro_skin()->builds, 1);  // the art is not rebuilt for the rain
}

TEST(terminal_glyph_flicker_touches_only_static_captions_and_keeps_every_extent) {
    for (int kind = 0; kind < 2; ++kind) {
        std::unique_ptr<Screen> flat;
        std::unique_ptr<PortraitTouch> touch;
        if (kind == 0) flat = std::make_unique<Screen>(1920, 1080, "terminal");
        else touch = std::make_unique<PortraitTouch>("terminal");
        Screen& s = kind == 0 ? *flat : touch->screen;
        Display& d = *s.display;
        d.set_flight_scene(kind == 0 ? FlightScene::Instruments : FlightScene::Cockpit);
        const Snapshot snap = demo(30);
        const double t0 = snap.received + .2;
        d.draw(snap, t0);  // builds the art
        // A second frame letters only the live pass: values, units, times, lit legends, the status lamp.
        typedef std::vector<std::pair<std::string, Rect>> Texts;
        Texts live;
        s.canvas->on_text = [&](const std::string& t, const Rect& r) { live.emplace_back(t, r); };
        d.draw(snap, t0);
        CHECK(!live.empty());
        const int builds = d.retro_skin()->builds;
        int swaps = 0, frames = 0;
        uint64_t stamp = 0;
        int held = 0;
        std::vector<FlickerCell> shown;
        for (double now = t0; now < t0 + 40; now += .005, ++frames) {
            const auto cells = d.retro_skin()->flicker_cells(now);
            const uint64_t st = d.flicker_stamp(now);
            CHECK(cells.size() <= 3);
            CHECK((st != 0) == !cells.empty() || cells.empty());  // a stamp whenever something is swapped
            if (st == stamp && st != 0) {
                // the same stamp: the same swaps (the frame loop repaints on its change only)
                CHECK_EQ(cells.size(), shown.size());
                if (++held > 31) check::fail(__FILE__, __LINE__, "a swap longer than 150 ms");
            } else {
                held = 0;
                swaps += st != 0;
            }
            stamp = st, shown = cells;
            for (const auto& cell : cells) {
                CHECK(cell.index < cell.run.size() && cell.run[cell.index] >= 'A' && cell.run[cell.index] <= 'Z');
                CHECK(cell.glyph >= 0 && cell.glyph < retro_glyphs::katakana());
                CHECK(Rect(0, 0, s.surface->w, s.surface->h).contains(cell.cell));
                for (const char ch : cell.run)
                    if (std::isdigit(static_cast<unsigned char>(ch))) check::fail(__FILE__, __LINE__, "a figure flickers: " + cell.run);
                for (const char* word : {"ABORT", "ARM", "CUT", "LOAD", "STAGE", "QUICK SAVE", "LIVE", "SAS", "RCS"})
                    if (cell.run == word) check::fail(__FILE__, __LINE__, "a key's legend flickers: " + cell.run);
                for (const auto& [t, r] : live)
                    if (r.collides(cell.cell)) check::fail(__FILE__, __LINE__, "flicker on live text '" + t + "' from " + cell.run);
            }
        }
        // sparse: a few new swaps a second, and most frames show none
        CHECK(swaps > 40 && swaps < 40 * 6);
        // A frame with a swap letters exactly what a frame without one letters, in the same places.
        const double at = flicker_time(d, t0);
        CHECK(at > 0);
        Texts with;
        s.canvas->on_text = [&](const std::string& t, const Rect& r) { with.emplace_back(t, r); };
        d.draw(snap, at);
        s.canvas->on_text = nullptr;
        CHECK_EQ(with.size(), live.size());
        for (size_t i = 0; i < with.size() && i < live.size(); ++i) {
            CHECK(with[i].first == live[i].first);
            CHECK(with[i].second.x == live[i].second.x && with[i].second.y == live[i].second.y &&
                  with[i].second.w == live[i].second.w && with[i].second.h == live[i].second.h);
        }
        CHECK_EQ(d.retro_skin()->builds, builds);  // drawn over the cached art, which is never rebuilt for it
        // the swapped cell holds the glyph: its pixels differ from the frame without it, and nothing else does
        std::vector<Rect> cells;
        for (const auto& f : d.retro_skin()->flicker_cells(at)) cells.push_back(f.cell);
        std::vector<uint32_t> swapped;
        for (int y = 0; y < s.surface->h; ++y)
            for (int x = 0; x < s.surface->w; ++x) swapped.push_back(s.pixel(x, y));
        d.set_glyph_flicker(false);
        CHECK_EQ(d.flicker_stamp(at), uint64_t(0));
        d.draw(snap, at);
        s.canvas->flush();
        CHECK(d.retro_skin()->flicker_cells(at).empty());
        int inside = 0, outside = 0;
        for (int y = 0; y < s.surface->h; ++y)
            for (int x = 0; x < s.surface->w; ++x) {
                if (s.pixel(x, y) == swapped[size_t(y) * size_t(s.surface->w) + size_t(x)]) continue;
                bool in = false;
                for (const Rect& r : cells) in = in || (x >= r.x && x < r.right() && y >= r.y && y < r.bottom());
                ++(in ? inside : outside);
            }
        CHECK(inside > 0);
        CHECK_EQ(outside, 0);
    }
}

// ------------------------------------------------------------------------------------------------ bit8 (8-BIT)
namespace {
/// Every screen kind and scene of a pixel skin (bit8, bit16), drawn once: `frame` after each frame, `text` for each text drawn.
void pixel_tour(const char* skin, const std::function<void(Screen&, const std::string&)>& frame,
                const std::function<void(const std::string&)>& text,
                const std::function<void(const std::string&, const std::string&, const Canvas::LayoutBox*)>& lettered = nullptr) {
    const FlightScene scenes[] = {FlightScene::Instruments, FlightScene::Cockpit, FlightScene::Orbit,    FlightScene::Map,
                                  FlightScene::Vessel,      FlightScene::Docking, FlightScene::Contracts, FlightScene::Cameras,
                                  FlightScene::Glance,      FlightScene::MechJeb};
    // the main portrait screen, the touch portrait screen, a landscape window, and a size that is no multiple of 4
    for (int kind = 0; kind < 6; ++kind) {
        std::unique_ptr<Screen> flat;
        std::unique_ptr<PortraitMain> main;
        std::unique_ptr<PortraitTouch> touch;
        std::unique_ptr<TouchPanelScreen> panel;
        if (kind == 0) main = std::make_unique<PortraitMain>(skin);
        if (kind == 1) touch = std::make_unique<PortraitTouch>(skin);
        if (kind == 2) flat = std::make_unique<Screen>(1920, 1080, skin);
        if (kind == 3) flat = std::make_unique<Screen>(1262, 843, skin);
        if (kind == 4) flat = std::make_unique<Screen>(2520, 1680, skin);
        if (kind == 5) flat = std::make_unique<Screen>(1280, 800, skin);
        Screen& s = kind == 0 ? main->screen : kind == 1 ? touch->screen : *flat;
        const std::string name = kind == 0 ? "main" : kind == 1 ? "touch" : kind == 2 ? "landscape" : kind == 3 ? "odd" : kind == 4 ? "wide" : "small";
        s.canvas->on_text = [&](const std::string& t, const Rect&) { text(t); };
        if (lettered)
            s.canvas->on_layout_text = [&](const std::string& t, const Rect&, const Canvas::LayoutBox* owner) {
                lettered(name, t, owner);
            };
        s.display->set_cameras(camera_state(3, 0xc02040u));
        for (FlightScene scene : scenes) {
            if (!(s.canvas->scene_mask & (1u << int(scene)))) continue;
            if (kind == 3 && scene != FlightScene::Instruments) continue;
            s.display->set_flight_scene(scene);
            Snapshot snap = demo(30);
            snap.periapsis = -5000, snap.vertical_speed = -200;  // a warning (PE SURFACE)
            s.display->draw(snap, snap.received + .2);
            frame(s, name + "_" + flight_scene_name(scene));
            s.display->draw(snap, snap.received + 10.7);  // stale data
            frame(s, name + "_" + flight_scene_name(scene) + "_stale");
        }
        if (kind == 1) {  // outside flight the touch screen is its own panel, without the strip
            panel = std::make_unique<TouchPanelScreen>(skin);
            panel->screen.canvas->on_text = [&](const std::string& t, const Rect&) { text(t); };
            if (lettered)
                panel->screen.canvas->on_layout_text = [&](const std::string& t, const Rect&, const Canvas::LayoutBox* owner) {
                    lettered(name, t, owner);
                };
        }
        Screen& out = panel ? panel->screen : s;
        for (const char* waiting : {"search", "lost", "noflight", "sim"}) {
            out.display->draw(demo_waiting(waiting), 2.3);
            frame(out, name + "_waiting_" + waiting);
        }
        for (const char* facility : {"vab", "space_center", "tracking_station"}) {
            out.display->draw(demo_facility(facility), 2);
            frame(out, name + "_" + facility);
        }
        s.canvas->on_text = nullptr, s.canvas->on_layout_text = nullptr;
        if (panel) panel->screen.canvas->on_text = nullptr, panel->screen.canvas->on_layout_text = nullptr;
    }
}
void bit8_tour(const std::function<void(Screen&, const std::string&)>& frame, const std::function<void(const std::string&)>& text,
               const std::function<void(const std::string&, const std::string&, const Canvas::LayoutBox*)>& lettered = nullptr) {
    pixel_tour("bit8", frame, text, lettered);
}
}  // namespace

TEST(bit8_frames_use_only_the_palette_on_whole_pixel_blocks) {
    CHECK(Display::known_skin("bit8") && is_retro_skin("bit8") && retro_variant("bit8") == RetroVariant::Bit8);
    CHECK(Display::auto_skin("") != "bit8" && Display::auto_skin("ksp2") != "bit8");  // auto never picks it
    CHECK_EQ(pixel_scale_of("bit8"), 4);
    // the pixel size per screen: 4 where the logical canvas is big enough, else 3 or 2 (retro_pixel.hpp)
    CHECK_EQ(pixel_scale_of("bit8", 1680, 2520), 4);
    CHECK_EQ(pixel_scale_of("bit8", 1080, 1920), 4);
    CHECK_EQ(pixel_scale_of("bit8", 2520, 1680), 4);
    CHECK_EQ(pixel_scale_of("bit8", 1920, 1080), 3);
    CHECK_EQ(pixel_scale_of("bit8", 1600, 1200), 3);
    CHECK_EQ(pixel_scale_of("bit8", 1280, 800), 2);
    CHECK_EQ(pixel_scale_of("bit8", 640, 360), 2);
    CHECK_EQ(pixel_scale_of("ksp1", 1920, 1080), 1);
    CHECK_EQ(pixel_scale_of("terminal"), 1);
    CHECK_EQ(pixel_scale_of("ksp1"), 1);
    const PixelStyle& st = pixel_style(RetroVariant::Bit8);
    CHECK_EQ(st.colors, 15);
    std::set<uint32_t> palette;
    for (int i = 0; i < st.colors; ++i)
        palette.insert(uint32_t(st.palette[i].r) << 16 | uint32_t(st.palette[i].g) << 8 | st.palette[i].b);
    CHECK_EQ(palette.size(), size_t(15));
    int frames = 0;
    bit8_tour(
        [&](Screen& s, const std::string& who) {
            s.canvas->flush();
            ++frames;
            const int k = s.canvas->pixels(), W = s.surface->w, H = s.surface->h;
            CHECK_EQ(k, pixel_scale_of("bit8", W, H));  // 4, or less on a screen too small for the layouts
            CHECK(s.canvas->w == W / k && s.canvas->h == H / k);  // the logical canvas (a remainder is left black)
            long stray = 0, split = 0;
            uint32_t first = 0;
            std::set<uint32_t> used;
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    const uint32_t p = s.real_pixel(x, y);
                    used.insert(p);
                    if (!palette.count(p)) {
                        if (!stray++) first = p;
                    }
                    // every real pixel equals the top-left pixel of its k x k block; the remainder past the last
                    // whole block is black
                    if (x >= s.canvas->w * k || y >= s.canvas->h * k) split += p != 0;
                    else split += p != s.real_pixel(x / k * k, y / k * k);
                }
            if (stray)
                check::fail(__FILE__, __LINE__, who + ": " + std::to_string(stray) + " pixels off the palette, first #" +
                                                    fmt::str("%06X", first));
            if (split) check::fail(__FILE__, __LINE__, who + ": " + std::to_string(split) + " pixels differ inside a pixel block");
            if (used.size() < 3) check::fail(__FILE__, __LINE__, who + ": nearly empty frame");
            if (const char* dir = std::getenv("KSPHMI_SHOTS")) save_png(s.surface, std::string(dir) + "/bit8_" + who + ".png");
        },
        [](const std::string&) {});
    CHECK(frames > 40);
}

TEST(bit8_faces_cover_every_character_the_scenes_draw) {
    // Both faces: a legend that does not fit at 5x7 is drawn in the tiny face. A character without a glyph would be
    // a box on screen: listed here by code point.
    std::set<uint32_t> missing;
    long seen = 0;
    bit8_tour([](Screen&, const std::string&) {}, [&](const std::string& t) {
        for (const uint32_t cp : utf8_decode(t)) {
            ++seen;
            if (!pixfont::has(pixfont::Face::Normal, cp) || !pixfont::has(pixfont::Face::Tiny, cp)) missing.insert(cp);
        }
    });
    CHECK(seen > 5000);
    std::string list;
    for (const uint32_t cp : missing) list += fmt::str(" U+%04X", cp);
    if (!missing.empty()) check::fail(__FILE__, __LINE__, "characters drawn without a glyph:" + list);
    // lower case folds to capitals; an unknown character has no glyph of its own (the placeholder box is drawn)
    CHECK(pixfont::has(pixfont::Face::Normal, 'a') && pixfont::has(pixfont::Face::Tiny, 'z'));
    CHECK(!pixfont::has(pixfont::Face::Normal, 0x4E2D) && pixfont::row(pixfont::Face::Normal, 0x4E2D, 0) != 0);
}

TEST(bit8_key_legends_are_never_cut_with_dots) {
    // Owner, 2026-12-06: a lamp or key legend that does not fit takes the tiny face, two rows or its short form (a
    // whole word or a standard abbreviation, pixel::short_legend), never a cut word ending in "..". Every key
    // legend of every scene on the two portrait screens (and the landscape windows of the tour).
    CHECK_EQ(pixel::short_legend("STOWED"), std::string("STOW"));
    CHECK_EQ(pixel::short_legend("Antenna"), std::string("ANT"));
    CHECK_EQ(pixel::short_legend("CARGO BAY"), std::string("BAY"));
    CHECK_EQ(pixel::short_legend("GEAR"), std::string("GEAR"));  // no entry: as written
    std::set<std::string> cut;
    long keys = 0;
    bit8_tour([](Screen&, const std::string&) {}, [](const std::string&) {},
              [&](const std::string& screen, const std::string& t, const Canvas::LayoutBox* owner) {
                  if (!owner || owner->kind != Canvas::LayoutBox::Key) return;
                  ++keys;
                  if (t.size() >= 2 && t.compare(t.size() - 2, 2, "..") == 0) cut.insert(screen + ": " + t);
              });
    CHECK(keys > 500);
    for (const std::string& c : cut) check::fail(__FILE__, __LINE__, "key legend cut with dots: " + c);
}

TEST(bit8_navball_only_frames_and_the_fallback_keep_working) {
    // Display::animate() (the NavBall-only path) on the logical canvas: the frame stays in the palette blocks, and
    // leaving the skin returns the canvas to the real screen.
    Screen s(1680, 2520, "bit8");
    set_main_portrait(*s.canvas);
    CHECK(s.display->set_layer_cache(true));
    s.display->set_flight_scene(FlightScene::Instruments);
    const Snapshot snap = demo(30);
    s.display->draw(snap, snap.received + .1);
    CHECK_EQ(s.canvas->pixels(), 4);
    CHECK(s.canvas->w == 420 && s.canvas->h == 630 && s.canvas->real_w() == 1680);
    CHECK(s.display->animate());
    s.canvas->flush();
    long split = 0;
    for (int y = 0; y < s.surface->h; ++y)
        for (int x = 0; x < s.surface->w; ++x) split += s.real_pixel(x, y) != s.real_pixel(x / 4 * 4, y / 4 * 4);
    CHECK_EQ(split, 0L);
    s.display->choose_skin("ksp1");
    s.display->draw(snap, snap.received + .2);
    CHECK_EQ(s.canvas->pixels(), 1);
    CHECK(s.canvas->w == 1680 && s.canvas->h == 2520);
    s.display->choose_skin("bit8");
    s.display->draw(snap, snap.received + .3);
    CHECK_EQ(s.canvas->pixels(), 4);
}

// ------------------------------------------------------------------------------------------------ bit16 (16-BIT)
TEST(bit16_frames_use_only_the_palette_on_whole_pixel_blocks) {
    CHECK(Display::known_skin("bit16") && is_retro_skin("bit16") && retro_variant("bit16") == RetroVariant::Bit16);
    CHECK(Display::auto_skin("") != "bit16" && Display::auto_skin("ksp2") != "bit16");  // auto never picks it
    // the pixel size per screen: 3 on the Pi's screens, never coarser than bit8 anywhere
    CHECK_EQ(pixel_scale_of("bit16"), 3);
    CHECK_EQ(pixel_scale_of("bit16", 1680, 2520), 3);
    CHECK_EQ(pixel_scale_of("bit16", 1080, 1920), 3);
    CHECK_EQ(pixel_scale_of("bit16", 2520, 1680), 3);
    CHECK_EQ(pixel_scale_of("bit16", 1920, 1080), 3);
    CHECK_EQ(pixel_scale_of("bit16", 1280, 800), 2);
    for (const auto& size : {std::pair<int, int>{1680, 2520}, {1080, 1920}, {2520, 1680}, {1920, 1080}, {1600, 1200}, {1280, 800},
                             {1262, 843}, {640, 360}})
        CHECK(pixel_scale_of("bit16", size.first, size.second) <= pixel_scale_of("bit8", size.first, size.second));
    // one palette table: every colour of the role style and of every ramp is in it, without duplicates
    std::set<uint32_t> palette;
    auto rgb = [](Color c) { return uint32_t(c.r) << 16 | uint32_t(c.g) << 8 | c.b; };
    for (int i = 0; i < bit16::palette_size(); ++i) palette.insert(rgb(bit16::palette()[i]));
    CHECK_EQ(palette.size(), size_t(bit16::palette_size()));
    CHECK(palette.size() >= 56 && palette.size() <= 64);
    const PixelStyle& st = pixel_style(RetroVariant::Bit16);
    CHECK_EQ(st.colors, bit16::palette_size());
    for (Color c : {st.black, st.ink, st.dim, st.key, st.good, st.caution, st.warning, st.accent, st.planned}) CHECK(palette.count(rgb(c)));
    int frames = 0;
    pixel_tour(
        "bit16",
        [&](Screen& s, const std::string& who) {
            s.canvas->flush();
            ++frames;
            const int k = s.canvas->pixels(), W = s.surface->w, H = s.surface->h;
            CHECK_EQ(k, pixel_scale_of("bit16", W, H));
            CHECK(s.canvas->w == W / k && s.canvas->h == H / k);
            long stray = 0, split = 0;
            uint32_t first = 0;
            std::set<uint32_t> used;
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    const uint32_t p = s.real_pixel(x, y);
                    used.insert(p);
                    if (x >= s.canvas->w * k || y >= s.canvas->h * k) {  // the remainder past the last whole block is black
                        split += p != 0;
                        continue;
                    }
                    if (!palette.count(p) && !stray++) first = p;
                    split += p != s.real_pixel(x / k * k, y / k * k);
                }
            if (stray)
                check::fail(__FILE__, __LINE__, who + ": " + std::to_string(stray) + " pixels off the palette, first #" +
                                                    fmt::str("%06X", first));
            if (split) check::fail(__FILE__, __LINE__, who + ": " + std::to_string(split) + " pixels differ inside a pixel block");
            if (used.size() < 3) check::fail(__FILE__, __LINE__, who + ": nearly empty frame");
            if (const char* dir = std::getenv("KSPHMI_SHOTS")) save_png(s.surface, std::string(dir) + "/bit16_" + who + ".png");
        },
        [](const std::string&) {});
    CHECK(frames > 40);
}

TEST(bit16_dither_mixes_only_neighbouring_steps_of_one_ramp) {
    // bit16::shade: at any t the pixels of a 4x4 tile take at most two colours, and they are neighbouring steps of
    // the ramp; the ends are the pure first and last step; the mean step never goes back as t grows.
    using bit16::RampId;
    for (RampId id : {RampId::Window, RampId::Key, RampId::Sky, RampId::Ground, RampId::Sea, RampId::Land, RampId::Good,
                      RampId::Caution, RampId::Warning, RampId::Accent, RampId::Metal, RampId::Violet}) {
        const bit16::Ramp& r = bit16::ramp(id);
        CHECK(r.n >= 3 && r.n <= 6);
        auto step_of = [&](Color c) {
            for (int i = 0; i < r.n; ++i)
                if (r.step[i] == c) return i;
            return -1;
        };
        double before = -1;
        for (int q = 0; q <= 200; ++q) {
            const double t = q / 200.0;
            int lo = 99, hi = -1, sum = 0;
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x) {
                    const int i = step_of(bit16::shade(r, t, x, y));
                    CHECK(i >= 0);
                    lo = std::min(lo, i), hi = std::max(hi, i), sum += i;
                }
            CHECK(hi - lo <= 1);
            CHECK(sum / 16.0 >= before - 1e-9);
            before = sum / 16.0;
            if (q == 0) CHECK(lo == 0 && hi == 0);
            if (q == 200) CHECK(lo == r.n - 1 && hi == r.n - 1);
        }
    }
}

TEST(bit16_faces_cover_every_character_the_scenes_draw) {
    // Three faces: the tall face with lower case, 5x7 and the tiny face a legend shrinks to. A character without a
    // glyph would be a box on screen: listed here by code point.
    std::set<uint32_t> missing;
    long seen = 0, lower = 0;
    pixel_tour("bit16", [](Screen&, const std::string&) {}, [&](const std::string& t) {
        for (const uint32_t cp : utf8_decode(t)) {
            ++seen;
            lower += cp >= 'a' && cp <= 'z';
            if (!pixfont::has(pixfont::Face::Tall, cp) || !pixfont::has(pixfont::Face::Normal, cp) || !pixfont::has(pixfont::Face::Tiny, cp))
                missing.insert(cp);
        }
    });
    CHECK(seen > 5000 && lower > 100);
    std::string list;
    for (const uint32_t cp : missing) list += fmt::str(" U+%04X", cp);
    if (!missing.empty()) check::fail(__FILE__, __LINE__, "characters drawn without a glyph:" + list);
    // the tall face has its own lower case (a and A differ), within 6 columns and 10 rows of a 7 px cell
    const pixfont::Metrics m = pixfont::metrics(pixfont::Face::Tall);
    CHECK(m.w == 6 && m.h == 10 && m.advance == 7);
    bool differs = false, descends = false;
    for (int y = 0; y < m.h; ++y) {
        differs |= pixfont::row(pixfont::Face::Tall, 'a', y) != pixfont::row(pixfont::Face::Tall, 'A', y);
        if (y >= 8) descends |= pixfont::row(pixfont::Face::Tall, 'g', y) != 0;
        for (uint32_t cp = 0x20; cp < 0x7f; ++cp) CHECK(pixfont::row(pixfont::Face::Tall, cp, y) < 64);
    }
    CHECK(differs && descends);
    for (uint32_t cp = 'A'; cp <= 'Z'; ++cp) CHECK(pixfont::row(pixfont::Face::Tall, cp, 8) == 0 && pixfont::row(pixfont::Face::Tall, cp, 9) == 0);
    CHECK(!pixfont::has(pixfont::Face::Tall, 0x4E2D) && pixfont::row(pixfont::Face::Tall, 0x4E2D, 0) != 0);
}

TEST(bit16_key_legends_are_never_cut_with_dots) {
    std::set<std::string> cut;
    long keys = 0;
    pixel_tour("bit16", [](Screen&, const std::string&) {}, [](const std::string&) {},
               [&](const std::string& screen, const std::string& t, const Canvas::LayoutBox* owner) {
                   if (!owner || owner->kind != Canvas::LayoutBox::Key) return;
                   ++keys;
                   if (t.size() >= 2 && t.compare(t.size() - 2, 2, "..") == 0) cut.insert(screen + ": " + t);
               });
    CHECK(keys > 500);
    for (const std::string& c : cut) check::fail(__FILE__, __LINE__, "key legend cut with dots: " + c);
}

TEST(bit16_navball_only_frames_and_the_fallback_keep_working) {
    Screen s(1680, 2520, "bit16");
    set_main_portrait(*s.canvas);
    CHECK(s.display->set_layer_cache(true));
    s.display->set_flight_scene(FlightScene::Instruments);
    const Snapshot snap = demo(30);
    s.display->draw(snap, snap.received + .1);
    CHECK_EQ(s.canvas->pixels(), 3);
    CHECK(s.canvas->w == 560 && s.canvas->h == 840 && s.canvas->real_w() == 1680);
    CHECK(s.display->animate());
    s.canvas->flush();
    long split = 0;
    for (int y = 0; y < s.surface->h; ++y)
        for (int x = 0; x < s.surface->w; ++x) split += s.real_pixel(x, y) != s.real_pixel(x / 3 * 3, y / 3 * 3);
    CHECK_EQ(split, 0L);
    s.display->choose_skin("bit8");
    s.display->draw(snap, snap.received + .2);
    CHECK_EQ(s.canvas->pixels(), 4);
    s.display->choose_skin("ksp1");
    s.display->draw(snap, snap.received + .2);
    CHECK_EQ(s.canvas->pixels(), 1);
    CHECK(s.canvas->w == 1680 && s.canvas->h == 2520);
    s.display->choose_skin("bit16");
    s.display->draw(snap, snap.received + .3);
    CHECK_EQ(s.canvas->pixels(), 3);
    // the NavBall is a lit sphere computed per logical pixel: every pixel inside the disc is set, none outside
    const int R = 40;
    std::vector<uint32_t> px(size_t(2 * R + 1) * size_t(2 * R + 1), 0);
    bit16::navball_pixels(R, Basis{}, px.data());
    long inside = 0, outside = 0;
    for (int y = -R; y <= R; ++y)
        for (int x = -R; x <= R; ++x) {
            const bool set = px[size_t(y + R) * size_t(2 * R + 1) + size_t(x + R)] != 0;
            if (x * x + y * y <= (R - 1) * (R - 1)) inside += !set;
            if (x * x + y * y > (R + 1) * (R + 1)) outside += set;
        }
    CHECK_EQ(inside, 0L);
    CHECK_EQ(outside, 0L);
}
