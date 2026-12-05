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

/// The bar's content at `now`: `skin` picks the LOW FUEL input as that skin's header does (caution_fuel), `popup` is
/// the main screen's current contract popup (null: none).
TouchStatus touch_status(const Snapshot& s, double now, const std::string& skin, const ContractEvent* popup);

/// Where a tap on the bar lands: the notice dismisses the main screen's popup; nothing else on the bar acts.
enum class StatusTap { Nothing, DismissNotice };
StatusTap touch_status_tap(const Box& bar, const TouchStatus& st, int x, int y);

/// Paint the bar into `bar` of the touch overlay (plain theme colours, like the control strip, in every skin).
void paint_touch_status(Canvas& c, const Box& bar, const TouchStatus& st);

}  // namespace ksphmi
