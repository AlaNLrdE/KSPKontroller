// The cockpit panel scene: one shared layout for every skin (cockpit_layout), the click hit test, and the
// composition (paint_cockpit) that asks a skin's CockpitPainter for each material: group frames, lamps, toggle
// levers, readouts, key caps and guards. Every skin keeps its own lamps, lettering and panel art; the composition
// only decides what goes where and which lamp is lit. Static art (frames, housings, unlit legends, captions) is
// drawn in the `art` pass, which skins cache per screen size; the live pass draws lit lamps, lever positions,
// values and click feedback.
#pragma once

#include <algorithm>

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "canvas.hpp"
#include "theme.hpp"
#include "cockpitinput.hpp"
#include "model.hpp"

namespace ksphmi {

/// Whether the screen `c` draws on shows flight scene `s` (Canvas::scene_mask).
inline bool shows_scene(const Canvas& c, FlightScene s) { return (c.scene_mask >> static_cast<int>(s)) & 1u; }
/// The touch screen of two displays draws no skin header and no ribbon (Canvas::touch_panel): in flight its scenes
/// under the control strip, outside flight its own portrait panel (facilitytouch.hpp).
inline bool bare_flight(const Canvas& c, const Snapshot& s) {
    (void)s;
    return c.touch_panel;
}

/// The touch screen's portrait canvas is this many units wide: 1u = 1080 / 92 = 11.7 px, about 2.1 mm on the 15.6 in
/// 1920x1080 panel, as 1u is on the main screen (2520x1680, 15 in), so the type ramp reads the same on both.
constexpr double TOUCH_PORTRAIT_WIDTH_U = 92;
/// The touch screen's flight scenes with a portrait layout (COCKPIT, MECHJEB).
inline bool has_portrait_layout(FlightScene s) { return s == FlightScene::Cockpit || s == FlightScene::MechJeb; }
/// Make `c` the touch screen's portrait canvas: touch_panel, and u from its width (TOUCH_PORTRAIT_WIDTH_U).
inline void set_touch_portrait(Canvas& c) {
    c.touch_panel = true;
    c.u = c.w / TOUCH_PORTRAIT_WIDTH_U;
}

/// The main screen's portrait canvas is this many units wide: 1u = 1680 / 107 = 15.7 px, 2.11 mm on the 16 in
/// BOE panel (0.134 mm a pixel), the unit of the text-size census, so the type ramp keeps its physical sizes there.
constexpr double MAIN_PORTRAIT_WIDTH_U = 107;
/// The main screen's flight scenes with a portrait layout (the others stay letterboxed landscape layouts).
inline bool has_main_portrait_layout(FlightScene s) {
    return s == FlightScene::Instruments || s == FlightScene::Glance || s == FlightScene::Orbit || s == FlightScene::Map ||
           s == FlightScene::Vessel || s == FlightScene::Cameras ||
           s == FlightScene::Docking || s == FlightScene::Contracts || s == FlightScene::Scansat;
}
/// Make `c` the main screen's portrait canvas: main_portrait, and u from its width (MAIN_PORTRAIT_WIDTH_U).
inline void set_main_portrait(Canvas& c) {
    c.main_portrait = true;
    c.u = c.w / MAIN_PORTRAIT_WIDTH_U;
}
/// The main screen's portrait layouts apply: a main_portrait canvas taller than wide.
inline bool main_portrait(const Canvas& c) { return c.main_portrait && c.h > c.w; }

/// The scene ribbon below the header (cockpit panel and MechJeb scenes): a tab per FlightScene.
struct RibbonLayout {
    Rect ribbon;
    std::array<Rect, FLIGHT_SCENES> tabs{};
};
/// Tabs only for the scenes the screen shows (others stay empty, w = 0); none on either screen of two displays (the
/// main screen's portrait canvas gets an empty ribbon of height 0 at 10.8u: its scenes' panels start at 12.4u).
RibbonLayout ribbon_layout(const Canvas& c);
/// Each tab's click area (R-011, owner 2026-12-05): the tab's columns, stretched up into the skin's empty band
/// between its header and the ribbon and down to the scene's panels; the art is unchanged. Top / bottom in u:
/// KSP1 / KSP2 6.0 to 15.8, Apollo 10.9 to 16.4, Classic 11.0 to 16.4, Steampunk 7.0 to 16.4.
std::array<Rect, FLIGHT_SCENES> ribbon_tab_hits(const Canvas& c, const std::string& skin);

/// Where everything of the panel goes, in pixels, from the screen size alone (same for every skin).
struct CockpitLayout {
    Rect ribbon, attitude, staging, recovery, systems, groups, strip;
    std::array<Rect, CTL_COUNT> face{};   ///< the button, lamp or switch cell: also the click area
    std::array<Rect, CTL_COUNT> key{};    ///< the KSP key cap under the control (empty: none)
    std::array<Rect, CTL_COUNT> lever{};  ///< switches: the lever inside the cell (lamp = face top)
    std::array<Rect, CTL_COUNT> lamp{};   ///< switches: the name lamp at the top of the cell
    Rect stage_readout, next_list, speed_readout, throttle_bar, throttle_readout, warp_readout, arm_lamp;
    std::array<Rect, 4> chute_lamps{};    ///< STOWED, ARMED, OPEN, CUT
    std::array<Rect, 3> safety_lamps{};   ///< SAFE, RISKY, UNSAFE
    struct Caption {
        std::string text;
        float units;
        double x, y;
        Anchor anchor;
        bool ribbon = false;  ///< on the dark scene ribbon (key cap colours)
    };
    std::vector<Caption> captions;  ///< static painted captions (SAS MODE, NEXT STAGE ...)
};
/// On the touch screen's portrait canvas (touch_panel, taller than wide) the portrait panel: no ribbon, no key caps,
/// the groups reflowed down the canvas, every button at least 7.8u (90 px) both ways.
CockpitLayout cockpit_layout(const Canvas& c);

/// The striped guard over ABORT, CUT or QUICK LOAD (inside the control's face).
Rect guard_rect(const CockpitLayout& l, Ctl id, double u);
/// A closed guard's plate (R-027, ARM's pattern): solid, in the key cap colour, 0.8u inside the stripes' outer edge.
constexpr double GUARD_PLATE_INSET = .8;
/// QUICK LOAD's engraved legend: "LOAD" over its F9 key cap (the click log keeps ctl_legend's "QUICK LOAD").
constexpr const char* QUICKLOAD_LEGEND = "LOAD";

/// The control under (x, y) in canvas pixels, if any.
std::optional<Ctl> cockpit_hit(const CockpitLayout& l, int x, int y);

enum class Lamp { Off, Green, White, Amber, Red };

/// The size the scene painters really letter `units` at (user, 2026-12-03: the scenes' small print could not be
/// read from the seat, only INSTRUMENTS): everything under 2.8u is 40 % larger, at least 1.95u and at most 2.8u.
/// Every painter's text() and measure() apply it, so callers keep their order of sizes and room fitting stays
/// exact (text with a room still shrinks to fit it).
inline float readable_units(float units) {
    return units < 2.8f ? std::min(2.8f, std::max(1.95f, units * 1.4f)) : units;
}

struct CockpitView;

/// A skin's materials for the panel. The defaults are plain shapes in the painter's colours; skins override what
/// they have (Apollo lamps and segment windows, KSP buttons ...).
class CockpitPainter {
public:
    virtual ~CockpitPainter() = default;
    // Colours used by the defaults and by the composition's own text and icons.
    virtual Color ink() const = 0;       ///< painted captions and legends
    virtual Color dim_ink() const = 0;   ///< secondary captions, unlit symbols
    virtual Color lit_ink() const { return Color{14, 20, 14}; }  ///< text and symbols on a lit face
    virtual Color unlit_ink() const { return dim_ink(); }        ///< symbols on an unlit lamp face
    /// Symbols drawn by the composition on a lamp face (SAS mode icons): lit or unlit.
    virtual Color face_ink(Lamp lit) const { return lit != Lamp::Off ? lit_ink() : unlit_ink(); }
    virtual Color veil_ink() const { return Color{226, 228, 220}; }  ///< text over a grey veil
    virtual Color lamp_color(Lamp l) const;
    virtual Color well() const { return Color{8, 10, 12}; }
    virtual Color key_fill() const { return Color{26, 30, 34}; }
    virtual Color key_ink() const { return dim_ink(); }
    /// The legend on a closed guard's plate (key_fill): at least 4.5:1 on it.
    virtual Color plate_ink() const { return key_ink(); }
    /// Live values in data columns (ORBIT DATA): plain, and planned (maneuver) values.
    virtual Color value_ink() const { return theme::VALUE; }
    virtual Color plan_ink() const { return theme::PLANNED; }  // S-005: violet, never caution amber
    /// The painter for a data column inside `r` (style review S-019). Skins with a data module (Apollo: the charcoal
    /// module of ORBIT DATA, P1-A) lay it in the art pass and return the module's painter; the default draws nothing
    /// and returns this painter. Call it in both passes (live with any `r`) and letter the column with the result.
    virtual CockpitPainter& data_module(Canvas& c, const Rect& r, bool art) {
        (void)c, (void)r, (void)art;
        return *this;
    }
    /// True for a data module's painter: its values take value_ink() instead of the caption ink.
    virtual bool in_data_module() const { return false; }

