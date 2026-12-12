// The HMI keyboard as a remote KSP keyboard: the game's default flight keys, translated into commands the
// telemetry thread sends over kRPC (one-shot presses) and a held-key state (attitude/translation axes, throttle
// ramp). No SDL here: main.cpp maps SDL key codes to Key, so the mapping is unit tested without a display.
#pragma once

#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace ksphmi {

/// The keys the HMI understands. Letters, digits and symbols follow KSP's default flight bindings.
enum class Key {
    Unknown,
    T, R, F, Z, X, G, U, B,                 // SAS, RCS, SAS hold, throttle full / cut, gear, lights, brakes (held)
    M,                                      // map view toggle; Ctrl+M mutes the HMI sounds
    Space, Backspace,                       // stage, abort
    Comma, Period, Slash,                   // time warp down / up / stop
    F5, F9,                                 // quicksave, quickload (held 1 s)
    W, S, A, D, Q, E,                       // pitch down / up, yaw left / right, roll left / right
    H, N, I, K, J, L,                       // translate forward / back, down / up, left / right
    LeftShift, LeftCtrl,                    // throttle up / down (held)
    Digit,                                  // 0-9: action groups; Ctrl+1-5 skins, Ctrl+Shift+1 / 2 / 3 the terminal / bit8 / bit16 skins, Ctrl+0 VESSEL view; Alt+digit SAS modes
    Plus, Minus,                            // Ctrl+"+" / Ctrl+"-": next / previous flight scene
    Enter,                                  // only the MechJeb keypad uses it (SET)
    Escape, Quit,                           // Esc and q close the HMI
};

/// One key press or release, with the modifiers held at that moment.
struct KeyEvent {
    Key key = Key::Unknown;
    int digit = -1;     ///< 0-9 for Key::Digit
    bool ctrl = false;  ///< either Ctrl (Ctrl+1 through Ctrl+5 choose the skin)
    bool alt = false;   ///< either Alt / Option (Alt+digit chooses the SAS mode)
    bool shift = false; ///< either Shift (Ctrl+Shift+1 terminal, Ctrl+Shift+2 bit8, Ctrl+Shift+3 bit16)
    bool keypad = false; ///< a numpad digit (Ctrl + numpad 1-8 choose the skin, KEYPAD_SKINS)
};

