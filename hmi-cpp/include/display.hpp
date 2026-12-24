// The screens (port of display.py), laid out in units of the screen height so the same code fits the Pi monitor
// (2520x1680, 3:2), a 1920x1080 TV or a development window.
#pragma once

#include <array>
#include <functional>
#include <map>
#include <tuple>
#include <memory>
#include <string>
#include <optional>
#include <vector>

#include "camerascene.hpp"
#include "canvas.hpp"
#include "cockpitinput.hpp"
#include "contractpopup.hpp"
#include "contractscene.hpp"
#include "scansatcontrol.hpp"
#include "scansatscene.hpp"
#include "glancescene.hpp"
#include "labelplace.hpp"
#include "dockingscene.hpp"
#include "mapscene.hpp"
#include "orbitscene.hpp"
#include "vesselscene.hpp"
#include "waitglobe.hpp"
#include "config.hpp"
#include "mechjebinput.hpp"
#include "model.hpp"
#include "navball.hpp"
#include "netinfo.hpp"

namespace ksphmi {

class FacilityInput;  // facilitytouch.hpp

class ApolloSkin;
class GameSkin;
class RetroSkin;
class OrbitArt;

/// Shared right-column layout profiles: ORBIT and VESSEL above the NavBall. The default keeps the classic
/// 34u row; flight_deck selects the approved Apollo half-screen layout and its 33u row.
struct FlightLayout {
    Rect orbit, vessel, navball;
};
/// On the main screen's portrait canvas (main_portrait()) the portrait INSTRUMENTS' ORBIT, VESSEL and NAVBALL.
FlightLayout flight_layout(const Canvas& c, bool flight_deck = false);

/// Outside flight every main-screen screen has a portrait layout too (two displays): the facility screens (the Space
/// Center, each building, the Tracking Station), the VAB / SPH editor and the waiting screens (LINK SEARCH, LINK LOST,
/// NOT IN FLIGHT, the SIMULATOR's LINK SEARCH); none is letterboxed.
bool has_main_portrait_screen(const Snapshot& s);

/// `text` split at its spaces into lines at most `room` pixels wide as `width` measures them (a word wider than
/// `room` keeps a line of its own): the waiting screens' sentences on the main screen's narrow portrait canvas.
std::vector<std::string> wrap_words(const std::string& text, double room,
                                    const std::function<double(const std::string&)>& width);

/// INSTRUMENTS on the main screen's portrait canvas (two displays; docs/hmi.rst "Two displays"): below the skin's
/// header the telemetry tiles across the width, the NavBall across the width (its globe larger than in landscape),
/// then two columns: RESOURCES, NEXT EVENTS and STAGING on the left (as wide as the landscape left column), ORBIT
/// (taller than in landscape, so its plot is larger) above VESSEL on the right. `band` is the free strip between
/// the header and the tiles (Steampunk's scene indicator). Flight-deck skins (Apollo, KSP1, KSP2) share one set,
/// Classic and Steampunk the other (their headers are taller), as flight_layout() does.
struct InstrumentsPortrait {
    Rect band, telemetry, navball, orbit, vessel, resources, events, staging;
};
InstrumentsPortrait instruments_portrait(const Canvas& c, bool flight_deck);
/// The union of two panels (a panel that takes over its neighbour's place: KSP2's or a kerbal's missing STAGING).
inline Rect span(const Rect& a, const Rect& b) {
    const int x = std::min(a.x, b.x), y = std::min(a.y, b.y);
    return Rect(x, y, std::max(a.right(), b.right()) - x, std::max(a.bottom(), b.bottom()) - y);
}

/// INSTRUMENTS has no scene ribbon: a discreet "<  INSTRUMENTS 1/10  >" indicator lets touch and mouse users step to the
/// previous / next flight scene (the same step as Ctrl+- / Ctrl++). Each skin places it where its INSTRUMENTS layout
/// has room (Classic: header centre; Apollo: the header's name plate; Steampunk: above ORBIT / VESSEL; KSP1 / KSP2:
/// the header's left label), and each arrow is a square touch target as tall as the indicator (at least 4.3u, about
/// 9 mm on the Pi's 15" screen).
constexpr float SCENE_INDICATOR_UNITS = 3.2f;
/// The amber "STALE 10s" tag on each panel while telemetry is stale (owner, 2026-12-05: 3.2u, about 16.5 arcmin at 1 m).
constexpr float STALE_TAG_UNITS = 3.2f;
struct SceneIndicator {
    Rect box, prev, next;
};
/// Empty (w = 0: nothing drawn, no arrow to click) on the main screen of two displays (Canvas::main_of_two), whose
/// scene the touch screen picks.
SceneIndicator scene_indicator(const Canvas& c, const std::string& skin);
/// -1 (previous scene) or +1 (next scene) for a click on an arrow, with a 0.4u margin around each arrow.
std::optional<int> scene_indicator_hit(const SceneIndicator& si, double u, int x, int y);
struct SceneIndicatorStyle {
    Color fill, arrow_fill, arrow_ink, ink;
};
/// The indicator's text: the scene's name and its position among the flight scenes the screen shows (Canvas::
/// scene_mask), "INSTRUMENTS 1/10" on one screen (GLANCE made ten, S-031).
std::string scene_indicator_label(const Canvas& c);
/// Draws the indicator: opaque rounded rects, two convex triangles and the label, 3.2u (owner, 2026-12-05), between
/// the arrows; each skin's box is wide enough for it (it would only step down towards 2.6u if a font were wider).
void paint_scene_indicator(Canvas& c, const SceneIndicator& si, const SceneIndicatorStyle& style, const std::string& name);

/// INSTRUMENTS' rows drawn as buttons act like COCKPIT's controls (R-010, owner 2026-12-05): KSP1 / KSP2's SAS RCS
/// ORBIT SURFACE TARGET row and HOLD ... NODE row, the Classic and Apollo SAS mode rows, Steampunk's SAS and SPEED
/// REF jewels. A click sends the same Command as the COCKPIT control `ctl` (CockpitInput::press, the same queue to
/// the telemetry thread); the faces stay lit from the game's reported state only. Each skin draws its buttons at
/// `face`, all derived from flight_layout(); `hit` is the face with its share of the gaps around it.
struct InstrumentButton {
    Ctl ctl;
    Rect face, hit;
};
std::vector<InstrumentButton> instrument_buttons(const Canvas& c, const std::string& skin, bool eva);
/// The face of `ctl` among `buttons` (empty when the skin has no such button).
Rect instrument_face(const std::vector<InstrumentButton>& buttons, Ctl ctl);
/// KSP1 / KSP2 NavBall: where the node windows' top was (removed by S-011); kept for reference layouts.
constexpr double GAME_NODE_WINDOWS_UP = 12.4;

/// Colours of the VESSEL schematic and legend, per skin.
struct VesselStyle {
    Color background, outline, empty, fuel, heat_outline, text;
};

/// Who decides the skin: "the latest request wins" (user, 2026-12-06). A key (Ctrl+1..5, numpad remote) is a request;
/// so is a CHANGE of the context channel's skin field (kspsim's `skin=<name>`), also a change to none ("use the
/// [display] setting"). A context change releases the key's choice; the same context value repeated in every
/// snapshot does not, so a key pressed afterwards holds until the context value changes again. The context value
/// starts as "" (none): an empty first value is only the baseline, a non-empty first one is a change and applies
/// unless a key is pressed after it. The game's plugin never sends the field (always ""), so a key holds for good.
struct SkinChoice {
    std::string key;      ///< the key's skin, "" = none (context, then [display] skin)
    std::string context;  ///< the last context skin field seen, "" = none
    void press(const std::string& name) { key = name; }
    void see_context(const std::string& value) {
        if (value == context) return;
        context = value;
        key.clear();
    }
};

class Display {
public:
    Display(const Config& cfg, Canvas& canvas);
    ~Display();
    Display(const Display&) = delete;
    Display& operator=(const Display&) = delete;

