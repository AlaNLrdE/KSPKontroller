// Editor ship report from the KSPHMI kRPC service (KSPSerialIO.Hmi.dll, docs/hmi.rst "VAB ship report").
//
// Text format version 1, one "key=value" group per line, groups separated by single spaces:
//   v=1 rev=57 facility=vab name=Kerbal%20X sit=kerbin_asl
//   mass=18.40 dry=6.10 cost=23400 funds=41200 parts=42 crew=1 seats=3 size=11.2,3.8 engines=5
//   st=2,1720,1960,1.63,48,engines:3,clamps:1        (stage, dv, dv vacuum, TWR, burn s, events fired)
//   dv=pending                                        (instead of st= lines while KSP computes delta-v)
//   kasl=2:1720,1:1890,0:1210                         (stage:dv at Kerbin sea level, whatever the app shows;
//                                                      plugin 0.19.4.1+, optional: older plugins do not send it)
//   chk=control:ok,power:warn:no_generator,chute:bad:no_chute   (phase 2, plugin 0.19.40.0+: KSP's own Engineer's
//                                                      Report tests, key:ok|warn|bad[:reason]; docs/hmi.rst)
//   lim=parts:42/255,mass:18.40/140,height:11.2/70,width:3.8/43,cost:23400/41200   (phase 2: used/limit, limit -1 =
//                                                      none; no lim= line in sandbox, no cost outside career)
// Text values are percent-encoded UTF-8; "nan" is an unknown number; funds is absent outside career games.
// Unknown keys and line kinds are ignored (phase 3 adds bal= and sph=); any other version is rejected.
#pragma once

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <utility>

namespace ksphmi {

constexpr int SHIP_REPORT_VERSION = 1;

struct StageEvent {
    std::string kind;  ///< engines, decouplers, chutes, clamps, fairings (others are shown as sent)
    int count = 0;
};

struct StageReport {
    int stage = 0;
    double delta_v = 0, delta_v_vac = 0;  ///< m/s, in the report's situation and in vacuum (NaN = unknown)
    double twr = 0, burn = 0;             ///< in the report's situation; seconds
    std::vector<StageEvent> events;
    /// m/s at Kerbin sea level from the kasl= line, independent of the app's situation; NaN = not reported
    double delta_v_kerbin_asl = std::numeric_limits<double>::quiet_NaN();
    struct Item { std::string kind, name; int count = 0; };
    std::vector<Item> items;
};

struct EditorAction { std::string group, part, name; };
struct EditorSeat { std::string part_id, part, name, role; int seat = 0, level = 0; };
struct EditorInventory {
    std::string key, part;
    int slots = 0;
    std::optional<double> mass, mass_capacity, volume, volume_capacity;
};
struct EditorCargo { std::string inventory, name; int slot = 0, quantity = 0; std::optional<double> mass, volume; };

/// The level of one pre-launch check (docs/hmi.rst "Pre-launch checklist"). Unknown: not judged yet (delta-v pending,
/// or no stage with thrust for the TWR checks).
enum class CheckLevel { Unknown, Ok, Warn, Bad };

/// One result of a chk= line: the check ("power"), its level and KSP's reason code ("no_generator", "" for none).
struct ShipCheck {
    std::string key;
    CheckLevel level = CheckLevel::Ok;
    std::string reason;
};

/// One pair of a lim= line: "parts" 42 of 255. A negative limit means none (a fully upgraded building); cost is
/// compared with the funds.
struct ShipLimit {
    std::string key;
    double used = 0, limit = -1;
    bool none() const { return limit < 0; }
    bool over() const { return limit >= 0 && used > limit; }
};

struct ShipReport {
    uint32_t revision = 0;
    std::string facility, name;  ///< decoded
    std::string situation;       ///< "<body>_<asl|alt|vac>", decoded
    std::optional<double> mass, dry, cost, funds, height, width;  ///< t, t, funds, funds, m, m
    std::optional<int> parts, crew, seats, engines;
    bool delta_v_pending = false;
    std::vector<StageReport> stages;  ///< firing order (highest stage number first)
    bool has_kerbin_asl = false;      ///< a kasl= line was present
    bool has_editor = false;
    std::string editor_mode = "construction", selected_group;
    std::vector<EditorAction> actions;
    std::vector<EditorSeat> manifest;
    std::vector<EditorInventory> inventories;
    std::vector<EditorCargo> cargo;
    bool has_checks = false;  ///< a chk= line was present (plugin 0.19.40.0+)
    std::vector<ShipCheck> checks;
    bool has_limits = false;  ///< a lim= line was present (career and science games)
    std::vector<ShipLimit> limits;