    /// A skin whose cockpit controls have an inner layout of their own (terminal: text switches, radio lists, textual
    /// guards) draws the whole panel on cockpit_layout()'s rectangles and returns true; the default draws nothing.
    virtual bool cockpit(Canvas& c, bool art, const Snapshot& s, const CockpitView& view) {
        (void)c, (void)art, (void)s, (void)view;
        return false;
    }
    /// A row of MechJeb's module list. A skin with a list idiom of its own (terminal: a text menu with a cursor)
    /// draws the row (`home`: the touch screen's full-width row with `summary`; else the menu column's key `legend`)
    /// and its state (`run`: 0 idle, 1 running, 2 flying the ship) and returns true; the default draws nothing.
    virtual bool module_row(Canvas& c, const Rect& face, const std::string& legend, const std::string& title,
                            const std::string& summary, bool home, bool shown, int run, bool art) {
        (void)c, (void)face, (void)legend, (void)title, (void)summary, (void)home, (void)shown, (void)run, (void)art;
        return false;
    }
    /// A finished contract's status badge ("COMPLETED", "FAILED") in `r`: a skin that letters it its own way returns
    /// true; the default draws nothing (the scene lays its lit lamp colour and legend).
    virtual bool badge(Canvas& c, const Rect& r, const std::string& word, Lamp lit) {
        (void)c, (void)r, (void)word, (void)lit;
        return false;
    }
    /// A live meter drawn whole in one pass (GLANCE's throttle): a skin with a bar idiom of its own returns true.
    virtual bool meter(Canvas& c, const Rect& r, double fraction) {
        (void)c, (void)r, (void)fraction;
        return false;
    }
    /// A group frame with its title (art).
    virtual void frame(Canvas& c, const Rect& r, const std::string& title) = 0;
    /// Text in the skin's lettering, fitted into `room` pixels when room > 0: shrunk, then shortened with "..."
    /// so it never exceeds `room` whatever the font rasteriser (FreeType versions differ between machines).
    virtual void text(Canvas& c, const std::string& s, float units, Color color, double x, double y, Anchor a,
                      double room = 0);
    /// Width in pixels of `s` at `units` exactly as text() draws it (letter spacing, typeface).
    virtual int measure(Canvas& c, const std::string& s, float units) {
        return c.text_width(c.font(readable_units(units)), s);
    }
    /// A backlit lamp or push button: art draws the housing and unlit legend, live the lit face (when `lit` is
    /// not Off) with its legend. The legend is fitted inside the face, never larger than legend_units when set.
    virtual void lamp(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) = 0;
    /// The size lamp() would letter `legend` at in `r` (style review S-009: one size per ribbon, the largest that
    /// fits its longest legend).
    virtual float lamp_units(Canvas& c, const Rect& r, const std::string& legend) = 0;
    /// When > 0, lamps letter their legend at no more than this size (paint_ribbon sets it for its tabs).
    float legend_units = 0;
    /// When > 0, the size Apollo / Steampunk lamps start fitting their legend from (S-020: MechJeb lists at 2.6u).
    float legend_base = 0;
    /// When not empty, lamps size their symbol (Steampunk's bulb) as for this legend, so a group lettered at one size
    /// (legend_units) also has one bulb size and one legend column (visual QA 2026-12-06, SP-01 / SP-02).
    std::string sizing_legend;
    /// Whether this skin's lamps are a bulb beside a painted legend (Steampunk). Then paint_cockpit letters each
    /// group of lamps (chute states, chute safety, switches) at one size, the largest at which its longest legend
    /// fits, stacks the four chute state lamps in one column so their legends get the block's width, and draws the
    /// switches through switch_lamp() (visual QA 2026-12-06, SP-01 / SP-02). Off keeps a size per lamp.
    virtual bool bulb_lamps() const { return false; }
    /// A switch's name lamp: `lamp` at the top of the switch cell `face`, the lever in `lever` below it.
    virtual void switch_lamp(Canvas& c, const Rect& face, const Rect& lamp_rect, const Rect& lever_rect,
                             const std::string& legend, Lamp lit, bool art) {
        (void)face, (void)lever_rect;
        lamp(c, lamp_rect, legend, lit, art);
    }
    /// True while paint_ribbon draws the scene tabs (skins with a tab look of their own: Steampunk).
    bool ribbon = false;
    /// The ribbon's fill (art).
    virtual Color ribbon_fill() const { return key_fill(); }
    /// A toggle lever: art draws its base, live the lever up (`on`) or down; `fitted` false greys it.
    virtual void lever(Canvas& c, const Rect& r, std::optional<bool> on, bool fitted, bool art);
    /// A numeric window: art its glass (and unlit segments for `pattern`), live `text` aligned right.
    virtual void readout(Canvas& c, const Rect& r, const std::string& pattern, const std::string& text, bool art);
    /// The key cap under a control (art).
    virtual void keycap(Canvas& c, const Rect& r, const std::string& key);
    /// The key cap of one of the HMI's own Ctrl shortcuts: only where they work (Canvas::shortcut_hints).
    void shortcut_cap(Canvas& c, const Rect& r, const std::string& key) {
        if (c.shortcut_hints) keycap(c, r, key);
    }
    /// A horizontal bar (throttle): art the track, live the fill.
    virtual void bar(Canvas& c, const Rect& r, double fraction, bool art);
    /// The guard over ABORT / CUT / QUICK LOAD: striped when closed (paint_guarded lays the plate inside), a thin
    /// raised frame when open (live).
    virtual void guard(Canvas& c, const Rect& r, bool open);
    /// Grey veil over a control that cannot act now (not fitted, no target, stage lock) (live).
    virtual void veil(Canvas& c, const Rect& r);
    /// Click feedback around a control (live): "sent" outline, "rejected" amber outline.
    virtual void feedback(Canvas& c, const Rect& r, CockpitInput::Feedback f, double now);