    /// One frame (without presenting it). With the layer cache on, it is drawn into the cached layer (a render
    /// target) and copied to the screen, and the pixels under the NavBall globe are kept for animate().
    void draw(const Snapshot& snap, double now);
    /// A NavBall-only frame between samples: the cached layer, then the globe square redrawn at the current
    /// smoothed attitude. False (nothing drawn) when there is no layer for it: cache off, or the last draw had no
    /// globe (not in flight, no attitude). Any change of data, skin or screen goes through draw(), which rebuilds
    /// the layer, so the cache cannot go stale.
    bool animate();
    /// Turn the layer cache on or off; it stays off when the renderer has no render targets. Returns the state.
    bool set_layer_cache(bool on);
    bool layer_cache() const { return layer_cache_; }

    void header(const Snapshot& s, double now);
    void waiting(const Snapshot& s, double now);
    void facility(const Snapshot& s);
    /// VAB scene with an editor ship report: delta-v, stages, destinations ([vab] in config.toml) and vehicle.
    void editor_report(const Snapshot& s);
    void vab_report(const Snapshot& s);
    /// Whether the VAB report carries the pre-launch checklist (plugin 0.19.40.0+ sends chk= or lim=): only then do
    /// the skins make room for it, so an older plugin's screen stays as it was (docs/hmi.rst "Pre-launch checklist").
    static bool has_checklist(const Snapshot& s);
    /// The pre-launch checklist inside `area` of canvas `c`, in the skin's inks and current typeface: the summary
    /// ("2 WARNINGS  1 FAIL") on the first line, then one chip per check (label; OK, or the reason, in the level's
    /// colour) in as many rows as give the largest lettering. `compact`: no summary line (the skin shows it elsewhere).
    void checklist_strip(Canvas& c, const Snapshot& s, const Rect& area, bool compact = false);
    /// The level's colour in the current skin (OK green, WARN amber, FAIL red, unknown the label ink).
    Color check_ink(CheckLevel level) const;
    /// The highlighted destination: from KSP's delta-v app body (choose_target), else the configured [vab] target.
    TargetChoice vab_target(const ShipReport* report) const;
    void flight(const Snapshot& s);
    /// `caption` colours the label: R-008 gives APOAPSIS / PERIAPSIS their green / cyan identity there, so the
    /// value's colour is left to caution and warning.
    void tile(const Rect& rect, const std::string& label, const std::string& value, Color color,
              const std::string& note = "", std::optional<Color> caption = std::nullopt);
    void resources(const Rect& rect, const Snapshot& s);
    /// One resource dial centred on (cx, cy); `room` is the caption width available in its cell.
    void gauge(const Resource& resource, const std::string& label, double cx, double cy, double radius, double room,
               float label_units);
    void staging(const Rect& rect, const Snapshot& s);
    /// ORBIT panel; its contents are clipped to the plot area and the caller's clip is restored.
    void orbit(const Rect& rect, const Snapshot& s);
    /// VESSEL panel (classic skin): frame, title, REAL / WIRE / FUEL / HEAT / STATE buttons and the drawing.
    void vessel(const Rect& rect, const Snapshot& s);
    /// The drawing inside `area`, clipped to it (the caller's clip is restored): the spinning wireframe in the
    /// chosen mode with its legend on black (Snapshot::vessel_wire), else the older shaded side view (fuel or heat,
    /// parts farthest first; plugins before 0.19.10.0 and KSP 2 Redux), or a kerbal's card on EVA.
    void vessel_contents(const Rect& area, const Snapshot& s, const VesselStyle& style);
    /// The wireframe or, with `model` of the same revision, the 3D view chosen and allowed (vessel_3d), and the legend
    /// (vessel_contents with a wireframe).
    void vessel_wire(const Rect& area, const VesselWire& wire, const std::shared_ptr<const VesselModel>& model = nullptr);
    /// The 3D view: `allowed` (a GPU renderer, or [display] vessel_3d = "on"); `chosen` (3D or WIRE for the data modes
    /// FUEL / HEAT / STATE: Ctrl+7, numpad Enter or the VESSEL scene's 3D button; REAL is always 3D, WIRE always
    /// lines). The wireframe stays the fallback (older plugin, software renderer, failed upload).
    void set_vessel_3d_allowed(bool allowed) { model_allowed_ = allowed; }
    bool vessel_3d_allowed() const { return model_allowed_; }
    void set_vessel_view_3d(bool chosen) { model_chosen_ = chosen; }
    /// The 3D view's hidden surfaces: a CPU z-buffer (true, default) or the painter's sort (false, the fallback).
    /// Set before the first model is built (the z-buffer keeps the atlas on the CPU).
    void set_vessel_depth_buffer(bool on) {
        if (on != model_zbuffer_) model_built_ = nullptr;  // build the model again (atlas kept or not)
        model_zbuffer_ = on;
    }
    bool vessel_depth_buffer() const { return model_zbuffer_; }
    /// Depth-buffered renders on their own thread (default) or within draw() (render tests: deterministic).
    void set_vessel_render_thread(bool threaded) { model_renderer_ = std::make_unique<ModelRenderer>(threaded), model_shown_ = false; }
    bool vessel_view_3d() const { return model_chosen_; }
    /// The 3D button's lamp for `s`: nullopt (dark) in REAL and WIRE or when no 3D view can be shown (no model, not
    /// allowed), else the choice (lit: 3D, dark: wireframe).
    std::optional<bool> vessel_view_lamp(const Snapshot& s) const;
    /// Whether the last VESSEL drawing was the 3D model, and its last frame (tests, bench).
    bool vessel_model_drawn() const { return model_drawn_; }
    /// The last projected frame: the render thread's when depth-buffered (read it only while that thread is idle).
    const ModelFrame& vessel_model_frame() const { return model_target_stream_ ? model_renderer_->frame() : model_frame_; }
    int vessel_model_projections() const { return model_projections_; }
    /// The 3D view's renders (projection + geometry into its cached texture) since the last call, for the perf line.
    struct ModelStats {
        int renders = 0;
        double project_ms = 0, render_ms = 0;  ///< totals
    };
    ModelStats take_vessel_model_stats() {
        const ModelStats s = model_stats_;
        model_stats_ = {};
        return s;
    }
    /// Lines in the last wireframe raster and how many times it was drawn (tests, bench).
    size_t vessel_wire_lines() const { return wire_lines_; }
    int vessel_wire_rasters() const { return wire_rasters_; }
    /// Rows of the four mode buttons inside `r` (equal cells, `gap` apart): the panels' button layout.
    static std::array<Rect, VESSEL_MODES> vessel_mode_cells(const Rect& r, double gap);
    /// A kerbal on EVA (vessel_contents draws it instead of the side view): name, trait and experience level.
    /// A convex part outline (screen pixels) filled with `base` shaded like a vertical cylinder, `dim` < 1 farther.
    void shaded(const std::vector<Point2>& polygon, Color base, double dim);
    void kerbal_card(const Rect& area, const Snapshot& s, const VesselStyle& style);
    /// What the VESSEL drawing colours parts by; Ctrl+0 / numpad 0 step through the modes.
    VesselMode vessel_mode() const { return vessel_mode_; }
    void set_vessel_mode(VesselMode m) { vessel_mode_ = m; }
    bool vessel_heat() const { return vessel_mode_ == VesselMode::Heat; }
    /// Spin angle for the wireframe (degrees, the engine cones' pulse held too); unset = VESSEL_SPIN_DEG_PER_S times
    /// the frame's time (tests hold it).
    void hold_vessel_spin(std::optional<double> degrees) { spin_hold_ = degrees; }

