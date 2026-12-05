// The VESSEL wireframe, drawn the way the KSP mod Vessel Viewer draws a vessel (github.com/linuxgurugamer/VesselViewer,
// MIT, Copyright (c) 2014 PeteTimesSix; its colour rules, spin, iso tilt, engine cones and centre-of-mass marker are
// ported in src/vesselwire.cpp). Data: KSPSerialIO.Hmi.dll's KSPHMIFlight.VesselWire / VesselWireState (text format
// v1, docs/hmi.rst "VESSEL wireframe"). No SDL here: parsing, colours, projection and the 1 px line rasterizer are
// unit tested in ksphmi_core; Display uploads the raster as a texture.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "vec.hpp"

namespace ksphmi {

/// What the VESSEL drawing shows (user, 2026-12-04): REAL, always the 3D model with its own textures and colours, lit,
/// no tint (the wireframe with a note when there is no model); WIRE, always the wireframe in neutral lines (Vessel
/// Viewer's "White"); and Vessel Viewer's Resources, Heat and State colours (the data modes), solid 3D or wireframe
/// per the 3D switch (Ctrl+7, numpad Enter, the VESSEL scene's 3D button). REAL and WIRE have no legend and ignore the
/// switch. Ctrl+0 / numpad 0 step through them, the buttons pick one, Ctrl+"." / numpad "." jump to REAL and back.
/// REAL is the first and the default. Vessel Viewer's Stage colours were dropped (user, 2026-12-04); the wire format
/// still carries each part's stage.
enum class VesselMode { Real, Wire, Fuel, Heat, State };
constexpr int VESSEL_MODES = 5;
const char* vessel_mode_name(VesselMode m);  ///< "REAL", "WIRE", "FUEL", "HEAT", "STATE"
/// The mode named `name` in any case ("real", "FUEL", ...); nullopt for anything else, the old "stage" included.
std::optional<VesselMode> parse_vessel_mode(std::string_view name);
/// REAL and WIRE: the vessel's look without data colours (neutral wire lines, no tint, no legend, no 3D switch).
inline bool vessel_mode_plain(VesselMode m) { return m == VesselMode::Real || m == VesselMode::Wire; }
VesselMode step_vessel_mode(VesselMode m, int steps);

/// Vessel Viewer's "Medium" spin (degrees per second about the vessel's long axis) and its isometric tilt.
constexpr double VESSEL_SPIN_DEG_PER_S = 12.0;
constexpr double VESSEL_TILT_DEG = -15.0;
/// Period of the engine cones' pulse (Vessel Viewer: 40 frames).
constexpr double VESSEL_PULSE_SECONDS = 1.3;
/// The raster is redrawn at most this often (the Pi renders in software).
constexpr double VESSEL_WIRE_HZ = 15.0;
/// The 3D model is projected and rendered into its cached texture at most this often; the frames between show the
/// texture (docs/hmi.rst "VESSEL 3D model", performance).
constexpr double VESSEL_MODEL_HZ = 15.0;

struct Rgb {
    uint8_t r = 0, g = 0, b = 0;
    bool operator==(const Rgb& o) const { return r == o.r && g == o.g && b == o.b; }
};

using Vec3f = std::array<float, 3>;

/// An engine's thrust transform in the root part's frame (metres; exhaust direction) and its live state.
struct WireEngine {
    Vec3f pos{}, dir{};
    char kind = 'O';  ///< L liquid+oxidizer, S solid, A air-breathing, X xenon, M monoprop, O other
    int thrust = 0;   ///< permille of maximum thrust
    int offset = 0;   ///< Vessel Viewer's cone offset, sqrt(part mass), in cm
};

struct WirePart {
    int stage = 0;  ///< KSP's inverse stage (parsed for format stability; no mode colours by it since the STAGE mode went)
    bool root = false;
    uint32_t first_edge = 0, edges = 0;  ///< range in VesselWire::edges
    int fuel = -1;    ///< Vessel Viewer's resources fraction in permille, -1 = grey (none, or all empty)
    int heat = 0;     ///< temperature over its maximum, permille (cubed for the colour)
    char state = 'i'; ///< PartState: i idle, a active, d deactivated, x dead, o other
};

struct VesselWire {
    uint32_t revision = 0;
    int stages = 1;                                ///< the format's stage count (unused by the drawing)
    std::vector<Vec3f> points;                     ///< metres, root part's frame (x right, y along the stack, z)
    std::vector<std::array<uint32_t, 2>> edges;   ///< indices into points
    std::vector<WirePart> parts;
    std::vector<WireEngine> engines;
    Vec3f com{};
    bool com_known = false;
    // The spin's rotation-invariant fit (set by parse_vessel_wire): the axis through (cx, cz), parallel to y, the
    // largest distance from it and half the height around cy.
    float cx = 0, cy = 0, cz = 0, radius = 0, half_height = 0;
};

/// Format v1 geometry: "v=1 rev=N parts=K stages=S", then per part "p=stage,root", "x=x:y:z,..." (cm), "e=a:b,..."
/// and any "g=x:y:z:dx:dy:dz:K" engine lines; other line kinds are ignored. nullopt when it does not parse, an index
/// is out of range or the part count disagrees.
std::optional<VesselWire> parse_vessel_wire(std::string_view text);

/// Format v1 state: "v=1 rev=N parts=K engines=E", "s=fuel:heat:state,...", "g=thrust:offset,...", "c=x:y:z".
/// Applies it and returns true only for the same revision, part and engine counts.
bool apply_vessel_wire_state(VesselWire& wire, std::string_view text);

/// The format's contract fixture (tests/data/vessel_wire_v1.txt and vessel_wire_state_v1.txt, a synthetic rocket),
/// embedded.
std::string_view demo_vessel_wire_text();
std::string_view demo_vessel_wire_state_text();
std::shared_ptr<const VesselWire> embedded_vessel_wire();
/// The --demo vessel: the stock Kerbal X at launch (tests/data/vessel_wire_kerbal_x_v1.txt and its state, made by
/// tools/craft_wire.py and the plugin's formatter), read once from the app directory; the embedded fixture when
/// those files are missing or do not parse. Parsed once and shared.
std::shared_ptr<const VesselWire> demo_vessel_wire();

// Vessel Viewer's colour rules (getPartColor, genFractColor, renderEngineThrusts).
Rgb vv_fraction_color(double fraction);  ///< dark blue (empty) -> pale yellow (full), lightness rising (S-024)
Rgb vv_fuel_color(int permille);         ///< -1: grey 0.2
Rgb vv_heat_color(int permille);
Rgb vv_state_color(bool root, char state);
Rgb vv_engine_color(char kind);
/// A part's colour in `mode`; REAL and WIRE give the wireframe's neutral line grey (vv_real_color()).
Rgb vv_part_color(const WirePart& part, VesselMode mode);
Rgb vv_real_color();

/// Orthographic view of a turning vessel: spin about the long (y) axis, then the fixed tilt. The scale fits the
/// bounding cylinder about the spin axis (engine cones at full thrust included), so the size never pumps.
struct WireProjection {
    double scale = 1, ox = 0, oy = 0;  ///< pixels per metre, screen position of the axis centre
    double cs = 1, sn = 0, ct = 1, st = 0, cx = 0, cy = 0, cz = 0;
    Point2 operator()(double x, double y, double z) const {
        const double dx = x - cx, dy = y - cy, dz = z - cz;
        const double x1 = dx * cs + dz * sn, z1 = -dx * sn + dz * cs;
        return {ox + scale * x1, oy - scale * (dy * ct - z1 * st)};
    }
};
WireProjection fit_vessel_wire(const VesselWire& wire, double x, double y, double w, double h, double spin_deg);

/// A CPU pixel buffer (ARGB8888, opaque) with clipped one-pixel lines: thousands of edges cost far less than
/// SDL's per-line calls on the Pi's software renderer.
class WireRaster {
public:
    void resize(int w, int h);
    void clear(uint32_t argb);
    void line(double x0, double y0, double x1, double y1, uint32_t argb);
    void fill_rect(int x, int y, int w, int h, uint32_t argb);
    int width() const { return w_; }
    int height() const { return h_; }
    const uint32_t* pixels() const { return px_.data(); }
    uint32_t at(int x, int y) const { return px_[size_t(y) * size_t(w_) + size_t(x)]; }

private:
    int w_ = 0, h_ = 0;
    std::vector<uint32_t> px_;
};

inline uint32_t argb(Rgb c) { return 0xFF000000u | uint32_t(c.r) << 16 | uint32_t(c.g) << 8 | c.b; }

/// A line of Vessel Viewer's overlay in pixels; `black_box`: the filled black square from `a` to `b` under the centre of
/// mass marker instead of a line.
struct WireSegment {
    Point2 a, b;
    uint32_t argb = 0;
    bool black_box = false;
};
struct VesselOverlay {
    std::vector<WireSegment> lines;
};
/// The engine cones (pulsing, `pulse` 0..1 through one period) and the magenta centre-of-mass marker (`marker` pixels
/// half size) drawn over the vessel: the wireframe rasters them, the 3D view draws them over the model.
VesselOverlay vessel_overlay(const VesselWire& wire, const WireProjection& proj, double pulse, double marker);

/// The whole drawing on black: every part's edges in its mode colour, Vessel Viewer's engine cones (pulsing,
/// `pulse` 0..1 through one period) and the magenta centre-of-mass marker (`marker` pixels half size). Returns the
/// number of lines drawn.
size_t draw_vessel_wire(WireRaster& raster, const VesselWire& wire, VesselMode mode, double spin_deg, double pulse,
                        double marker);

}  // namespace ksphmi