    /// The lim= pair of `key` ("parts", "mass", "height", "width", "cost"), or null.
    const ShipLimit* limit(const std::string& key) const;
    /// Sum of the finite stage delta-v, in the situation and in vacuum (0 without stages).
    double total_delta_v() const;
    double total_delta_v_vac() const;
    /// "KERBIN · SEA LEVEL" (ALTITUDE, VACUUM); the raw text when it has no known suffix.
    std::string situation_label() const;
    /// The situation's body ("kerbin") and mode ("asl", "alt", "vac"); both "" when it has no known suffix.
    std::string situation_body() const;
    std::string situation_mode() const;
    /// No parts (the editor after New): KSP never computes delta-v for it, so dv=pending would stay forever.
    bool empty_craft() const { return parts && *parts == 0; }
};

/// A mission the VAB report compares the ship's delta-v with: config key ("mun_landing") and m/s from the pad.
struct Destination {
    std::string key;
    double delta_v = 0;
};

/// Delta-v the destinations are judged with ([vab] atmosphere_dv, docs/hmi.rst "Mission delta-v"): stages in
/// firing order count at Kerbin sea level while the ascent delta-v before them is below atmosphere_dv, and in
/// vacuum after that. KSP's own total (ShipReport::total_delta_v) stays in the app's situation.
struct MissionDeltaV {
    double total = 0;
    std::vector<double> per_stage;  ///< contribution of each entry of ShipReport::stages (0 without delta-v)
    /// The ascent figures are Kerbin sea level (kasl= line, or the app itself on Kerbin sea level); false = the
    /// plugin sent no kasl= line and the app shows another situation, so its values stand in for the ascent.
    bool kerbin_asl = false;
};
MissionDeltaV mission_delta_v(const ShipReport& report, double atmosphere_dv);
/// "ASCENT KERBIN ASL, UPPER STAGES VAC" or, without Kerbin sea-level data,
/// "ASCENT DUNA - VACUUM (NO KERBIN ASL DATA), UPPER STAGES VAC".
std::string mission_basis(const ShipReport& report, const MissionDeltaV& mission);

/// The redundant reachability cue of a VAB destination legend (R-005), beside the approved green / red: nothing
/// while KSP computes delta-v; a check mark (Canvas::check_mark) when the mission delta-v reaches the destination;
/// otherwise the shortfall in whole m/s, the MARGIN figure of that destination: "DUNA ORBIT 5090  -20".
struct ReachMark {
    bool known = false;     ///< false while pending: no cue
    bool reach = false;     ///< mission >= need: the check mark
    std::string shortfall;  ///< "-20" when out of reach (never "-0"), "" otherwise
};
ReachMark reach_mark(double mission, double need, bool pending);

/// The highlighted destination: the body of KSP's delta-v app when it is not Kerbin (its landing for sea level
/// or altitude, its orbit for vacuum, else the other one of that body), otherwise the configured [vab] target.
struct TargetChoice {
    const Destination* destination = nullptr;
    bool from_app = false;  ///< picked from the report's situation, not from config
};
TargetChoice choose_target(const ShipReport* report, const std::vector<Destination>& destinations,
                           const std::string& configured);

/// TWR thresholds of the VAB report ([vab] launch_twr_min, launch_twr_warn, upper_twr_warn in config.toml).
struct TwrLimits {
    double launch_bad = 1.0;   ///< launch stage: red below (cannot leave the pad)
    double launch_warn = 1.2;  ///< launch stage: amber below
    double upper_warn = 0.8;   ///< upper stages: amber below
};

/// None = not judged: a stage without delta-v (no thrust) or with an unknown TWR.
enum class TwrLevel { None, Ok, Warn, Bad };

/// Index in `stages` of the launch stage: the first one in firing order with delta-v; -1 without one.
int launch_stage_index(const ShipReport& report);
/// The level of stage `index` (launch thresholds for the launch stage, upper-stage threshold for later ones).
TwrLevel twr_level(const ShipReport& report, size_t index, const TwrLimits& limits);
/// Worst level of the launch stage, and of all upper stages (apollo LAUNCH TWR / UPPER TWR lamps).
TwrLevel launch_twr_level(const ShipReport& report, const TwrLimits& limits);
TwrLevel upper_twr_level(const ShipReport& report, const TwrLimits& limits);

/// One line of the pre-launch checklist as every skin draws it: "POWER" WARN "NO GENERATOR".
struct ChecklistItem {
    std::string key, label;  ///< "power", "POWER"
    CheckLevel level = CheckLevel::Unknown;
    std::string reason;      ///< upper case, "" when it passes: "NO GENERATOR", "0.42 STAGE 2", "PARTS 73 / 30"
};

/// The pre-launch checklist in a fixed order: CONTROL, CREW, POWER, CHUTE, ANTENNA, STAGING, FUEL (the plugin's
/// chk= line), LAUNCH TWR and UPPER TWR (judged here with the [vab] thresholds, as the stage table) and LIMITS (the
/// lim= line; left out without one, as in sandbox). Empty without a chk= line (an older plugin): the screens keep
/// their phase 1 layout. A check the plugin did not send is left out.
std::vector<ChecklistItem> preflight_checklist(const ShipReport& report, const TwrLimits& limits);
/// Counts of a checklist: "ALL CLEAR", "1 WARNING", "2 WARNINGS  1 FAIL", "CHECKING" while nothing is judged.
std::string checklist_summary(const std::vector<ChecklistItem>& items);
/// The worst level among the items (Unknown when every item is unknown or there are none).
CheckLevel checklist_worst(const std::vector<ChecklistItem>& items);
/// The items that do not pass (Warn or Bad), failures first, in checklist order otherwise: the touch panel's list.
std::vector<ChecklistItem> checklist_problems(const std::vector<ChecklistItem>& items);
/// The limit beside a vehicle figure: "/ 255" for parts, "/ 140 t" for mass, "/ 70 m" for height and width,
/// "/ 41,200" for cost against funds; "" without a limit (none, sandbox, older plugin).
std::string limit_suffix(const ShipReport& report, const std::string& key);
/// Whether the figure of `key` is over its limit (the vehicle value turns red).
bool over_limit(const ShipReport& report, const std::string& key);

/// How long the change readout stays on screen after an edit (docs/hmi.rst "Change readout").
constexpr double SHIP_CHANGE_SECONDS = 10;

/// What the last edit did: the settled report before it and the one after it (docs/hmi.rst "Change readout").
struct ShipChange {
    std::shared_ptr<const ShipReport> before, after;
    double at = 0;  ///< monotonic seconds when `after` was first seen
};

/// Follows the reports a source publishes and keeps the last edit for SHIP_CHANGE_SECONDS. Only settled reports are
/// compared (delta-v known, at least one part): KSP reports dv=pending while it recomputes after an edit, so the
/// edit is measured from the last settled report to the next one, and a new pending report hides the old readout.
/// A report with another name, facility or delta-v app situation (another craft loaded, the app switched to Duna)
/// starts again without a readout, as does no report (scene left) or an empty craft (New). A revision whose figures
/// did not move (crew, action groups, editor page) keeps the readout as it is. Pi only: no plugin change.
class ShipChangeTracker {
public:
    /// The report published now (null outside the editor) and the time; returns the readout to show, or null.
    std::shared_ptr<const ShipChange> update(const std::shared_ptr<const ShipReport>& report, double now);

private:
    std::shared_ptr<const ShipReport> base_;  ///< the last settled report
    std::optional<uint32_t> revision_;        ///< the last revision seen
    std::shared_ptr<const ShipChange> change_;
};

/// Whether a figure of the readout got better, worse, or neither (mass and parts are neither). Bad: worse and now in
/// the red range (a launch TWR under [vab] twr.launch_bad, or no TWR at all: nothing lifts off).
enum class ChangeTone { Neutral, Better, Worse, Bad };
/// One figure of the readout: "MISSION DELTA-V" "+212 m/s" (the screens' own word for it; every skin's face has it).
struct ChangeItem {
    std::string label, value;
    ChangeTone tone = ChangeTone::Neutral;
    std::string brief;  ///< the label where room is short: "DELTA-V", "TWR"
};
/// The figures an edit moved, in a fixed order: mission delta-v (`atmosphere_dv` as for the destinations, better when
/// it grows), launch-stage TWR ("1.41 TO 1.28", better or worse when its [vab] level moves, Bad into the red one), wet
/// mass and part count;
/// a figure that did not move at the precision shown is left out. Empty: nothing the readout follows changed.
std::vector<ChangeItem> change_items(const ShipChange& change, double atmosphere_dv, const TwrLimits& limits);
/// The items on one line for narrow places (terminal): "MISSION DELTA-V +212 m/s  \xC2\xB7  MASS +1.20 t".
std::string change_line(const std::vector<ChangeItem>& items, const char* separator = "  \xC2\xB7  ");

/// Parse a report; nullopt (and `error`) for an empty text, a missing or unknown version, or a malformed known field.
std::optional<ShipReport> parse_ship_report(const std::string& text, std::string* error = nullptr);

/// %XX decoding of a text value; nullopt for a truncated or non-hex escape.
std::optional<std::string> percent_decode(const std::string& s);

/// "mun_landing" -> "MUN LANDING".
std::string destination_label(const std::string& key);

/// What a stage fires, short and upper case: "3 ENG  CLAMP" (a count only above one); "" for nothing.
std::string events_text(const StageReport& stage);

/// Shared data, independently drawn with the existing Classic and Apollo primitives.
struct EditorRow { std::string label, value, detail; bool warning = false; };
struct EditorPage {
    std::string title, left_title, right_title;
    std::vector<std::pair<std::string, std::string>> metrics;
    std::vector<EditorRow> left, right;
};
std::string editor_mode_label(const std::string& mode);
/// The editor header: the building ("SPH" in the Spaceplane Hangar, else "VAB"), the separator and the page
/// ("SPH \xC2\xB7 CONSTRUCTION"). Painters use it instead of a fixed "VAB" (visual QA K1-23, K2-34).
std::string editor_header_label(const std::string& scene, const std::string& mode, const char* separator = " \xC2\xB7 ");
EditorPage editor_page(const ShipReport& report);
struct PageSlice { size_t begin = 0, end = 0, page = 0, pages = 1; };
PageSlice page_slice(size_t count, size_t rows, double received);
std::vector<std::string> stage_detail_lines(const StageReport& stage, size_t characters = 66);

}  // namespace ksphmi