    /// The flight scene: the instruments or the cockpit panel (Ctrl+"+" / Ctrl+"-", or a click on its tab).
    FlightScene flight_scene() const { return flight_scene_; }
    void set_flight_scene(FlightScene s) { flight_scene_ = s; }
    /// True when `s` is drawn as the cockpit panel (in flight with that scene chosen).
    bool cockpit_scene(const Snapshot& s) const { return s.state == State::Flight && flight_scene_ == FlightScene::Cockpit; }
    /// The click state the panel shows (armed, open guards, feedback); owned by the caller, may be null.
    void set_cockpit_input(const CockpitInput* input) { cockpit_input_ = input; }
    const CockpitInput* cockpit_input() const { return cockpit_input_; }
    /// The touch screen's panel outside flight (facilitytouch.hpp): its presses, owned by the caller, may be null.
    void set_facility_input(const FacilityInput* input) { facility_input_ = input; }
    const FacilityInput* facility_input() const { return facility_input_; }
    /// Whether the last draw() showed the cockpit panel: only then do clicks hit its controls.
    bool cockpit_shown() const { return cockpit_shown_; }
    /// The panel control under canvas pixel (x, y) of the last frame, if the panel was shown.
    std::optional<Ctl> cockpit_hit(int x, int y) const;
    /// Classic skin's cockpit panel (header, then the shared composition with the Classic materials).
    void cockpit(const Snapshot& s, double now);

    /// True when `s` is drawn as the MechJeb scene (in flight with that scene chosen).
    bool mechjeb_scene(const Snapshot& s) const { return s.state == State::Flight && flight_scene_ == FlightScene::MechJeb; }
    /// The MechJeb scene's page, arming, feedback and keypad; owned by the caller, may be null (the menu).
    void set_mechjeb_input(const MechJebInput* input) { mechjeb_input_ = input; }
    const MechJebInput* mechjeb_input() const { return mechjeb_input_; }
    /// Whether the last draw() showed the MechJeb scene: only then do clicks hit its controls.
    bool mechjeb_shown() const { return mechjeb_shown_; }
    /// The MechJeb control under canvas pixel (x, y) of the last frame, if the scene was shown.
    std::optional<MjControl> mechjeb_hit(int x, int y) const;
    /// Classic skin's MechJeb scene.
    void mechjeb(const Snapshot& s, double now);

    /// True when `s` is drawn as the ORBIT scene (in flight with that scene chosen).
    bool orbit_scene(const Snapshot& s) const { return s.state == State::Flight && flight_scene_ == FlightScene::Orbit; }
    /// Whether the last draw() showed the ORBIT scene: only then do clicks hit its tabs and buttons.
    bool orbit_scene_shown() const { return orbit_scene_shown_; }
    /// The ORBIT scene's tab or button under canvas pixel (x, y) of the last frame, if the scene was shown.
    std::optional<OrbitHit> orbit_hit(int x, int y) const;
    /// INSTRUMENTS' left-column panels that have a title row (RESOURCES, STAGING, ...): each skin reports them from its
    /// live pass every frame, and stale data puts a STALE tag on each, as on ORBIT / VESSEL / NAVBALL.
    void left_panel(const Rect& r) { left_panels_.push_back(r); }
    const std::vector<Rect>& left_panels() const { return left_panels_; }
    /// INSTRUMENTS' scene indicator: -1 / +1 for a click on its previous / next arrow (scene_indicator()).
    std::optional<int> scene_step_hit(int x, int y) const;
    /// The flight scene whose ribbon tab's click area (ribbon_tab_hits()) holds (x, y), if the last frame showed a
    /// scene with the ribbon (every flight scene but INSTRUMENTS).
    std::optional<FlightScene> ribbon_tab_hit(int x, int y) const;
    /// INSTRUMENTS' button rows (instrument_buttons()): the COCKPIT control a click there presses, if the last frame
    /// showed INSTRUMENTS.
    std::optional<Ctl> instruments_hit(int x, int y) const;
    /// Classic skin's ORBIT scene.
    void orbit_scene_classic(const Snapshot& s);

