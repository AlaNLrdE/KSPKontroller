// The MechJeb scene's controls and what a click on each one does (no SDL and no drawing here, so the behaviour is
// unit tested without a display; mechjebpage.hpp lays the pages out and draws them).
//
// Settings go to the game as KSPHMIFlight.MechJebSet(key, value) and actions as MechJebAction(action), through
// the same command queue and thread as the keys. Like the cockpit panel, nothing shows a value the game has not
// reported: a changed setting shows "sent" until the next report carries it, and "rejected" when the plugin
// refuses it (unknown key, read only, invalid value) or no report confirms it within CONFIRM_TIMEOUT. ENGAGE (and
// the two timed launches, which engage the autopilot too) needs ARM first, in the cockpit panel's 5 s window.
// Values are typed on an on-screen keypad (Keypad) or stepped with - / + (right click: ten steps).
#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "cockpitinput.hpp"
#include "keyboard.hpp"
#include "model.hpp"

namespace ksphmi {

/// The module the MechJeb scene shows beside its menu; kept while the HMI runs. Menu button i opens page i + 1.
/// Menu is no longer a view of its own (user, 2026-12-03: menu on the left, the module's page beside it): it
/// stands for Ascent Guidance.
enum class MjPage { Menu, Ascent, Maneuver, Node, Landing, Rendezvous, Docking, Translatron, Spaceplane, SmartAss };
constexpr int MJ_PAGE_COUNT = 10;
/// "menu", "ascent", "maneuver", "node", "landing", "rendezvous", "docking", "translatron", "spaceplane", "smartass"
/// (--mechjeb-page, the art cache key).
const char* mj_page_name(MjPage p);
std::optional<MjPage> mj_page_named(const std::string& name);

/// One report key as the HMI shows and edits it. Numbers are shown in display units: display = SI * scale.
struct MjField {
    const char* key;
    const char* label;  ///< engraved caption (also the keypad title)
    bool flag;          ///< a 0/1 lamp toggle; the rest is unused
    const char* unit = "";
    double scale = 1;   ///< display value per SI unit (km: 0.001, %: 100)
    double step = 1;    ///< display units per - / + click (right click: x10)
    int decimals = 0;
    double min = 0, max = 0;  ///< display units, inclusive
    bool integer = false;
};
/// The field of a report key, or null.
const MjField* mj_field(const std::string& key);
/// Every field the MechJeb pages show (tests).
const std::vector<MjField>& mj_fields();
/// The SI value shown in display units with the field's decimals ("80.0").
std::string mj_format(const MjField& f, double si);
/// The segment pattern wide enough for every value in range ("8888.8", "-888.8").
std::string mj_pattern(const MjField& f);
/// A display value, checked against the field's range and integer rule, in SI units; nothing when invalid.
std::optional<double> mj_si(const MjField& f, double display);
/// The SI text sent with MechJebSet ("80000", "0.4").
std::string mj_wire(double si);
/// One - / + click from the SI value `si`: `direction` -1 or +1 steps (x10 with `coarse`), clamped to the range and
/// rounded to the field's decimals.
double mj_step(const MjField& f, double si, int direction, bool coarse);

/// The module tiles of the menu, in the approved order: Ascent Guidance first, Smart A.S.S. last.
struct MjModule {
    const char* title;
    const char* summary;
    bool live;           ///< opens its page (every module since phase 2)
    const char* state;   ///< the tile's state lamp legend ("AUTOPILOT ENGAGED")
};
/// Whether module `i`'s state lamp is lit for this report (nothing when the report does not say).
std::optional<bool> mj_module_engaged(int i, const MechJebReport& r);
/// The menu tile's live summary of module `i` (label, value), at most four lines; a value the report lacks is "--".
std::vector<std::pair<std::string, std::string>> mj_module_lines(int i, const MechJebReport& r);
extern const MjModule MJ_MODULES[9];
constexpr int MJ_MODULE_COUNT = 9;

/// The ascent paths of ascent.path, in MechJeb's AscentType order.
extern const char* const MJ_PATHS[3];

/// Every KSPHMIFlight.MechJebAction the pages send. An action that starts an autopilot needs ARM first; `confirm`
/// is the report key whose value `expect` confirms it ("" = it only flashes "sent").
struct MjActionInfo {
    const char* name;    ///< "ascent.engage"
    const char* legend;  ///< "ENGAGE AUTOPILOT"
    bool arm;
    const char* confirm;
    double expect;
    /// The report's `confirm` value names this very action, so its lamp may be lit from it. Off for the timed launches:
    /// ascent.enabled only says the autopilot is engaged, which ENGAGE AUTOPILOT shows.
    bool lit = true;
};
const std::vector<MjActionInfo>& mj_actions();
/// The index of an action name, -1 when unknown.
int mj_action_index(const std::string& name);

/// The Ascent Guidance LAUNCH group's actions: the first five of mj_actions(), in this order.
enum class MjAction { Engage, Disengage, LaunchRendezvous, LaunchTargetPlane, AbortTimedLaunch };
const char* mj_action_name(MjAction a);    ///< "ascent.engage" ...
const char* mj_action_legend(MjAction a);  ///< "ENGAGE AUTOPILOT" ...
/// Engage and the timed launches start the autopilot: they need ARM first.
bool mj_action_needs_arm(MjAction a);

/// One choice of an integer setting written by a lamp (maneuver.operation, maneuver.time_ref, smartass.target).
struct MjChoice {
    int value;
    const char* legend;
};
/// The Maneuver Planner's operations (maneuver.operation 0-7), its time references (MechJeb's TimeReference
/// numbers) and Smart A.S.S.'s targets (its Target numbers), as the pages offer them.
const std::vector<MjChoice>& mj_operations();
const std::vector<MjChoice>& mj_time_refs();
const std::vector<MjChoice>& mj_smartass_targets();
/// The legend of `value` in `choices`, or "".
const char* mj_choice_legend(const std::vector<MjChoice>& choices, int value);

/// A module page's STATUS line from the report (engaged or not, MechJeb's own status, the mode or the error);
/// Ascent Guidance builds its own (with the timed launch countdown).
std::string mechjeb_status(MjPage page, const MechJebReport& r);

/// The Rendezvous Planner's message: MechJeb's own line without a target or with the target in another SOI, else
/// its last refusal (rendezvous.planner_error); "" when there is none.
std::string mj_rendezvous_message(const MechJebReport& r);
/// Whether any autopilot the HMI can engage runs (MANEUVER PLANNER's planned nodes do not count).
bool mj_any_engaged(const MechJebReport& r);
/// Why module `i` (MJ_MODULES index) cannot do anything now (the touch list dims it): RENDEZVOUS and DOCKING
/// without a target, LANDING on the ground, NODE EXECUTOR without a node; nothing while its autopilot runs.
std::optional<std::string> mj_module_unavailable(int i, const MechJebReport& r, const Snapshot& s);

/// The on-screen keypad's keys: digits 0-9, then these.
enum MjPadKey { PAD_POINT = 10, PAD_MINUS, PAD_DELETE, PAD_CANCEL, PAD_SET, PAD_KEYS };
const char* mj_pad_legend(int key);

/// Something clickable in the MechJeb scene.
struct MjControl {
    enum Kind { Tab, Module, Back, Minus, Plus, Value, Flag, Path, Arm, Action, Pad, Choice, Sheet };
    Kind kind = Back;
    /// Tab: FlightScene; Module: MJ_MODULES index; Path: 0-2; Action: mj_actions() index; Pad: key; Choice: value
    int index = 0;
    std::string key{};  ///< Minus / Plus / Value / Flag / Choice: the report key
    /// What its feedback is kept under: the key for Minus / Plus / Value / Flag (they change the same setting),
    /// "path:N", "action:N", "arm", "module:N", "choice:KEY:N", "sheet".
    std::string id() const;
    bool operator==(const MjControl& o) const { return kind == o.kind && index == o.index && key == o.key; }
};

/// The numeric keypad that edits one field. The text starts as the shown value; the first digit replaces it.
class Keypad {
public:
    void open(const MjField& f, const std::optional<double>& si);
    void close() { open_ = false, error_.clear(); }
    bool is_open() const { return open_; }
    const std::string& key() const { return key_; }
    const std::string& text() const { return text_; }
    /// Why SET was refused ("" when it was not).
    const std::string& error() const { return error_; }
    /// True until the first key edits the starting value.
    bool fresh() const { return fresh_; }
    /// A digit, '.' or '-' (the sign toggles).
    void type(char c);
    void backspace();
    /// SET: the SI value to send, or nothing (error() says why) when the text is not valid for the field.
    std::optional<double> accept();

