// Colours and the panel shape shared by the screens (display.py and navball.py constants).
// MUTED is #74849C (style review S-003, 2026-12-05): 4.60:1 on PANEL, 5.09:1 on BG, still below LABEL.
#pragma once

#include "canvas.hpp"

namespace ksphmi::theme {

constexpr Color BG{10, 14, 20}, PANEL{19, 26, 36}, GRID{34, 45, 60}, MUTED{116, 132, 156}, LABEL{122, 140, 164},
    VALUE{232, 238, 245}, ACCENT{70, 200, 255}, GOOD{96, 222, 140}, WARN{255, 186, 72}, BAD{255, 92, 92},
    BODY{46, 96, 150}, ATMOSPHERE{24, 48, 78},
    MANEUVER{224, 160, 48};  // KSP's orange dashed post-burn patch: the KSP skins' ORBIT keeps it
/// Planned (maneuver) values, dashes and pins in Classic and Steampunk (style review S-005): violet #B48CFF, 6.8:1
/// on PANEL, deltaE 120 to WARN (117 under deuteranopia). The orange MANEUVER read as a caution there.
constexpr Color PLANNED{180, 140, 255};

// navball.py
constexpr Color SKY{37, 133, 173}, GROUND{157, 91, 35}, INK{215, 226, 221}, GOLD{255, 194, 39}, WHITE{235, 242, 245},
    GREEN{180, 245, 38}, MAGENTA{240, 83, 213}, CYAN{65, 225, 234};

/// Status inks for text on a light painted plate (Apollo, style review S-018): at least 4.7:1 on the darkest plate
/// #B1B4AF. GOOD #17401E 5.6:1, CAUTION #6B3500 4.7:1 (as R-032), WARNING #6E1309 5.7:1. The lamp colours
/// (#147032, #A85600, #B01E1E) were 2.5-3.3:1 there.
constexpr Color PLATE_GOOD{23, 64, 30}, PLATE_CAUTION{107, 53, 0}, PLATE_WARNING{110, 19, 9};
/// Dark lettering means a light painted panel (Apollo's plate): status text then takes the PLATE_ inks.
inline bool dark_lettering(Color ink) { return ink.r * .3 + ink.g * .59 + ink.b * .11 < 110; }

/// Dark legend on a filled caution / warning title band (S-004): 10.7:1 on #F8C72F, 5.2:1 on #F85543.
constexpr Color BAND_INK{26, 29, 30};

/// The non-hue caution cue (S-004, colour-vision safety): a triangle for a caution, a filled square for a warning,
/// `size` wide with its left edge at x, centred on cy. One convex polygon or one rect: cheap on the software renderer.
inline void caution_mark(Canvas& c, double x, double cy, double size, bool warning, Color ink) {
    const float s = static_cast<float>(size), fx = static_cast<float>(x), fy = static_cast<float>(cy);
    if (warning) {
        c.fill_rect(fx + s * .08f, fy - s * .42f, s * .84f, s * .84f, ink);
        return;
    }
    c.polygon({{fx + s / 2, fy - s * .5f}, {fx + s, fy + s * .42f}, {fx, fy + s * .42f}}, ink);
}

inline void panel(Canvas& c, const Rect& r) {
    c.rounded_rect(r, static_cast<float>(static_cast<int>(1.2 * c.u)), PANEL);
    c.layout_box({Canvas::LayoutBox::Frame, r, {}, {}, ""});
}

}  // namespace ksphmi::theme