    /// True when `s` is drawn as the DOCKING scene (in flight with that scene chosen).
    bool docking_scene(const Snapshot& s) const { return s.state == State::Flight && flight_scene_ == FlightScene::Docking; }
    /// Whether the last draw() showed the DOCKING scene: only then do clicks hit its tabs.
    bool docking_shown() const { return docking_shown_; }
    /// The DOCKING scene's tab under canvas pixel (x, y) of the last frame, if it was shown.
    std::optional<DockingHit> docking_hit(int x, int y) const;
    /// Classic skin's DOCKING scene.
    void docking_classic(const Snapshot& s);

    /// True when `s` is drawn as the VESSEL scene (in flight with that scene chosen).
    bool vessel_scene(const Snapshot& s) const { return s.state == State::Flight && flight_scene_ == FlightScene::Vessel; }
    /// Whether the last draw() showed the VESSEL scene: only then do clicks hit its tabs and buttons.
    bool vessel_scene_shown() const { return vessel_scene_shown_; }
    /// The VESSEL scene's tab or FUEL / HEAT button under canvas pixel (x, y) of the last frame, if it was shown.
    std::optional<VesselHit> vessel_hit(int x, int y) const;
    /// Classic skin's VESSEL scene.
    void vessel_scene_classic(const Snapshot& s);

    /// True when `s` is drawn as the CONTRACTS scene (in flight with that scene chosen).
    bool contracts_scene(const Snapshot& s) const { return s.state == State::Flight && flight_scene_ == FlightScene::Contracts; }
    /// Whether the last draw() showed the CONTRACTS scene: only then do clicks hit its tabs and pages.
    bool contracts_shown() const { return contracts_shown_; }
    /// The CONTRACTS scene's tab or page control under canvas pixel (x, y) of the last frame, if it was shown.
    std::optional<ContractsHit> contracts_hit(int x, int y) const;
    /// Turn the CONTRACTS list one page on (a click); the pages also turn by themselves.
    void next_contracts_page() { ++contracts_page_; }
    void prev_contracts_page() { --contracts_page_; }  ///< the touch sheet's PREV PAGE (D-001)
    int contracts_page() const { return contracts_page_; }
    /// Classic skin's CONTRACTS scene.
    void contracts_classic(const Snapshot& s, double now);
    /// True when `s` is drawn as the SCANSAT scene (in flight with that scene chosen).
    bool scansat_scene(const Snapshot& s) const { return s.state == State::Flight && flight_scene_ == FlightScene::Scansat; }
    /// Whether the last draw() showed the SCANSAT scene: only then do clicks hit its map, keys and list.
    bool scansat_shown() const { return scansat_shown_; }
    /// The SCANSAT scene's tab, key, list row or map point under canvas pixel (x, y) of the last frame, if shown.
    std::optional<ScansatHit> scansat_hit(int x, int y) const;
    /// The scene's state (map type, zoom focus, track, SET TARGET's answer), shared with the other screen and the
    /// touch sheet: main() owns it, as MAP VIEW's MapControl.
    void set_scansat_control(ScansatControl* control) { scansat_control_ = control; }
    ScansatControl& scansat_control() { return scansat_control_ ? *scansat_control_ : own_scansat_control_; }
    const ScansatControl& scansat_control() const { return scansat_control_ ? *scansat_control_ : own_scansat_control_; }
    /// What the skins paint the scene with: notes the vessel's track and the plugin's last answer first.
    ScansatView scansat_view(const Snapshot& s, double now);
    /// SCANsat's picture `map` in `r` (slot 0 the map, 1 the zoom inset): one streaming texture per slot, uploaded
    /// only when the picture changes and freed when the scene is left; shown as SCANsat drew it in every skin (never
    /// dithered: user, 2026-12-12, "similar to how SCANsat map is displayed in game").
    void scansat_image(int slot, const Rect& r, const ScansatMap& map);
    /// Classic skin's SCANSAT scene.
    void scansat_classic(const Snapshot& s, double now);
    /// True when `s` is drawn as the GLANCE scene (style review S-031: in flight with that scene chosen).
    bool glance_scene(const Snapshot& s) const { return s.state == State::Flight && flight_scene_ == FlightScene::Glance; }
    bool glance_shown() const { return glance_shown_; }
    /// The GLANCE scene's ribbon tab under canvas pixel (x, y) of the last frame, if it was shown.
    std::optional<GlanceHit> glance_hit(int x, int y) const;
    /// Classic skin's GLANCE scene.
    void glance_classic(const Snapshot& s, double now);
    /// True when `s` is drawn as the CAMERAS scene (in flight with that scene chosen).
    bool cameras_scene(const Snapshot& s) const { return s.state == State::Flight && flight_scene_ == FlightScene::Cameras; }
    /// Whether the last draw() showed the CAMERAS scene: only then do clicks hit its tabs, buttons and list.
    bool cameras_shown() const { return cameras_shown_; }
    /// The CAMERAS scene's tab, PREV / NEXT or list row under canvas pixel (x, y) of the last frame, if it was shown.
    std::optional<CamerasHit> cameras_hit(int x, int y) const;
    /// The camera feed's state to show (main.cpp sets it every tick; null: no feed).
    void set_cameras(std::shared_ptr<const CameraFeedState> feed) { cameras_ = std::move(feed); }
    const CameraFeedState* cameras() const { return cameras_.get(); }
    /// The feed's newest frame letterboxed into `viewport`: one streaming texture (ARGB8888, the frame's size), updated
    /// only when the frame changes and freed when the scene is left (release_unused).
    void camera_image(const Rect& viewport);
    /// Frames uploaded into the camera texture so far (tests: an unchanged frame is never uploaded again).
    int camera_uploads() const { return camera_uploads_; }
    /// Whether the picture's texture exists (tests: freed when the scene is left).
    bool camera_texture_live() const { return camera_texture_ != nullptr; }
    /// Classic skin's CAMERAS scene.
    void cameras_classic(const Snapshot& s, double now);
    /// True when `s` is drawn as the MAP VIEW scene (in flight with that scene chosen).
    bool map_scene(const Snapshot& s) const { return s.state == State::Flight && flight_scene_ == FlightScene::Map; }
    /// Whether the last draw() showed the MAP VIEW scene: only then do clicks and drags reach it.
    bool map_shown() const { return map_shown_; }
    /// The MAP VIEW scene's tab, view or button under canvas pixel (x, y) of the last frame, if it was shown.
    std::optional<MapHit> map_hit(int x, int y) const;
    /// Classic skin's MAP VIEW scene.
    void map_scene_classic(const Snapshot& s, double now);
    /// The MAP VIEW drawing inside `area` (every skin), with the shared camera; clipped, the caller's clip restored.
    MapFrameInfo map_view(const Rect& area, const Snapshot& s, double now);
    /// The MAP VIEW camera, owned by the caller so it survives screen rebuilds; null uses the Display's own.
    void set_map_control(MapControl* control) { map_control_ = control; }
    MapControl& map_control() { return map_control_ ? *map_control_ : own_map_control_; }
    /// What the last MAP VIEW frame showed (tests, the perf line).
    const MapFrameInfo& last_map() const { return last_map_; }
    /// Contract popups (contractpopup.hpp; user, 2026-12-04): queue the snapshot's new contract events, then draw
    /// the current popup over any flight scene. Every skin calls it last in its frame, with its own painter.
    void contract_popup(Canvas& c, CockpitPainter& p, const Snapshot& s, double now);
    /// Whether canvas pixel (x, y) is on the popup the last frame showed (a click there dismisses it).
    bool popup_hit(int x, int y) const;
    /// Drop the shown popup (the next queued one starts at `now`).
    void dismiss_popup(double now) { popups_.dismiss(now); }
    /// The popup queue, to hand to the Display that replaces this one (a screen rebuilt for a new layout neither
    /// repeats nor drops a popup).
    const ContractPopups& popups() const { return popups_; }
    void set_popups(const ContractPopups& queue) { popups_ = queue; }
    /// A popup is waiting or the last frame showed one: draw every frame in full (a NavBall-only frame would
    /// draw the globe over it, and the frame after the last popup must erase it).
    bool popup_busy() const { return !popups_.empty() || popup_rect_.w > 0; }
    /// Whether this skin uses flight_layout()'s flight-deck profile (Apollo, KSP1, KSP2): where the popup docks.
    bool popup_flight_deck() const;
    /// Whether the last frame drew the spinning VESSEL drawing (wireframe or 3D, not held): it moves between
    /// samples, so the frame loop draws every tick while it shows (both are cached textures between their redraws).
    bool vessel_spinning() const { return vessel_spinning_; }
    /// The art cache key part of the MechJeb scene: page and ascent path.
    std::string mechjeb_key(const Snapshot& s) const;

