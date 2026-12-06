// The `terminal` skin's own controls (owner, 2026-12-06: its levers, key mosaics, icon tiles and card frames were the
// other skins' widgets stroked in green). Everything here is a text console's idiom, drawn as lettering and strokes
// on the typeface's character grid:
//  * frames: character borders, "+--[ TITLE ]------+" with "|" sides (strokes on the cell pitch, the title lettered);
//  * push buttons: "[ STAGE ]", lit or selected ">[ STAGE ]<" in HOT over a cursor rule; no key boxes;
//  * choices: radio lists "( ) HOLD  (*) PRO"; toggles: "[X] SAS" or "SAS ...... [ON ]" / "[OFF]" / "[--] N/A";
//  * indicators: "* LIVE" / "- OPEN"; cautions and warnings keep the outlined mark between double "=" rules (the
//    warning's rules blink at 1 Hz);
//  * guards: a hatch-of-slashes rule over and under "ABORT [LOCKED]", opening to "ABORT [ARMED] > CONFIRM";
//  * readouts: dot leaders up to the value; bars "[####......]" with the hashes stroked;
//  * touch chrome: a console status line, a function-key bar and a text menu sheet.
// Nothing is filled except in the background colour, and every ink is a step of the variant's ramp.
#pragma once

#include <string>

#include "canvas.hpp"
#include "cockpit.hpp"
#include "retroskin.hpp"
#include "touchsheet.hpp"
#include "touchstatus.hpp"
#include "controlstrip.hpp"

namespace ksphmi {
namespace term {

/// What draws: the canvas, the ramp, the time (blinks) and whether live text clears its own cell (code rain).
struct Pen {
    Canvas& c;
    const RetroPalette& P;
    double now = 0;
    bool cover = false;
    double u() const { return c.u; }
    float thin() const { return std::max(1.0f, float(int(.08 * c.u + .5))); }
    float stroke() const { return std::max(1.0f, float(int(.15 * c.u + .5))); }
};

/// The advance of one character of the face at `size` units (the grid everything snaps to).
int cell(Canvas& c, float size);
/// Capitals fitted into `room`: shrunk up to 20 %, then shortened with "...".
Rect text(const Pen& p, const std::string& s, float size, Color ink, double x, double y, Anchor a, double room);

/// A horizontal character rule from x0 to x1 centred on y: '-' dashes, '=' double dashes, '.' dots or '/' slashes,
/// one per cell of `pitch` pixels (0: the 2.2u cell), the run centred between the ends.
void hrule(const Pen& p, double x0, double x1, double y, Color ink, char glyph = '-', double pitch = 0);
/// A vertical rule of "|" strokes from y0 to y1 at x.
void vrule(const Pen& p, double x, double y0, double y1, Color ink);

/// The top rule of a titled frame sits this far below the frame's top (the title is lettered on it).
constexpr double TITLE_Y = 1.7;
/// A character frame: "+" corners, "-" rules, "|" sides; the title "[ TITLE ]" lettered on the top rule. Reports
/// the Frame LayoutBox (band: the top 3.4u when titled).
void frame(const Pen& p, const Rect& r, const std::string& title);

enum class Kind {
    Command,  ///< a push button: "[ LABEL ]", lit ">[ LABEL ]<"
    Radio,    ///< one of a choice group: "( ) LABEL", selected "(*) LABEL"
    Toggle,   ///< an on / off item: "[ ] LABEL", on "[X] LABEL"
    Status    ///< an indicator, not pressed: "- LABEL", lit "* LABEL"
};
enum class Mark { None, Caution, Warning };

/// The size key() letters `label` at in `r` (never above `cap` when cap > 0).
float key_units(const Pen& p, const Rect& r, const std::string& label, float cap = 0);
/// A control as lettering inside `r`, reported as a Key LayoutBox. Unlit: DIM. Lit: the face is cleared (a Cover)
/// and lettered in HOT; a Caution / Warning gets its outlined mark between double rules.
/// `strong`: an unlit key lettered in INK (the touch chrome's keys) instead of DIM.
void key(const Pen& p, const Rect& r, const std::string& label, Kind kind, bool lit, Mark mark, float size,
         bool strong = false);
/// The four faint corner dots that show a large touch cell's extent (HOT when `lit`).
void corners(const Pen& p, const Rect& r, bool lit);

/// A bar as lettering: art "[..........]", live a stroked "#" per filled cell.
void bar(const Pen& p, const Rect& r, double fraction, Color ink, bool art);
/// A readout tile's art: the caption and its dot leader, reported as a Frame LayoutBox (band: its top 3u).
void metric_art(const Pen& p, const Rect& r, const std::string& label);
/// A caution's or warning's double "=" rule under a tile's value (the warning's blinks at 1 Hz).
void alert_rules(const Pen& p, const Rect& r, bool warning);
/// A readout's art: the dot leader along its foot (the live value is lettered above it, right-aligned).
void leader(const Pen& p, const Rect& r);
/// A block cursor (an outline, never filled) blinking at 2 Hz, its top left at (x, y).
void cursor(const Pen& p, double x, double y, double w, double h, Color ink, bool blink = true);

/// The cockpit panel in the console idiom, on cockpit_layout()'s own rectangles (so cockpit_hit() follows it).
void paint_cockpit(Canvas& c, bool art, const Snapshot& s, const CockpitView& view, CockpitPainter& painter,
                   const RetroPalette& pal);

}  // namespace term

/// The terminal skin's touch chrome (status line, function-key bar, MAIN SCREEN text menu): chrome_style("terminal")
/// hands it to the shared painters.
const ChromePainter* terminal_chrome();

}  // namespace ksphmi
