// The touch screen's status bar in flight (D-002, dual-display review 2026-12-05): with two displays the touch
// screen's flight scenes draw no skin header, so this 60 px bar across the top of its portrait canvas carries what
// the header did: the link lamp (LIVE, STALE n s, SEARCHING, LINK LOST, plus the SIMULATOR badge) and the single
// flight caution of the shared order (cautions.hpp, the same inputs as the main screen's header), then the vessel.
// D-003: while the main screen shows a contract popup the bar repeats it as one line instead of the vessel; a tap on
// that line dismisses the popup, a tap anywhere else on the bar does nothing.
#pragma once

#include <string>

#include "canvas.hpp"
#include "cautions.hpp"
#include "contracts.hpp"
#include "dualscreen.hpp"
#include "model.hpp"

namespace ksphmi {

class ControlStrip;
struct StripView;
class TouchSheet;
struct TouchStatus;
struct ChromeStyle;

/// A skin that draws the touch chrome whole, in an idiom of its own (terminal: a console status line, a function-key
/// bar, a text menu sheet; retro_terminal.hpp), on the same boxes the shared painters use, so every hit test holds.
/// ChromeStyle::painter is null for the skins that only recolour the shared chrome.
struct ChromePainter {
    virtual ~ChromePainter() = default;
    /// The status bar: `link`, `caution` and `right` are the shared painter's three slots inside `bar`.
    virtual void status(Canvas& c, const Box& bar, const Box& link, const Box& caution, const Box& right,
                        const TouchStatus& st, const ChromeStyle& style) const = 0;
    /// The control strip's buttons and, when open, the picker's rows (the overlay is already cleared).
    virtual void strip(Canvas& c, const ControlStrip& strip, const StripView& view, const ChromeStyle& style) const = 0;
    /// The open MAIN SCREEN sheet.
    virtual void sheet(Canvas& c, const TouchSheet& sheet, const ChromeStyle& style) const = 0;
};

/// The touch screen's own chrome (status bar, control strip, MAIN SCREEN sheet) in the skin's typeface and colours
/// (visual QA 2026-12-06 K1-06, K2-42, AP-22, SP-28: they were Classic's navy and the plain sans in every skin).
struct ChromeStyle {
    std::string face;           ///< the skin's typeface ("" : the canvas's default, Classic)
    Color bg{}, rule{}, panel{}, frame{};  ///< bar fill, its rule, an unlit key's face and its rim
    Color value{}, label{}, muted{};       ///< key legends, the vessel line, NO CAUTION / unusable keys
    Color accent{}, accent_ink{};          ///< a lit key and its legend
    Color band_ink{};           ///< legends on the caution / SIMULATOR bands
    const ChromePainter* painter = nullptr;  ///< a skin with chrome of its own (terminal), else null
};
/// Each skin's chrome; unknown names get Classic's.
ChromeStyle chrome_style(const std::string& skin);
/// The skin's typeface file ("" for Classic's default face).
std::string skin_typeface(const std::string& skin);

/// What the bar shows, worked out from the snapshot alone (unit tested; the painter only lays it out).
struct TouchStatus {
    std::string link;            ///< "LIVE", "STALE 12s", "SEARCHING", "LINK LOST"
    Level link_level = Level::Normal;
    std::string source;          ///< the SIMULATOR badge (Snapshot::source_label), "" for the game
    std::string caution;         ///< "PE SURFACE +1", "" when no caution is active
    bool caution_red = false;    ///< a warning (PE SURFACE, LINK LOST), not a caution
    std::string vessel;          ///< "Kerbal X  ·  ORBITING"
    std::string notice;          ///< D-003: the main screen's contract popup as a line ("CONTRACT COMPLETED  ·  ...")
    bool notice_bad = false;
    /// Everything drawn, as one string: the bar is repainted only when it changes.
    std::string key() const;
};

/// The caution's long words for the bar: "SEARCHING" / "LINK LOST", "NO DATA", "PE SURFACE", "PE ATMO", "LOW POWER",
/// "LOW FUEL", "ESCAPE", "".
const char* touch_caution_words(Caution c, bool link_lost);

/// The touch overlay's repaint key (bar + skin): the chrome follows the skin, so a skin change alone repaints the
/// header and the control strip even when the bar's text is the same. status: null when the bar is not shown.
std::string touch_overlay_key(const std::string& skin, const TouchStatus* status);

/// The bar's content at `now`: `skin` picks the LOW FUEL input as that skin's header does (caution_fuel), `popup` is
/// the main screen's current contract popup (null: none).
TouchStatus touch_status(const Snapshot& s, double now, const std::string& skin, const ContractEvent* popup);

/// Where a tap on the bar lands: the notice dismisses the main screen's popup; nothing else on the bar acts.
enum class StatusTap { Nothing, DismissNotice };
StatusTap touch_status_tap(const Box& bar, const TouchStatus& st, int x, int y);

/// Paint the bar into `bar` of the touch overlay in the skin's chrome (default: Classic's).
void paint_touch_status(Canvas& c, const Box& bar, const TouchStatus& st, const ChromeStyle& style = chrome_style(""));

}  // namespace ksphmi