    static constexpr size_t MAX_CHARS = 10;

private:
    std::string key_, text_, error_;
    bool open_ = false, fresh_ = false;
};

/// What a click asks for: commands and/or a flight scene.
struct MechJebPress {
    std::vector<Command> commands;
    std::optional<FlightScene> scene;
};

class MechJebInput {
public:
    static constexpr double ARM_WINDOW = 5.0, CONFIRM_TIMEOUT = 3.0, SENT_FLASH = .6, REJECT_FLASH = 1.2;
    static constexpr double NOTICE_TIME = 5.0;
    using Feedback = CockpitInput::Feedback;

    MjPage page() const { return page_; }
    /// Show module page `p` from its first sheet (Menu: Ascent Guidance; on the touch screen the module list).
    void set_page(MjPage p) {
        home_ = p == MjPage::Menu, opened_ = !home_;
        page_ = p == MjPage::Menu ? MjPage::Ascent : p, sheet_ = 0;
    }
    /// The touch screen's module list is shown (its "MODULES" key); the landscape scene always shows the menu beside
    /// the module and ignores it. Back in the scene (reset), the last module opened is shown again.
    bool home() const { return home_; }
    /// Sheets turned on the module page (PAGE n/m on the page bar); the layout wraps it to its sheet count.
    int sheet() const { return sheet_; }