    Canvas& canvas() { return c_; }
    Navball& navball() { return navball_; }
    /// The game's own icons when the skin draws with them (ksp1 with game art), else null: every other skin, and
    /// ksp1 without the art (older plugin), keeps its drawn icons.
    const GameIcons* game_icons() const { return skin_ == "ksp1" && icons_.ready() ? &icons_ : nullptr; }
    /// Use this art until a snapshot brings the game's (tests, --demo).
    void set_game_art(std::shared_ptr<const GameArt> art) { game_art_ = fixed_game_art_ = std::move(art); }
    int w() const { return c_.w; }
    int h() const { return c_.h; }
    double u() const { return c_.u; }

    /// Layout hooks for tests: every metric tile, and where the live vessel ring was drawn.
    std::function<void(const Rect&)> on_tile_begin, on_tile_end;
    /// Called with the bounding square of every resource dial.
    std::function<void(const std::string&, const Rect&)> on_gauge;
    std::optional<Pt> last_vessel_marker;
    /// Called with every panel / tile of the VAB report (tests: text stays inside, panels do not overlap).
    std::function<void(const std::string&, const Rect&)> on_vab_panel;
    /// Tests: the change readout's slot and box (docs/hmi.rst "Change readout") each time it is drawn.
    std::function<void(const Rect& slot, const Rect& box)> on_ship_change;
    const Config& config() const { return cfg_; }
    /// Where the maneuver node diamond was drawn, and how often the dashed post-burn orbit was rebuilt.
    std::optional<Pt> last_node_marker;
    /// ORBIT draws its own title and INERTIAL caption (the apollo skin paints them on the bezel instead).
    bool panel_titles = true;
    /// The skin drawn now: "classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8" or "bit16". The context reply's skin (simulator) wins over [display] skin.
    const std::string& skin() const { return skin_; }
    static bool known_skin(const std::string& name);
    /// [display] skin = "auto": the game's own look, ksp2 for KSP2 Redux, ksp1 for KSP 1 and before any game answers.
    static std::string auto_skin(const std::string& game) { return game == "ksp2" ? "ksp2" : "ksp1"; }
    /// Switch at once (logged); unknown names are ignored. The next draw re-applies the context or config choice.
    void set_skin(const std::string& name, const char* why = "request");
    /// Skin chosen on the keyboard or the numpad remote (Ctrl+1 classic, Ctrl+2 apollo, Ctrl+3 steampunk, Ctrl+4 ksp1,
    /// Ctrl+5 ksp2, Ctrl+Shift+1..3 the retro ones): wins over the context reply and [display] skin until the context
    /// skin field changes (SkinChoice: the latest request wins). "" returns to those. Unknown names are ignored.
    void choose_skin(const std::string& name);
    /// The keyboard choice and the last context value seen: main.cpp carries them over a rebuild of the display.
    const SkinChoice& skin_choice() const { return choice_; }
    void restore_skin_choice(const SkinChoice& choice) { choice_ = choice; }
    /// Applies the frame's skin request (keyboard or context reply, the latest wins; else [display] skin). draw()
    /// does it first; main.cpp also calls it before keying the touch overlay, so a skin change repaints the chrome
    /// in the same frame. Idempotent for one snapshot.
    void resolve_skin(const Snapshot& snap);
    /// ORBIT's body and apsis labels go through this when set (the apollo skin paints them in its lettering).
    std::function<Rect(const std::string&, float, Color, double, double, Anchor)> orbit_label;
    /// Optional skin override of the shared body material; radius and centre remain the orbital projection's actual geometry.
    std::function<void(double, double, double)> orbit_body;
    /// Scoped green CRT palette for the entire ORBIT projection, including its maneuver and marker primitives.
    bool orbit_crt = false;
    /// The colour of the well ORBIT is drawn in: its pin labels sit on opaque plates of it (skins set theirs).
    Color orbit_well = theme::PANEL;
    Color orbit_ink(Color original) const;
    ApolloSkin* apollo() { return apollo_.get(); }
    ApolloSkin* steampunk() { return steampunk_.get(); }
    /// The retro skin (terminal), once it was drawn.
    RetroSkin* retro_skin() { return retro_.get(); }
    /// [display] crt_effects / glyph_flicker of the retro skins (retroskin.hpp); --screenshot turns the flicker off.
    void set_crt_effects(bool on) { crt_effects_ = on; }
    void set_glyph_flicker(bool on) { glyph_flicker_ = on; }
    /// Changes exactly when the retro skin's glyph flicker changes what is on screen (0 in any other skin): the
    /// frame loop repaints on its change, never every tick for it.
    uint64_t flicker_stamp(double now) const;
    GameSkin* game_skin() { return skin_=="ksp1"?ksp1_.get():skin_=="ksp2"?ksp2_.get():nullptr; }
    int maneuver_builds = 0;
    /// Colours of the target orbit and marker and of the encounter patch in ORBIT; skins set their own (ksp1/ksp2:
    /// the map view's), every skin draws the same KSP-like vector icons.
    struct OrbitStyle {
        Color target{240, 83, 213}, encounter{255, 214, 90};
        /// Planned (post-maneuver) orbit, node, pins and values: violet (S-005); the KSP skins keep KSP's orange.
        Color planned = theme::PLANNED;
        // KSP map view icons (pins with the label inside): the vessel's Ap/Pe, the target's, AN/DN, the two
        // closest approach hourglasses, moons and planets.
        Color apsis{130, 160, 32}, target_apsis{31, 128, 136}, nodes{104, 176, 30};
        Color approach_vessel{232, 112, 36}, approach_target{214, 52, 160}, satellite{150, 162, 180};
    };
    OrbitStyle orbit_style;
    /// Where the target mark, the vessel's closest approach chevron and the SOI entry icon were drawn (tests).
    std::optional<Pt> last_target_marker, last_approach_marker, last_encounter_marker;
    /// The ORBIT scale (pixels per metre) of the last inertial view, after hysteresis and quantisation.
    double last_orbit_scale = 0;
    /// ORBIT view options, shared by the panel and the ORBIT scene: side view (equatorial plane edge-on, north up)
    /// instead of the orbital plane from above (Ctrl+8), and the whole system (moons or planets) instead of the
    /// vessel's orbit (Ctrl+9).
    bool orbit_side = false, orbit_system = false;
    /// The full-screen ORBIT scene: larger labels, times on the tick marks and the full rendezvous block.
    bool orbit_detail = false;
    /// Where the panel's title row is (its right end and vertical centre), set by a skin around orbit() when the
    /// title is its own art: while coming down, "BURN 1:05" and "IMPACT 2:25" go there, right-aligned, on a dark
    /// chip, at `descent_title_units` (3.4u in the panel, 4.5u in the ORBIT scene). Classic computes its own.
    Rect descent_title;
    float descent_title_units = 3.4f;
    /// The panel's own title (text or name plate) in that row: the chips start right of it and shrink to fit the room
    /// left, so the title always stays readable (Steampunk's centred ORBIT plate read "OI" under them, 2026-12-05).
    Rect descent_title_keepout;
    /// The DESCENT countdown chip of the last frame, empty when none was drawn, and the title it kept clear of (tests).
    const Rect& descent_chip() const { return descent_chip_; }
    const Rect& descent_chip_keepout() const { return descent_chip_keepout_; }
    /// The DESCENT view (descent.hpp) of the last ORBIT drawing: set while the vessel comes down, which replaces the
    /// orbit drawing (not the SYSTEM zoom) in the panel and the ORBIT scene; the scene's data column lists it.
    std::optional<Descent> last_descent;
    /// The rect of the last ORBIT drawing, panel or scene (tests).
    Rect last_orbit_rect;
    /// Where the DESCENT view put the vessel, the impact cross and the burn mark (tests).
    std::optional<Pt> last_impact_marker, last_burn_marker;
    /// The DESCENT view drew its ground map (the ORBIT scene, with a located report).
    bool last_descent_map = false;
    /// Percent of the ground map drawn from terrain tiles (-1: no terrain at all), for tests.
    int last_descent_terrain_cover = -1;
    /// Where AN, DN and the Sun glyph were drawn (tests).
    std::optional<Pt> last_an_marker, last_dn_marker, last_sun_marker;

private:
    /// Dashed post-burn orbit in view-plane metres, rebuilt only when the node orbit or the quantised scale change.
    struct ManeuverCache {
        bool valid = false;
        Vec3 position, velocity, axis_x, axis_y;
        double mu = 0, soi = 0, scale = 0, dash = 0;
        int w = 0, h = 0;
        std::vector<std::vector<Point2>> dashes;
        double from = 0, to = 0;
        bool closed = false;
    };
    ManeuverCache maneuver_cache_;
    /// The ORBIT view extent (view-plane metres) held between frames, so optional content does not rescale it
    /// abruptly: it grows at once and shrinks only after the content has filled less than 60 % for 2 s.
    struct ViewFit {
        bool valid = false;
        std::string body;
        double mu = 0;
        Vec3 axis_x, axis_y;
        int w = 0, h = 0;
        double x0 = 0, x1 = 0, y0 = 0, y1 = 0, since = 0;
        bool shrinking = false;
        bool system = false;
    };
    ViewFit view_fit_;
    void encounter_patch(const Encounter& e, const std::function<Pt(const Vec3&)>& point, double scale, double reach,
                         const Rect& rect, bool markers);
    void target_marks(const Snapshot& s, const std::function<Pt(const Vec3&)>& point, double scale, double cx);
    void maneuver_orbit(const Snapshot& s, const Conic& next, const ConicSpan& span, double scale, double reach,
                        double cx, double cy, const Rect& rect, bool markers);

