// Contract popups (user, 2026-12-04): like KSP's own messages, the Pi announces a finished contract ("CONTRACT
// COMPLETED" with the title and the rewards, "CONTRACT FAILED" with the penalties, ...) for 10 s and a parameter
// of an active contract that completed ("REQUIREMENT MET") or failed for 5 s, over whatever flight scene is shown.
// Events come from ContractWatcher (contracts.hpp) through Snapshot::contract_events and queue one after another.
// A click on the popup dismisses it (and goes no further); a click elsewhere reaches the scene as usual, and once
// the popup is gone it blocks nothing. Drawn with the skin's CockpitPainter, lettered like the scenes.
// R-013 (owner, 2026-12-05): the popup docks over the VESSEL panel (flight_layout(), the least critical live panel)
// instead of covering the metric tiles, and queued popups are HELD while the throttle is open or a maneuver node is
// less than 60 s away; the one held starts again, with its full time, once the burn is over.
#pragma once

#include <deque>
#include <optional>
#include <string>
#include <vector>

#include "canvas.hpp"
#include "cockpit.hpp"
#include "contracts.hpp"
#include "model.hpp"

namespace ksphmi {

class ContractPopups {
public:
    static constexpr double CONTRACT_SECONDS = 10, PARAM_SECONDS = 5;
    static constexpr size_t MAX_QUEUE = 12;  ///< beyond it the oldest waiting parameter notices are dropped
    static double seconds(const ContractEvent& e) { return e.contract_event() ? CONTRACT_SECONDS : PARAM_SECONDS; }

    /// Queue the events newer than any fed before (by sequence number); null or empty changes nothing.
    void feed(const std::vector<ContractEvent>* events, double now);
    /// The popup to show at `now` (expired ones leave the queue; the next starts then). Null when none, and while
    /// `hold` (contract_popups_held): nothing shows or expires then, and the first popup after it gets its full time.
    const ContractEvent* current(double now, bool hold = false);
    /// Seconds the current popup has been shown (0 when none).
    double age(double now) const { return queue_.empty() ? 0 : now - since_; }
    /// Events waiting after the current one.
    size_t waiting() const { return queue_.empty() ? 0 : queue_.size() - 1; }
    /// Drop the current popup (a click on it); the next one starts at `now`.
    void dismiss(double now);
    bool empty() const { return queue_.empty(); }
    /// The popup on screen now without advancing the queue (null when none or held): the touch screen's status bar
    /// repeats it as one line (D-003).
    const ContractEvent* shown() const { return queue_.empty() || held_ ? nullptr : &queue_.front(); }

private:
    std::deque<ContractEvent> queue_;
    double since_ = 0;
    bool held_ = false;
    uint64_t last_seq_ = 0;
};

/// The popup's headline: "CONTRACT COMPLETED", "REQUIREMENT MET", ...
const char* contract_popup_headline(ContractEvent::Kind k);
/// Failed, cancelled, expired and failed requirements (red), the rest good news.
bool contract_popup_bad(ContractEvent::Kind k);

/// Seconds before a maneuver node from which popups wait (R-013).
constexpr double CONTRACT_POPUP_NODE_SECONDS = 60;
/// Whether popups wait now: the throttle is above 0 (not a kerbal on EVA) or a node is less than 60 s ahead.
bool contract_popups_held(const Snapshot& s);

/// The popup's rectangle on this canvas: the VESSEL panel of flight_layout() (`flight_deck` as the skin uses it).
Rect contract_popup_rect(const Canvas& c, bool flight_deck);

/// Lines of `text` at `units` that fit in `room` pixels, word by word, at most `max_lines`: the last one ends with
/// "..." when words are left over. A word wider than `room` gets a line of its own (the painter shrinks it).
std::vector<std::string> contract_popup_lines(Canvas& c, CockpitPainter& p, const std::string& text, float units,
                                              double room, size_t max_lines);

/// Draw `e` (shown for `age` seconds, `waiting` more queued) with the skin's materials in contract_popup_rect().
/// Returns its rectangle.
Rect paint_contract_popup(Canvas& c, CockpitPainter& p, const ContractEvent& e, double age, size_t waiting,
                          bool flight_deck);

}  // namespace ksphmi