    /// Mouse button down on `c` with the snapshot shown at that moment; `coarse` (a right click): ten steps per
    /// - / +. Not Shift: the left Shift key ramps the throttle in flight.
    MechJebPress press(const MjControl& c, const Snapshot& s, double now, bool coarse = false);
    /// A key while the keypad is open: digits, '.', '-', Backspace, Enter (SET) and Escape (CANCEL) type into it.
    /// False (not consumed) for any other key or when the keypad is closed.
    bool key(const KeyEvent& e, const Snapshot& s, double now, MechJebPress& out);
    /// Compare pending changes with the newest snapshot (report and the plugin's last reply).
    void update(const Snapshot& s, double now);
    /// Scene or flight left: disarm, close the keypad, forget pending changes. The page is kept.
    void reset();

    bool armed(double now) const { return now < armed_until_; }
    double armed_left(double now) const { return armed(now) ? armed_until_ - now : 0; }
    Feedback feedback(const std::string& id, double now) const;
    const Keypad& keypad() const { return keypad_; }
    /// The last refusal ("ALTITUDE: INVALID VALUE") while it is recent, else "".
    std::string notice(double now) const { return now < notice_until_ ? notice_ : ""; }
    /// Something changes with time alone: the display must redraw every frame.
    bool busy(double now) const;

private:
    struct Pending {
        double since = 0;
        std::string target;  ///< the key or action the plugin's reply names
        std::string key;     ///< the report key that confirms it ("" = flash only)
        double expect = 0;
    };
    void send_set(const std::string& id, const MjField& f, double si, double now, MechJebPress& out);
    void send_action(int a, double now, MechJebPress& out);
    void reject(const std::string& id, const std::string& why, double now);

    MjPage page_ = MjPage::Ascent;
    int sheet_ = 0;
    bool home_ = true, opened_ = false;
    Keypad keypad_;
    double armed_until_ = -1;
    std::map<std::string, Pending> pending_;
    std::map<std::string, double> rejected_;
    uint32_t reply_seen_ = 0;
    std::string notice_;
    double notice_until_ = -1;
};

}  // namespace ksphmi
