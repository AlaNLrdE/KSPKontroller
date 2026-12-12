// The MAIN SCREEN sheet on the touch screen (D-001, dual-display review 2026-12-05). With two displays the main
// screen has no touch, so the controls each of its scenes draws (VESSEL modes and 3D, MAP VIEW camera, ORBIT views,
// CAMERAS prev / next, CONTRACTS pages, SCANSAT's map keys and zoom) could not be pressed. Tapping the scene name on the control strip opens this
// sheet just above the strip: a CONTROLS tab with large buttons (>= 90 px) for the main screen's current scene, a
// SCENES tab with the picker's rows, and CLOSE. Each button carries the main screen's own hit (MapHit, OrbitHit,
// VesselHit, CamerasHit, ContractsHit, ScansatHit), which main.cpp hands to the same handler a click on the main screen uses.
// MAP VIEW's drag becomes an arrow pad that turns the camera through MapControl::drag; SCANSAT's arrow pad pans its zoom
// inset (ScansatHit::Pan) and PREV / NEXT step through the points of interest in place of pressing the map or the list.
//
// The sheet is modal but short-lived: a press outside it only closes it (no stray cockpit command), picking a scene
// closes it, and it closes by itself after SHEET_IDLE_SECONDS untouched.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "camerascene.hpp"
#include "canvas.hpp"
#include "contractscene.hpp"
#include "dualscreen.hpp"
#include "mapscene.hpp"
#include "orbitscene.hpp"
#include "scansatcontrol.hpp"
#include "touchstatus.hpp"
#include "vesselscene.hpp"
#include "vesselwire.hpp"

namespace ksphmi {

/// Seconds without a press after which the sheet closes by itself.
constexpr double SHEET_IDLE_SECONDS = 10;

/// What the sheet shows: the main screen's scene and the state its lamps repeat (main.cpp fills it).
struct SheetView {
    FlightScene main_scene = FlightScene::Instruments;
    std::vector<FlightScene> scenes;  ///< the main screen's scenes (SCENES tab)
    VesselMode vessel_mode = VesselMode::Real;
    bool vessel_3d = true;         ///< the 3D switch's state (FUEL / HEAT / STATE as the model)
    bool vessel_3d_usable = true;  ///< 3D allowed and a data mode shown: the switch acts
    bool orbit_side = false, orbit_system = false;
    bool map_free = false;
    std::string map_focus = "VESSEL";
    std::vector<std::string> cameras;  ///< camera names in list order (CAMERAS)
    int camera = -1;                   ///< the selected camera, -1 without cameras
    /// SCANSAT (ScansatControl): the lit map type and projection, COLOUR, the overlays, the resource key's legend,
    /// VESSEL (the zoom follows the vessel) and whether the zoom's focus is SCANsat's landing target.
    int scansat_type = 0, scansat_projection = 0;
    bool scansat_colour = true, scansat_resource = false, scansat_track = true, scansat_sites = true,
         scansat_waypoints = true, scansat_vessel = false, scansat_target = false;
    std::string scansat_resource_label = "ORE";
    /// Everything the sheet shows, as one string: the overlay is repainted when it changes.
    std::string key() const;
};

/// What a press on the open sheet does.
struct SheetAction {
    enum Kind {
        None,       ///< inside the sheet, between buttons (or a lamp that does nothing): nothing
        Close,      ///< CLOSE, or a press outside the sheet
        Controls,   ///< the CONTROLS tab
        Scenes,     ///< the SCENES tab
        Pick,       ///< a scene row: the main screen shows `scene`
        Orbit,      ///< `orbit`: as a click on the ORBIT scene's lamp
        Vessel,     ///< `vessel`: a mode button, or View (the 3D switch) when `want_3d` differs from the state
        Map,        ///< `map`: FOLLOW / FREE / FOCUS / RESET / ZOOM
        MapTurn,    ///< the arrow pad: a drag of (dx, dy) steps (-1, 0, 1) on the map
        Camera,     ///< `camera`: PREV / NEXT / Pick
        Contracts,  ///< `contracts`: NextPage / PrevPage
        Scansat,    ///< `scansat`: as the SCANSAT scene's key (type, projection, overlays, PREV / NEXT, zoom, pan)
    } kind = None;
    FlightScene scene = FlightScene::Instruments;
    OrbitHit orbit;
    VesselHit vessel;
    bool want_3d = true;
    MapHit map;
    CamerasHit camera;
    ContractsHit contracts;
    ScansatHit scansat;
    int dx = 0, dy = 0;
};

/// One button of the sheet.
struct SheetButton {
    Box r;
    std::string label;
    bool lit = false;  ///< the state it selects is the current one
    bool dim = false;  ///< shown but has no effect now (the 3D switch in REAL / WIRE)
    int arrow = 0;     ///< the arrow pad: 1 up, 2 down, 3 left, 4 right (drawn, no label)
    SheetAction action;
};

class TouchSheet {
public:
    enum class Tab { Controls, Scenes };

    /// Whether the main screen's scene has controls the sheet offers (DOCKING and GLANCE have none).
    static bool has_controls(FlightScene s);

    /// Open for the main screen's scene `main` at `now`: on CONTROLS when it has any, else on SCENES.
    void open(FlightScene main, double now);
    void close() { open_ = false; }
    bool is_open() const { return open_; }
    Tab tab() const { return tab_; }
    void set_tab(Tab t) { tab_ = t; }
    /// A press at `now` keeps it open SHEET_IDLE_SECONDS more.
    void touched(double now) { touched_at_ = now; }
    bool expired(double now) const { return open_ && now - touched_at_ > SHEET_IDLE_SECONDS; }

    /// Lay out the sheet at the bottom of `area` (the canvas between the status bar and the strip) for `view`.
    void layout(const Box& area, const SheetView& view);
    const Box& area() const { return area_; }
    const Box& panel() const { return panel_; }  ///< the sheet itself (the rest of `area` is dimmed)
    const Box& title() const { return title_; }
    const std::string& title_text() const { return title_text_; }
    const std::string& notice() const { return notice_; }  ///< a line instead of buttons ("NO CAMERAS ...")
    const Box& notice_box() const { return notice_box_; }
    const std::vector<SheetButton>& buttons() const { return buttons_; }

    /// What a press at canvas (x, y) does while open: a button's action, None between buttons inside the sheet,
    /// Close outside it (the strip is not part of the sheet: main.cpp checks the strip first).
    SheetAction hit(int x, int y) const;

private:
    bool open_ = false;
    Tab tab_ = Tab::Controls;
    double touched_at_ = 0;
    Box area_, panel_, title_, notice_box_;
    std::string title_text_, notice_;
    std::vector<SheetButton> buttons_;
};

/// Paint the open sheet over the touch overlay in the skin's chrome (default: Classic's), like the control strip.
void paint_touch_sheet(Canvas& c, const TouchSheet& sheet, const ChromeStyle& style = chrome_style(""));

}  // namespace ksphmi