    void orbit_contents(const Rect& rect, const Snapshot& s);
    bool descent_active_ = false;
    void descent_view(const Rect& rect, const Snapshot& s, const Descent& d);
    void descent_title_chips(const Rect& row, const Rect& keepout, const Descent& d);
    void descent_profile(const Rect& area, const Snapshot& s, const Descent& d, bool readouts);
    void descent_map(const Rect& area, const Snapshot& s, const Descent& d);
    /// The ground map around the path, rebuilt only when its window, size, body look or colour mode change.
    SDL_Texture* descent_map_ = nullptr;
    std::string descent_map_key_;
    /// Biome names placed when the map was built (fractions of the map), and its height range, contour step, cover.
    struct MapLabel {
        std::string text;
        float x = 0, y = 0;
    };
    std::vector<MapLabel> descent_map_labels_;
    double descent_map_low_ = 0, descent_map_high_ = 0, descent_map_contour_ = 0;
    int descent_map_cover_ = 0;
    void inertial_orbit(const Rect& rect, const Snapshot& s);
    int apsis_label_width();
    /// KSP's map pin: a label box with a point at `p`. `dir` 0: box above, point down; 1: box right, point left;
    /// 2: box left, point right. Returns the box. `hollow` (a planned orbit's pins): a 0.25u outline in `fill`
    /// around the well colour, the legend in `fill`; otherwise solid with a white legend.
    Rect orbit_pin(Pt p, const std::string& legend, Color fill, int dir, bool hollow = false);
    /// The active vessel's map icon for its kRPC type, centred on `p`.
    void vessel_icon(Pt p, const std::string& type);
    /// A value (and an optional second line) beside a pin box: queued, placed by place_orbit_tags() once every
    /// pin is drawn (first free of right, left, above, below), on an opaque plate of the well colour.
    void pin_value(const Rect& box, double away_from, const std::string& top, const std::string& bottom, Color ink);
    struct OrbitTag {
        Rect anchor;
        std::string top, bottom;
        Color ink;
        float units = 0;  ///< size of the first line, 0: the pin value size
    };
    std::vector<OrbitTag> orbit_tags_;
    void place_orbit_tags();
    std::map<std::string, std::unique_ptr<OrbitArt>> satellite_art_;
    /// The current orbit is only a few pixels across (system zoom): its markers would pile up, only the icon stays.
    bool orbit_tiny_ = false;
    /// Pins and labels already placed in this ORBIT frame: a new label takes the first free side of its anchor.
    LabelPlacer orbit_labels_;
    bool label_free(const Rect& r) const;
    /// Side view: a point on the far side of the body, hidden behind its disc (its markers are not drawn).
    bool behind_body(const OrbitState& state, const Vec3& v, double radius) const;
    Rect orbit_text(const std::string& s, float units, Color color, double x, double y, Anchor a);
    /// Static dial face (chrome bezel, shaded face, scale, E/F, resource icon, odometer window), rendered once
    /// per size, state (live, unknown, absent) and resource at twice the resolution, smoothed down and kept as a
    /// texture.
    SDL_Texture* gauge_face(int radius, int state, const std::string& name);

