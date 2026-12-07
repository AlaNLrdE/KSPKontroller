// ksptui commands and interactive state (docs/tui.rst "Commands"): the ':' command line (parsing, completion,
// history), the STAGE / ABORT guard (D3), the command gate, the per-scene keys and the state the phase 2 scenes draw
// (ORBIT view and zoom, MAP camera, MECHJEB form, CONTRACTS selection).
//
// Game commands go through the HMI's own logic: COCKPIT controls through CockpitInput (cockpitinput.hpp), MechJeb
// settings and actions through MechJebInput (mechjebinput.hpp), and every Command leaves through the same
// Source::command queue as ksphmi's. Nothing is sent unless the gate allows it ([tui] commands, a fresh
// flight snapshot); every send and every refusal is logged. No terminal here: the tests drive it directly.
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "camerafeed.hpp"
#include "cockpitinput.hpp"
#include "mapview.hpp"
#include "mechjebinput.hpp"
#include "model.hpp"
#include "tui_input.hpp"

namespace ksphmi::tui {

/// The STAGE / ABORT guard: LOCKED until armed by holding F12 for HOLD seconds (terminals that report key releases,
/// kitty keyboard protocol) or by typing the word STAGE / ABORT in capitals on the command line; the arm lasts
/// WINDOW seconds and one guarded command uses it.
class Guard {
public:
    static constexpr double HOLD = 1.0, WINDOW = 5.0;
    void hold_start(double now);
    void hold_end();
    /// Advance the hold; true when this call armed the guard.
    bool tick(double now);
    void arm(double now) { until_ = now + WINDOW, since_ = -1; }
    void disarm() { until_ = -1, since_ = -1; }
    bool armed(double now) const { return now < until_; }
    /// Seconds left in the arm window (0 when not armed).
    double left(double now) const { return armed(now) ? until_ - now : 0; }
    /// How far the F12 hold is (0..1) while F12 is down; nothing otherwise.
    std::optional<double> holding(double now) const;
    /// Use the arm for one guarded command: true (and disarmed) when it was armed.
    bool consume(double now);

private:
    double since_ = -1, until_ = -1;
};

/// Why no game command can be sent now ("" = they can): [tui] commands off, no game link or not in flight,
/// stale telemetry, a kerbal on EVA.
std::string gate_refusal(const Snapshot* s, bool shortcuts, double now);

struct Message {
    enum Level { Info, Ok, Warn, Error };
    std::string text;
    Level level = Info;
};

/// A command line split into its verb (lower case) and arguments; `raw_verb` keeps the typed case (STAGE / ABORT in
/// capitals arm the guard).
struct ParsedCommand {
    std::string verb, raw_verb;
    std::vector<std::string> args;
};
ParsedCommand parse_command(const std::string& line);
/// Whole-line completions of a partial line (verbs, then their first argument), sorted, without duplicates.
std::vector<std::string> complete_command(const std::string& line);
/// One line per command for ":help".
const std::vector<std::string>& command_help();

/// The ':' line: text and cursor, history (oldest first, Up / Down), Tab completion cycling through candidates.
class CommandLine {
public:
    bool is_open() const { return open_; }
    void open() { open_ = true, text_.clear(), cursor_ = 0, hist_ = -1, cands_.clear(); }
    void close() { open_ = false, cands_.clear(); }
    const std::string& text() const { return text_; }
    int cursor() const { return cursor_; }
    const std::vector<std::string>& history() const { return history_; }
    void insert(char32_t c);
    void backspace();
    void left() { cursor_ = std::max(0, cursor_ - 1); }
    void right();
    void clear() { text_.clear(), cursor_ = 0, cands_.clear(); }
    void up();
    void down();
    void tab();
    /// Enter: the line (kept in the history unless empty or a repeat) and the line closed.
    std::string accept();
    void set(const std::string& text);

private:
    bool open_ = false;
    std::string text_;
    int cursor_ = 0;  ///< in code points
    std::vector<std::string> history_;
    int hist_ = -1;
    std::vector<std::string> cands_;
    size_t cand_ = 0;
};

/// Rails time warp multipliers by warp index (KSP's 1x 5x 10x 50x 100x 1Kx 10Kx 100Kx).
inline constexpr int WARP_RATES[8] = {1, 5, 10, 50, 100, 1000, 10000, 100000};
/// The rails index of a multiplier (nearest on a log scale; physics warp 2-4x reads as index 0).
int warp_index(double rate);

enum class OrbitView { Inertial, Side, System };

/// One row of a MECHJEB module page as a form.
struct MjRow {
    enum Kind { Arm, Flag, Number, Choice, Path, Action, Readout };
    Kind kind = Readout;
    std::string key;  ///< report key (Flag, Number, Choice, Readout) or action name (Action)
    int index = 0;    ///< Action: mj_actions() index
    std::string label;
};
/// The page's rows: ARM first when an action needs it, then the settings the report has (a key the installed
/// MechJeb lacks is left out), then the actions. Ascent Guidance shows only the current path's settings.
std::vector<MjRow> mj_rows(MjPage page, const MechJebReport* r);
/// The choices of a Choice row's key (maneuver.operation, maneuver.time_ref, smartass.target), or null.
const std::vector<MjChoice>* mj_row_choices(const std::string& key);

/// Everything the interactive scenes show besides the Snapshot.
struct Ui {
    bool shortcuts = false;        ///< [tui] commands
    bool kitty_keys = false;       ///< the terminal reports key releases: F12 can be held
    Guard guard;
    CommandLine cmd;
    std::vector<std::pair<std::string, Message>> log;  ///< the last command lines and their results (newest last)
    Message status;
    double status_until = -1;
    // ORBIT
    OrbitView orbit_view = OrbitView::Inertial;
    double orbit_zoom = 1, pan_x = 0, pan_y = 0;
    // MAP
    MapControl map;
    std::optional<MapPose> map_pose;
    bool map_following = false;  ///< the pose is KSP's map camera (FOLLOW GAME); else the fitted / free view
    double map_t = 0;      ///< game time the pose and the picture are for
    int map_body = -1;     ///< selected row of the body tree (-1: the vessel's body)
    std::shared_ptr<const BodyLooks> looks;  ///< the bodies' looks held from the source (no game art in the repo)
    // COCKPIT, MECHJEB
    CockpitInput cockpit;
    MechJebInput mj;
    int mj_row = 0;
    bool mj_list = true;  ///< the module list has the keyboard (else the page's rows)
    // CONTRACTS, CAMERAS
    int contract = 0;
    std::shared_ptr<const CameraFeedState> cameras;
    int camera_step = 0;   ///< cameras to move on (":camera next" / prev, the arrows), taken by the program
    int camera_pick = -1;  ///< a camera index to show (":camera N", a click), taken by the program
};

/// MAP's own view when it does not follow KSP's camera: around `body` (null: the active vessel's, or the target's
/// with `target`), looking down on the vessel's orbit plane, far enough that the body and that orbit fill the panel;
/// `yaw` / `pitch` (MapControl's, turned by the keys) and `zoom` move it.
std::optional<MapPose> map_fit_pose(const MapReport& r, double t, const MapBody* body, bool target, double yaw,
                                    double pitch, double zoom);
/// The body tree MAP lists: (name, depth) in the report's order, the Sun first, each body's moons under it.
std::vector<std::pair<std::string, int>> map_body_tree(const MapReport& r);

class Controller {
public:
    explicit Controller(bool shortcuts = false);
    Ui& ui() { return ui_; }
    const Ui& ui() const { return ui_; }