    // Whole-control hooks (owner, 2026-12-06): a skin may draw a control in its own idiom inside the control's
    // cell, instead of only recolouring the shared drawing. The cell (and so the hit box) never changes. The
    // defaults are exactly what the compositions drew before the hooks existed.
    /// A SAS mode key (`index` in SAS_MODES_HMI order). Default: a lamp with the mode's icon over its legend.
    virtual void sas_mode(Canvas& c, const Rect& r, int index, const std::string& legend, Lamp lit, bool art);
    /// One entry of a group of which one is chosen (speed reference, MechJeb's path and choice lists). Default: a lamp.
    virtual void choice(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) {
        lamp(c, r, legend, lit, art);
    }
    /// An action group's key. Default: a lamp.
    virtual void group_key(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) {
        lamp(c, r, legend, lit, art);
    }
    /// The whole closed cover of a guarded control in `r` (live), with its legend. Default: false, and paint_guarded
    /// draws guard(), the key-coloured plate, the legend and the glint.
    virtual bool guard_cover(Canvas& c, const Rect& r, const std::string& legend, Lamp lit) {
        (void)c, (void)r, (void)legend, (void)lit;
        return false;
    }
    /// Whether the skin shows the vessel as a 3D model (VESSEL's REAL mode key and 3D switch). Default: yes.
    virtual bool vessel_3d() const { return true; }
};

/// A guarded control's live cover: closed, the stripes with a solid key cap coloured plate (guard_plate) carrying
/// `legend` (lit by `lit` when the game reports it); open, the raised frame over the button itself.
void paint_guarded(Canvas& c, CockpitPainter& p, const Rect& r, const std::string& legend, Lamp lit, bool open);
Rect guard_plate(const Canvas& c, const Rect& guard);

/// `s` shortened with "..." until measure(s, units) fits `room` (unchanged when it already fits).
std::string shorten_to(CockpitPainter& p, Canvas& c, std::string s, float units, double room);

/// The size CockpitPainter::text() ends at for `s` at `units` in `room` (before any "...").
float fitted_units(CockpitPainter& p, Canvas& c, const std::string& s, float units, double room);

/// The painter units that draw at `size` text units (the inverse of readable_units, for sizes from the type ramp).
inline float exact_units(float size) { return size >= 2.8f ? size : std::max(1.4f, size / 1.4f); }

/// "250.0 km" -> number "250.0", unit "km"; "0.1111" -> no unit. False when the value is not a single number with an
/// optional unit (text, durations such as "37m 17s", "--").
bool split_number(const std::string& value, std::string& number, std::string& unit);

/// Data columns (style review S-006): label | number on the decimal point + unit | countdown, right-aligned.
/// Sizes from the type ramp: label 2.2u in the label ink, number 2.6u, unit and countdown 2.2u.
struct DataColumns {
    double label_x = 0, value_x = 0, right = 0;
    static constexpr float LABEL = 2.2f, NUMBER = 2.6f, UNIT = 2.2f, COUNTDOWN = 2.2f;
};
/// The label of a row, in the painter's label ink, fitted between label_x and value_x.
void data_label(Canvas& c, CockpitPainter& p, const DataColumns& col, double y, const std::string& label);
/// The value of a row: a number with its decimal point at a fixed x (digits in fixed cells of the widest digit, so
/// proportional figures do not jitter) and its unit one tier smaller in the label ink, or plain text from value_x;
/// then `countdown` right-aligned at `right` in `countdown_ink`. Numbers are never shortened (P1-C).
void data_value(Canvas& c, CockpitPainter& p, const DataColumns& col, double y, const std::string& value, Color ink,
                const std::string& countdown = "", Color countdown_ink = Color{});

/// The input state the live pass shows (armed, open guards, feedback); null in the art pass or without clicks.
struct CockpitView {
    const CockpitInput* input = nullptr;
    double now = 0;
};

/// The ribbon with its captions and tabs, `shown` lit (art: ribbon, captions and unlit tabs; live: the lit tab).
void paint_ribbon(Canvas& c, bool art, FlightScene shown, CockpitPainter& p);

/// Draw the panel below the skin's own header: the art pass (`art` true) or the live pass.
void paint_cockpit(Canvas& c, bool art, const Snapshot& s, const CockpitView& view, CockpitPainter& p);

/// The Classic skin's materials (theme.hpp colours, rounded cards).
class ClassicCockpitPainter : public CockpitPainter {
public:
    Color ink() const override;
    Color dim_ink() const override;
    Color unlit_ink() const override { return Color{196, 208, 222}; }
    Color key_fill() const override { return Color{30, 40, 54}; }
    Color plate_ink() const override { return unlit_ink(); }  // #C4D0DE on #1E2836: 9.5:1 (key ink: 4.3:1)
    void frame(Canvas& c, const Rect& r, const std::string& title) override;
    void lamp(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) override;
    float lamp_units(Canvas& c, const Rect& r, const std::string& legend) override;
};

}  // namespace ksphmi