    struct GaugeLayout {
        Rect rect;
        std::vector<int> names;
        std::vector<std::string> labels;
        double radius = 0;
        std::vector<std::array<double, 4>> cells;  // cx, cy, cell_x, cell_w
        float label_units = 0;
    };
    std::optional<GaugeLayout> gauge_layout_;
    std::map<std::tuple<int, int, std::string>, SDL_Texture*> gauge_faces_;

    void orbit_line(const std::vector<Pt>& points, bool closed, float width, Color color);
    void draw_screen(const Snapshot& snap, double now);
    void draw_scene(const Snapshot& snap, double now);
    void draw_skin(const Snapshot& snap, double now);
    /// Stale flight data: an amber "STALE 10s" tag at the top right of each panel title of the shown scene.
    void stale_tags(const Snapshot& snap, double now);
    /// Snapshot::source_label ("SIMULATOR") as a badge at the top centre, over every skin and scene, so the Pi
    /// screen never passes the simulator off as the game (sourceswitch.hpp).
    void source_badge(const std::string& label, bool flight);
    Rect source_badge_rect_;  ///< where source_badge() drew this frame (empty: none)
    /// The change readout (docs/hmi.rst "Change readout"): what the last edit did to the mission delta-v, launch TWR,
    /// mass and part count, for SHIP_CHANGE_SECONDS after each settled report, in a free part of the skin's header.
    void ship_change_readout(const Snapshot& snap);
    void capture_under_globe(const Rect& square);
    void free_layer();
    bool layer_cache_ = false, layer_valid_ = false;
    SDL_Texture* layer_ = nullptr;  ///< full screen, everything of the last draw()
    SDL_Texture* under_ = nullptr;  ///< what was under the globe square before the globe was drawn
    Rect under_rect_;
    int under_w_ = 0, under_h_ = 0;