    /// Run one command line (typed, or the action of a click / key); `origin` names it in the log.
    Message execute(const std::string& line, const Snapshot* s, double now, const std::string& origin = "cmd");
    /// A key for the command line, the guard (F12) or the scene; `scene` may change (":scene"). False when not used.
    bool key(const InputEvent& e, int& scene, const Snapshot* s, double now);
    /// Every frame: the guard's hold, the confirmations of CockpitInput / MechJebInput, the MAP camera pose.
    void update(const Snapshot* s, int scene, double now);
    /// The scene changed: whatever was armed or opened in COCKPIT / MECHJEB is dropped (as ksphmi does).
    void scene_changed(double now);
    /// The game commands to send now (gated and logged already), oldest first.
    std::vector<Command> take();
    /// The scene a ":scene" line asked for, once.
    std::optional<int> take_scene();
    /// Show `m` on the status line for a few seconds.
    void say(const Message& m, double now);

private:
    /// Gate, log and queue; false (with `why` set) when refused.
    bool send(const std::vector<Command>& cmds, const Snapshot* s, double now, const std::string& origin, Message* why);
    Message cockpit(Ctl c, const Snapshot* s, double now, const std::string& origin, const std::string& done);
    Message mechjeb(const MjControl& c, const Snapshot* s, double now, const std::string& origin, bool sends);
    Message guarded(bool abort, const Snapshot* s, double now, const std::string& origin);
    bool mj_key(const InputEvent& e, const Snapshot* s, double now);
    Ui ui_;
    std::vector<Command> out_;
    std::optional<int> scene_;
};

}  // namespace ksphmi::tui
