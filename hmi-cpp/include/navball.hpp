// Stock-inspired NavBall (port of navball.py): a quaternion-rotated sphere drawn as triangles.
//
// Static work is cached: the volume lighting is one alpha texture per size, the degree / bearing labels are
// pre-rendered once into a sprite atlas and drawn as foreshortened, rotated quads (continuous foreshortening and
// limb fading, never screen-space collision tests). Per frame only vertices are computed.
#pragma once

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "canvas.hpp"
#include "gameicons.hpp"
#include "model.hpp"

namespace ksphmi {

class Navball {
public:
    static constexpr double MARKER_SIZE = 2.2;  // screen-height units; twice the original marker radius

    Navball();
    ~Navball();
    Navball(const Navball&) = delete;
    Navball& operator=(const Navball&) = delete;

    void draw(Canvas& c, const Rect& rect, const std::optional<Navigation>& nav);
    /// Only what depends on the smoothed attitude, for the last draw()'s rect, data and chrome: the globe with its
    /// lighting, and everything drawn over it (rim, markers, boresight, and the chrome after the globe). The caller
    /// restores the pixels under the globe square first and clips to it (Display::animate). False without data.
    bool redraw(Canvas& c);
    /// The square the attitude layer can change (globe, lighting, markers), in pixels, not clipped to the screen.
    static Rect globe_square(const Canvas& c, const Rect& rect, bool classic = false, bool flight_deck = false);
    /// Called by draw() with globe_square() just before the globe is drawn: everything already drawn there is
    /// the background redraw() must start from (Display captures it from its cached layer).
    std::function<void(const Rect&)> before_globe;
    /// Tests and --bench-anim: draw this attitude instead of the smoothed one (animating() stays true).
    std::optional<Quat> hold;
    /// Where the globe goes in a NavBall rect (centre and radius in pixels).
    struct Globe {
        double cx, cy, r;
    };
    /// `classic`: the classic skin's own NavBall (chrome on): the speed box above the globe and the HDG caption below
    /// it must fit, the caption 1.4u above the SAS MODE row; a short panel moves the globe and then shrinks it.
    /// flight_deck selects the larger central sphere of the approved Apollo layout.
    static Globe globe_geometry(const Canvas& c, const Rect& rect, bool classic = false, bool flight_deck = false);
    /// The classic NavBall's SAS mode gadget `i` (sas_modes() order) in panel `rect` (chrome on).
    static Rect sas_gadget(const Canvas& c, const Rect& rect, int i);
    /// SAS modes in display order: kRPC name and the button caption.
    static const std::vector<std::pair<const char*, const char*>>& sas_modes();
    /// The classic panel, caption, readouts, bezel ring, THR/G arcs and SAS buttons around the globe. The apollo
    /// skin turns them off and draws its own (segment readouts, lamps, metal bezel); the globe, its markings, the
    /// markers and the boresight are always drawn here.
    bool chrome = true;
    bool flight_deck = false;
    /// The game's own NavBall markers and level indicator (KSP1 Stock skin with plugin 0.19.23.0's game art): drawn
    /// in place of symbol() and the drawn boresight when set and the icon exists. Display sets it before each draw.
    const GameIcons* icons = nullptr;
    /// The retro skins' globe (retroskin.hpp): no filled cells, lighting or label sprites. The net is drawn as
    /// polylines from the same attitude: the horizon brightest, the usual ladder ticks and meridians, a parallel every
    /// 30 degrees above the horizon and every 10 degrees below it with extra half meridians there, so the ground side
    /// is told by its denser net; pitch numbers and bearings are plain upright text at their projected places.
    struct Wire {
        Color bg, net, strong, horizon, label, bearing, marker, hot;
        /// The pixel skins (retro_pixel.hpp): when set, the globe is this drawing (a two-tone pixel disc computed from
        /// the attitude) instead of the net and its numbers.
        std::function<void(Canvas&, double cx, double cy, double radius, const Basis& axes)> disc = nullptr;
        /// When set, markers ("prograde" ... "maneuver") and the fixed boresight ("level") are this drawing (sprites).
        std::function<void(Canvas&, const std::string& kind, Color ink, float x, float y)> symbol = nullptr;
    };
    std::optional<Wire> wire;
    /// Stale telemetry: the drawn attitude stays where it is (no smoothing towards an old sample) and the
    /// boresight and every marker (prograde, normal, radial, target, maneuver) are drawn in this dim colour.
    std::optional<Color> stale;

    /// Marker glyphs (prograde, retrograde, normal, anti_normal, radial, anti_radial, target, anti_target, maneuver).
    static void symbol(Canvas& c, const std::string& kind, Color color, float x, float y, float size);

private:
    struct Cell {
        Vec3 v[4];
        Color color;
    };
    struct Line {
        std::vector<Vec3> points;
        int width;
    };
    struct Label {
        std::string text;
        double pitch, heading;
        bool is_heading;
    };
    struct Sprite {
        SDL_Rect src;
    };

public:
    /// Time constant of the attitude smoothing (s): about one kRPC sample period at 10 Hz.
    static constexpr double SMOOTHING_S = 0.09;
    /// Larger jumps than this (degrees) are shown at once: a vessel switch or a scene change, not a rotation.
    static constexpr double SNAP_DEG = 45;
    /// One smoothing step: the attitude to draw `dt` seconds after `shown`, heading for `target`.
    static Quat smooth(const Quat& shown, const Quat& target, double dt);
    /// True while the drawn attitude is still turning towards the last sample: the main loop keeps redrawing
    /// at the display frame rate until it settles, instead of only when a new 10 Hz sample arrives.
    bool animating() const { return animating_; }

private:
    /// One smoothing step towards `target` (or `hold`), at the wall clock.
    void advance(const Quat& target);
    /// The globe and everything drawn after it (see redraw).
    void attitude_layer(Canvas& c, const Rect& rect, const Navigation& n);
    std::optional<Navigation> last_nav_;
    Rect last_rect_;
    bool last_chrome_ = true;
    std::string last_font_;

    void build_labels(Canvas& c);
    void build_lighting(Canvas& c, int size, double radius);

    /// Attitude actually drawn: it follows the sampled one with a short exponential lag, so the globe turns
    /// smoothly at the display frame rate although kRPC samples it only rate_hz times per second.
    Quat shown_{0, 0, 0, 1};
    double shown_at_ = -1;  ///< monotonic seconds of the last smoothing step, < 0 = none yet
    bool animating_ = false;

    std::vector<Cell> cells_;
    std::vector<Line> lines_;
    std::vector<Line> wire_lines_;  ///< the wire globe's extra parallels and ground meridians (built on first use)
    std::vector<Label> labels_;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* label_atlas_ = nullptr;
    int label_px_ = 0, atlas_w_ = 0, atlas_h_ = 0;
    std::string label_font_;
    std::map<std::string, Sprite> sprites_;  // text + style + background
    SDL_Texture* lighting_ = nullptr;
    int lighting_size_ = 0;
    double lighting_radius_ = 0;
};

}  // namespace ksphmi