    Canvas& c_;
    int day_hours_;
    std::string server_text_;
    NetInfo net_;
    Navball navball_;
    /// The game's own icons (plugin 0.19.23.0, KSPHMIBodies.GameArt), used by the ksp1 skin only; the last art a
    /// snapshot brought is kept (or KSPHMI_GAME_ART=FILE's, for --demo and screenshots).
    GameIcons icons_;
    std::shared_ptr<const GameArt> game_art_;
    /// Art from KSPHMI_GAME_ART / set_game_art (demo, tests): kept across source switches.
    std::shared_ptr<const GameArt> fixed_game_art_;
    /// The telemetry source's art, dropped when the source changes (bodylooks.hpp).
    HeldLooks held_art_;
    Config cfg_;
    std::string config_skin_, skin_;
    SkinChoice choice_;
    VesselMode vessel_mode_ = VesselMode::Real;
    bool vessel_spinning_ = false;
    std::optional<double> spin_hold_;
    double now_ = 0;  ///< the time of the frame being drawn (Display::draw)
    // The wireframe raster, redrawn at most VESSEL_WIRE_HZ times a second (or when its input changes).
    WireRaster wire_raster_;
    SDL_Texture* wire_texture_ = nullptr;
    int wire_tw_ = 0, wire_th_ = 0;
    const VesselWire* wire_drawn_ = nullptr;
    VesselMode wire_mode_ = VesselMode::Real;
    double wire_at_ = -1e9, wire_spin_ = 0;
    size_t wire_lines_ = 0;
    int wire_rasters_ = 0;
    // The 3D view: geometry and atlas built once per model; projected and rendered into model_target_ (plot sized) at
    // most VESSEL_MODEL_HZ times a second, or when the wire, mode, plot or held spin changes; every frame copies it.
    bool model_ready(const std::shared_ptr<const VesselModel>& model);
    void draw_model(const Rect& plot, const VesselWire& wire, double spin, double pulse, double marker);
    bool model_allowed_ = false, model_chosen_ = true, model_drawn_ = false;
    std::shared_ptr<const VesselModel> model_built_;
    bool model_failed_ = false;
    std::shared_ptr<ModelGeometry> model_geometry_;
    SDL_Texture* model_atlas_ = nullptr;
    ModelFrame model_frame_;
    VesselOverlay model_overlay_;
    const VesselWire* model_wire_ = nullptr;
    VesselMode model_mode_ = VesselMode::Real;
    Rect model_plot_;
    double model_at_ = -1e9, model_spin_ = 0;
    int model_projections_ = 0;
    /// Streaming (depth-buffered, model_target_stream_) or a render target (painter's); null when the renderer has
    /// neither: drawn every frame then.
    SDL_Texture* model_target_ = nullptr;
    int model_tw_ = 0, model_th_ = 0;
    bool model_target_failed_ = false, model_stream_failed_ = false, model_target_stream_ = false;
    bool model_zbuffer_ = true;  ///< [display] vessel_depth: "zbuffer" (default) or "painter"
    bool model_shown_ = false;   ///< the streaming texture holds a render of the current model and plot
    std::unique_ptr<ModelRenderer> model_renderer_ = std::make_unique<ModelRenderer>();
    void draw_model_depth_buffered(const Rect& plot, const VesselWire& wire, double spin, double pulse, double marker);
    bool map_drawn_ = false, model_target_used_ = false;  ///< used since the last draw(): else release_unused() frees them
    void release_unused();
    ModelStats model_stats_;
    FlightScene flight_scene_ = FlightScene::Instruments;
    const CockpitInput* cockpit_input_ = nullptr;
    const FacilityInput* facility_input_ = nullptr;
    bool cockpit_shown_ = false;
    const MechJebInput* mechjeb_input_ = nullptr;
    bool mechjeb_shown_ = false;
    bool orbit_scene_shown_ = false;
    bool instruments_shown_ = false, instruments_eva_ = false;
    std::vector<Rect> left_panels_;
    /// Text drawn by the live pass of a stale frame (Canvas::text_log), so a tag can avoid it (Steampunk).
    std::vector<Rect> live_text_;
    /// The DESCENT countdown chip of the last frame (descent_title_chips): a STALE tag steps left of it.
    Rect descent_chip_, descent_chip_keepout_;
    bool contracts_shown_ = false;
    bool glance_shown_ = false;
    bool docking_shown_ = false;
    bool vessel_scene_shown_ = false;
    bool map_shown_ = false;
    bool cameras_shown_ = false;
    bool scansat_shown_ = false;
    ScansatControl* scansat_control_ = nullptr;
    ScansatControl own_scansat_control_;
    std::array<SDL_Texture*, 2> scansat_texture_{};
    std::array<int, 2> scansat_tw_{}, scansat_th_{};
    std::array<std::string, 2> scansat_uploaded_;  ///< the request and hash of the picture each texture holds
    bool scansat_drawn_ = false;  ///< drawn since the last draw(): else release_unused() frees the textures
    /// What the last frame showed, for scansat_hit (the list's rows and the map's framing).
    std::shared_ptr<const ScansatReport> scansat_report_;
    std::shared_ptr<const ScansatMap> scansat_map_;
    double scansat_radius_ = 0;
    std::shared_ptr<const CameraFeedState> cameras_;
    SDL_Texture* camera_texture_ = nullptr;
    int camera_tw_ = 0, camera_th_ = 0, camera_uploads_ = 0;
    std::shared_ptr<const CameraFrame> camera_uploaded_;  ///< held, so a new frame can never reuse its address
    bool camera_drawn_ = false;  ///< drawn since the last draw(): else release_unused() frees the texture
    double camera_failed_at_ = -1e9;
    MapControl* map_control_ = nullptr;
    MapControl own_map_control_;
    std::unique_ptr<MapRenderer> map_renderer_;
    MapFrameInfo last_map_;
    int contracts_page_ = 0;  ///< pages turned by hand in the CONTRACTS scene
    ContractPopups popups_;
    Rect popup_rect_;  ///< where the last frame drew a popup (w = 0: none)
    int mechjeb_path_ = -1;  ///< ascent path of the last MechJeb frame (its layout)
    std::unique_ptr<OrbitArt> orbit_art_;
    WaitingGlobe waiting_globe_;  ///< the waiting screen's planet: the game's cached look only
    std::unique_ptr<OrbitArt> target_art_;  ///< the target body's own cached material
    std::unique_ptr<ApolloSkin> apollo_;
    std::unique_ptr<ApolloSkin> steampunk_;
    std::unique_ptr<GameSkin> ksp1_, ksp2_;
    std::unique_ptr<RetroSkin> retro_;
    bool crt_effects_ = true, glyph_flicker_ = true;
    bool wire_retro_ = false, camera_retro_ = false;
    bool pixels_failed_ = false;             ///< no logical render target: a pixel skin is shown as terminal
    std::vector<uint32_t> retro_pixels_;
};

/// Sets Display::descent_title (and its text size) for one ORBIT drawing and puts the previous values back.
struct DescentTitleScope {
    Display& d;
    Rect previous, previous_keepout;
    float units;
    /// `title`: the panel title's extent in that row (empty when the row has none), which the chips never cover.
    DescentTitleScope(Display& display, const Rect& row, float size = 3.4f, const Rect& title = Rect())
        : d(display), previous(display.descent_title), previous_keepout(display.descent_title_keepout),
          units(display.descent_title_units) {
        d.descent_title = row, d.descent_title_units = size, d.descent_title_keepout = title;
    }
    ~DescentTitleScope() {
        d.descent_title = previous, d.descent_title_units = units, d.descent_title_keepout = previous_keepout;
    }
    DescentTitleScope(const DescentTitleScope&) = delete;
    DescentTitleScope& operator=(const DescentTitleScope&) = delete;
};

}  // namespace ksphmi
