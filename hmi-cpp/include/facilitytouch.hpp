// The touch screen of two displays outside flight (docs/hmi.rst "Two displays", "Facility commands"): the control
// strip exists only in flight; elsewhere the touch screen shows that scene's own controls on a portrait panel in the
// skin's materials. At the Space Center (and its facility dialogs, the Tracking Station) the KSC keys: VAB, SPH, LAUNCH
// PAD, RUNWAY, TRACKING STATION, MISSION CONTROL, ASTRONAUT COMPLEX, R&D, ADMINISTRATION and SPACE CENTER, the current
// place lit; in the VAB / SPH the editor pages (BUILD, ACTIONS, CREW & CARGO) and SPACE CENTER; anywhere else (link
// search, main menu, not in flight) a readable status. The keys send Command::GoFacility (KSPSerialIO's UDP 50002
// "KSPHMI/1 GO", off unless HmiSceneCommands = 1 in its config.xml) or, for the editor pages, the board's SAS / RCS
// editor step (KSPHMI.Press). No contract popup or other overlay is drawn over this panel.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "canvas.hpp"
#include "cockpit.hpp"
#include "keyboard.hpp"
#include "model.hpp"
#include "netinfo.hpp"

namespace ksphmi {

/// Which portrait panel the touch screen shows outside flight.
enum class TouchPanel { Status, Ksc, Editor };
/// The panel for a snapshot that is not in flight: KSC for the Space Center, its four dialogs and the Tracking
/// Station; Editor for the VAB / SPH; Status for everything else (connecting, main menu, an unknown scene).
TouchPanel touch_panel_kind(const Snapshot& s);
/// Whether `c` (the touch screen's canvas) shows a touch panel for `s`: the touch screen, not in flight.
inline bool touch_panel_shown(const Canvas& c, const Snapshot& s) { return c.touch_panel && s.state != State::Flight; }

enum class TouchKey {
    SpaceCenter, Vab, Sph, LaunchPad, Runway, TrackingStation, MissionControl, AstronautComplex, Research,
    Administration, PageBuild, PageActions, PageCrew, Launch, ContractsNext
};
constexpr int TOUCH_KEYS = 15;
/// The facility command's target ("space_center", "vab", ..., "launch"), "" for the editor pages and the contracts
/// page key.
const char* touch_key_target(TouchKey k);
/// The engraved legend ("TRACKING STATION", "R&D", "CREW & CARGO").
const char* touch_key_legend(TouchKey k);
/// The key that names a context scene ("vab" -> Vab), nullopt for none.
std::optional<TouchKey> touch_key_for_place(const std::string& scene);

struct TouchButton {
    TouchKey key;
    Rect r;
};
struct TouchGroup {
    Rect r;
    std::string title;
};
/// Where everything goes on the portrait touch canvas (pixels), from the canvas size alone.
struct TouchPanelLayout {
    TouchPanel kind = TouchPanel::Status;
    Rect title;    ///< the title band at the top (building name, KSP KONTROLLER)
    Rect info;     ///< the editor's CRAFT data or the status panel's text (empty on the KSC panel)
    Rect notice;       ///< the GAME REPLY group at the bottom (what KSPSerialIO answered)
    Rect notice_text;  ///< its line, below the group's title band (a caution mark leads a refusal)
    Rect state_lamp;   ///< the status panel's LINK lamp (amber searching, red lost, green game answering)
    Rect contracts;    ///< the editor's ACTIVE CONTRACTS list (inside its group, above MORE CONTRACTS)
    Rect checks;       ///< the editor's PRE-LAUNCH CHECKS lines (inside its group, right above LAUNCH!)
    double contract_h = 0;  ///< one contract's rows there
    std::vector<TouchGroup> groups;
    std::vector<TouchButton> buttons;
};
TouchPanelLayout touch_panel_layout(const Canvas& c, TouchPanel kind);

/// Whether a key can act now (otherwise it is veiled): at the Space Center every building; in a facility dialog or
/// the Tracking Station only SPACE CENTER; in the editor SPACE CENTER and, in the VAB with a ship report, the pages.
bool touch_key_enabled(TouchKey k, const Snapshot& s);
/// Whether the key's lamp is lit green: the place the game is in, or the editor page shown.
bool touch_key_current(TouchKey k, const Snapshot& s);

/// The enabled key under (x, y), if any.
std::optional<TouchKey> touch_panel_hit(const TouchPanelLayout& l, const Snapshot& s, int x, int y);

/// How many contracts one page of the editor's list holds.
int touch_contracts_per_page(const TouchPanelLayout& l);
/// The active contracts the editor panel lists for `s` (the fleet report's), empty when none or unknown.
const std::vector<FleetContract>& touch_contracts(const Snapshot& s);

/// The touch panel's presses (display thread): the commands to send, the pending key (amber until KSPSerialIO
/// answers, at most PENDING s) and the last answer as a line of text. An editor craft with unsaved changes answers
/// "unsaved": a second SPACE CENTER within CONFIRM s sends the confirmation (KSP's own exit dialog then asks on the PC).
/// LAUNCH! takes two presses (user, 2026-12-05): the first arms it for ARM s (hazard state and countdown on the key),
/// the second sends the confirmed launch; nothing is sent by the first, nor by a double tap (SETTLE).
class FacilityInput {
public:
    static constexpr double PENDING = 2.5, NOTICE = 8.0, CONFIRM = 8.0, ARM = 5.0;
    static constexpr double SETTLE = 0.4;  ///< a LAUNCH! press this soon after the arming one is the same tap: ignored
    std::vector<Command> press(TouchKey k, const Snapshot& s, double now);
    /// Take a new reply from the snapshot (Snapshot::facility_reply); the first snapshot only sets the baseline.
    void update(const Snapshot& s, double now);
    std::optional<TouchKey> pending(double now) const;
    struct Notice {
        std::string text;
        Lamp lamp = Lamp::White;
    };
    std::optional<Notice> notice(double now) const;
    /// LAUNCH! armed: the seconds left to press it again.
    std::optional<double> launch_armed(double now) const;
    /// MORE CONTRACTS presses so far: the panel shows page contracts_page() modulo its page count.
    int contracts_page() const { return contracts_page_; }
    /// Something on the panel changes with time (pending key, a notice still shown): redraw every tick.
    bool busy(double now) const;
    void reset();

private:
    void say(const std::string& text, Lamp lamp, double now);
    std::optional<TouchKey> pending_;
    double pending_at_ = -1e9;
    std::string pending_page_;  ///< editor page asked for (pending ends when the report shows it)
    bool seq_known_ = false;
    uint32_t seen_seq_ = 0;
    std::string notice_;
    Lamp notice_lamp_ = Lamp::White;
    double notice_until_ = -1e9;
    double unsaved_until_ = -1e9;  ///< "unsaved" answered: SPACE CENTER until then sends confirm
    double armed_until_ = -1e9;    ///< LAUNCH! armed until then
    int contracts_page_ = 0;
};

/// What KSPSerialIO's reply means, for the notice line ("FACILITY COMMANDS ARE OFF: ...").
std::string facility_reply_text(const FacilityReply& r);

/// The input state the live pass shows; null input in the art pass or without presses.
struct TouchPanelView {
    const FacilityInput* input = nullptr;
    double now = 0;
    TwrLimits twr;  ///< [vab] TWR thresholds: the PRE-LAUNCH CHECKS list judges the launch and upper TWR with them
};

/// Draw the touch panel (the whole canvas, no header): art pass (`art` true: frames, key housings, titles) or the live
/// pass (lit / pending keys, veils, the craft, status and reply text).
void paint_touch_panel(Canvas& c, bool art, const Snapshot& s, const TouchPanelView& v, CockpitPainter& p);
/// The status panel's lines under the state: the link details (addresses hidden when `hide`, as on the main screen),
/// then what appears here and where KSP is awaited (the simulator when the snapshot comes from it).
std::vector<std::string> touch_status_lines(const Snapshot& s, bool hide = addresses_hidden());
/// The art cache key of the touch panel for `s` (the art depends on the kind and the place only).
std::string touch_panel_key(const Snapshot& s);

}  // namespace ksphmi