/// The skins Ctrl + numpad 1-8 choose, in order (user, 2026-12-11), here and through the plugin's numpad remote
/// (its skin=K, plugin 0.19.39.0). They work with the HMI shortcuts off and with two displays: a skin never reaches
/// the game.
inline constexpr const char* KEYPAD_SKINS[] = {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"};

/// A one-shot game action, sent by the telemetry thread in flight (only ToggleSas / ToggleRcs in the VAB).
struct Command {
    enum Kind {
        ToggleSas, ToggleRcs, Stage, ToggleGear, ToggleLights, SetBrakes, Abort, ActionGroup, SasMode,
        ThrottleFull, ThrottleCut, WarpUp, WarpDown, WarpStop, Quicksave, Quickload, ToggleMap,
        ToggleControl, SpeedMode, DeployChutes, CutChutes,  // cockpit panel controls (cockpitinput.hpp)
        MechJebSet, MechJebAction,  // MechJeb scene (mechjebinput.hpp): KSPHMIFlight.MechJebSet(key, text) / Action(key)
        GoFacility,  // touch screen out of flight (facilitytouch.hpp): KSPHMI/1 GO <nonce> <key>, value 1 = confirm
        SetThrottle,  // ksptui's "throttle N" and its throttle bar: KSPHMIFlight.SetThrottle(value / 100)
        ScansatAction,  // SCANSAT scene (scansatscene.hpp): KSPHMIFlight.ScansatAction(key), "target.set LAT LON" / "target.clear"
    };
    Kind kind;
    /// SetBrakes: 1 on / 0 off; ActionGroup: kRPC group 0-9 (0 = group 10); SasMode: kRPC SASMode; ToggleControl:
    /// an index of CONTROL_PROPERTIES; SpeedMode: kRPC SpeedMode (0 orbit, 1 surface, 2 target); SetThrottle: percent
    /// 0-100
    int value = 0;
    /// Toggles (SAS, RCS, gear, lights, ToggleControl, ActionGroup): -1 flips what the game reports now (one read
    /// and one write, as the keys do); 0 / 1 sets that state in one call (a panel click, which knows the state its
    /// lamp shows).
    int set = -1;
    double queued = 0;  ///< monotonic time it was queued (latency log); not part of the command's identity
    /// MechJebSet: the report key and the SI value text; MechJebAction: the action name in `key`; GoFacility: the
    /// target (space_center, vab, ...); ScansatAction: the command text in `key`.
    std::string key{}, text{};
    bool operator==(const Command& o) const {
        return kind == o.kind && value == o.value && set == o.set && key == o.key && text == o.text;
    }
};

/// "SAS on/off toggle", "stage", ... for the log.
std::string command_name(const Command& c);

/// The kRPC Control properties a ToggleControl command flips, by Command::value.
inline constexpr const char* CONTROL_PROPERTIES[] = {"ReactionWheels", "SolarPanels", "Antennas",
                                                     "Radiators",      "CargoBays",   "Intakes"};
constexpr int CONTROL_PROPERTY_COUNT = 6;

/// Keys held right now, as KSP's FlightInputHandler would apply them: FlightCtrlState signs (W pitch -1, S +1,
/// A yaw -1, D +1, Q roll -1, E +1; L translate X -1, J +1; I translate Y -1, K +1; H translate Z -1, N +1) and a
/// throttle ramp direction (+1 Shift, -1 Ctrl, 0 none).
struct Held {
    float pitch = 0, yaw = 0, roll = 0, x = 0, y = 0, z = 0;
    int throttle = 0;
    bool axes() const { return pitch != 0 || yaw != 0 || roll != 0 || x != 0 || y != 0 || z != 0; }
    bool operator==(const Held& o) const {
        return pitch == o.pitch && yaw == o.yaw && roll == o.roll && x == o.x && y == o.y && z == o.z &&
               throttle == o.throttle;
    }
    bool operator!=(const Held& o) const { return !(*this == o); }
};

/// What a key event asks for: game commands, a skin ("classic" / "apollo"), the VESSEL mode step (Ctrl+0),
/// a flight scene step (Ctrl+"+" = +1, Ctrl+"-" = -1), muting (Ctrl+M) and/or quitting.
struct KeyResult {
    std::vector<Command> commands;
    std::string skin;
    int vessel_mode = 0;               ///< Ctrl+0 / numpad 0: steps through REAL, WIRE, FUEL, HEAT, STATE
    int vessel_real = 0;               ///< Ctrl+"." / numpad ".": presses of "REAL, again: the mode before"
    std::optional<int> vessel_pick;    ///< a click on a VESSEL mode button: that VesselMode
    bool vessel_view = false;          ///< Ctrl+7, numpad Enter or the VESSEL scene's 3D button: 3D <-> wireframe (data modes)
    bool orbit_side = false, orbit_system = false;  ///< Ctrl+8 / Ctrl+9: toggle ORBIT's side view / system zoom
    bool map_follow = false;  ///< Ctrl+6: MAP VIEW's FOLLOW GAME / FREE camera
    int map_focus = 0;        ///< Ctrl+7: steps MAP VIEW's focus (vessel, body, target)
    int camera_back = 0;      ///< numpad 6 presses beyond the first one on CAMERAS (each one steps a camera back)
    int flight_scene = 0;
    bool toggle_mute = false;  ///< Ctrl+M: the HMI's cockpit sounds on / off (consumed, never sent to KSP)
    bool quit = false;
};

class Keyboard {
public:
    /// `hmi_shortcuts`: the HMI's own Ctrl chords (Ctrl+digit, Ctrl+".", Ctrl+M, Ctrl+"+" / Ctrl+"-"). Off ([input]
    /// hmi_shortcuts = false, the default, and always with two displays) they do nothing: no HMI action and nothing
    /// sent to KSP, and the Ctrl press still never ramps the throttle. KSP's flight keys work either way.
    explicit Keyboard(bool hmi_shortcuts = false) : shortcuts_(hmi_shortcuts) {}
    bool hmi_shortcuts() const { return shortcuts_; }

    /// Ctrl starts the throttle-down ramp only after this long, so Ctrl+1 through Ctrl+5 never move the throttle.
    static constexpr double CTRL_RAMP_DELAY = 0.25;
    /// F9 must be held this long before the quickload is sent (KSP also asks for a held F9).
    static constexpr double QUICKLOAD_HOLD = 1.0;

    KeyResult down(const KeyEvent& e, double now);
    KeyResult up(const KeyEvent& e, double now);
    /// Time-driven actions (the held F9 quickload); call once per frame.
    KeyResult tick(double now);
    /// The held-key state at `now`.
    Held held(double now) const;
    /// Forget every held key (the window lost focus: no key-up events will follow). Brakes held on B are released.
    KeyResult release_all();

private:
    bool shortcuts_;
    std::set<Key> down_;
    double ctrl_since_ = -1;
    bool ctrl_used_ = false;  ///< a Ctrl+digit, Ctrl+M or Ctrl+"+"/"-" chord: this Ctrl press never ramps the throttle
    double f9_since_ = -1;
    bool f9_fired_ = false;
};

}  // namespace ksphmi
