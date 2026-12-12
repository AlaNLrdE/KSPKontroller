// Shared instrument renderer: "steampunk" uses a scoped brass palette and engraved figures.
// The "apollo" skin delegates flight to FlightDeck (proposal A materials / proposal B NavBall), and shares
// the facility/editor composition below with steampunk.
//
// Grey panel with white painted labels and group lines, recessed wells, screws, seven-segment readouts
// (segments.hpp) and caution/warning lamp tiles. All static art (panel texture, frames, labels, lamp housings,
// segment windows with their unlit segments, meter scales, instrument bezels) is drawn once per screen size and
// screen kind into one texture; per frame only the lit segments, lit lamps, pointers, a few changing labels, the
// ORBIT plot and the NavBall are drawn. Materials never contain fixed telemetry values.
#pragma once

#include <SDL.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "canvas.hpp"
#include "config.hpp"
#include "model.hpp"
#include "netinfo.hpp"
#include "waitglobe.hpp"

namespace ksphmi {

class Display;
class FlightDeck;
class OrbitArt;

class ApolloSkin {
public:
    ApolloSkin(Display& display, const Config& cfg, bool steampunk = false);
    ~ApolloSkin();
    ApolloSkin(const ApolloSkin&) = delete;
    ApolloSkin& operator=(const ApolloSkin&) = delete;

    void draw(const Snapshot& s, double now);
    /// How often the static panel art was rebuilt (tests: once per screen kind, not per frame).
    int builds = 0;
    /// Called for every header lamp evaluated live: its legend, and the lit colour or nullptr when unlit
    /// (the flight LOW PWR / LOW FUEL lamps are only reported when their resource is low).
    std::function<void(const std::string&, const Color*)> on_lamp;
    /// Where the header has room for the SIMULATOR badge (Display::source_badge, visual QA AP-17 / SP-26 / W-03):
    /// Apollo between the name plate (and the flight clock) and the lamp grid, at the first lamp row's height;
    /// Steampunk's main portrait canvas in the lamp band between its two pairs of lamps. Empty: the default place.
    Rect badge_slot(Canvas& c, bool flight) const;
    /// Where the VAB header has room for the change readout (Display::ship_change_readout): Apollo between the name
    /// plate and the lamp grid, both lamp rows high; Steampunk in the free band under its header plates (landscape)
    /// or in the lamp band between its two pairs of lamps (main portrait canvas).
    Rect change_slot(Canvas& c) const;

private:
    enum Screen { FLIGHT, FACILITY, WAITING, NO_VESSEL, VAB, COCKPIT, MECHJEB, ORBIT, CONTRACTS, VESSEL_SCENE, MAP_SCENE, CAMERAS_SCENE, DOCKING_SCENE, GLANCE_SCENE, TOUCH_PANEL, SCANSAT_SCENE };
    struct Key {
        int w = 0, h = 0, screen = -1;
        std::string scene;
        std::vector<std::string> resource_names;
        std::vector<int> resources;  // index in the resource names * 4 + state
        int stage_rows = 0, stage_active = -1;  // R-016: STAGING frames only for these rows, ACTIVE/PENDING legends
        uint32_t scenes = 0;  // Canvas::scene_mask: the ribbon's tabs (SCANSAT's comes and goes with SCANsat)
        bool operator==(const Key& o) const {
            return w == o.w && h == o.h && screen == o.screen && scene == o.scene && resources == o.resources &&
                   resource_names == o.resource_names && stage_rows == o.stage_rows && stage_active == o.stage_active &&
                   scenes == o.scenes;
        }
    };
    Key key_for(const Snapshot& s) const;
    void build(const Key& key, const Snapshot& s);

    // Each section draws its static art (`art`, into the cached panel) or its live parts, from the same geometry.
    void header(Canvas& c, bool art, const Snapshot& s, double now, int screen);
    void flight(Canvas& c, bool art, const Snapshot& s);
    /// VESSEL bezel with FUEL / HEAT lamps (art pass) and the schematic (live pass, Display::vessel_contents).
    void vessel(Canvas& c, bool art, const Rect& rect, const Snapshot& s);
    /// NEXT EVENTS (R-017): flight_events() names engraved, T- times in the skin's figures.
    void events(Canvas& c, bool art, const Rect& rect, const Snapshot& s);
    void resources(Canvas& c, bool art, const Rect& rect, const Snapshot& s);
    void staging(Canvas& c, bool art, const Rect& rect, const Snapshot& s);
    /// NavBall zone: white group frame, the globe in a round metal bezel, segment readouts and SAS mode lamps.
    void navball(Canvas& c, bool art, const Rect& rect, const Snapshot& s);
    void facility(Canvas& c, bool art, const Snapshot& s);
    /// VAB editor ship report (Snapshot::ship): DELTA-V group, stage table, destination lamps, VEHICLE readouts.
    void editor(Canvas& c, bool art, const Snapshot& s);
    void vab(Canvas& c, bool art, const Snapshot& s);
    void waiting(Canvas& c, bool art, const Snapshot& s, double now, bool no_vessel);
    /// The cockpit panel scene below the header, with this skin's lamps, frames and segment windows.
    void cockpit(Canvas& c, bool art, const Snapshot& s, double now);
    /// The touch screen outside flight (facilitytouch.hpp).
    void touch_panel(Canvas& c, bool art, const Snapshot& s, double now);
    /// The MechJeb scene below the header, with the cockpit panel's materials of this skin.
    void mechjeb(Canvas& c, bool art, const Snapshot& s, double now);
    void orbit_scene(Canvas& c, bool art, const Snapshot& s);
    void contracts(Canvas& c, bool art, const Snapshot& s, double now);
    void glance(Canvas& c, bool art, const Snapshot& s, double now);
    void docking(Canvas& c, bool art, const Snapshot& s);
    void vessel_scene(Canvas& c, bool art, const Snapshot& s);
    void map_scene(Canvas& c, bool art, const Snapshot& s, double now);
    void cameras_scene(Canvas& c, bool art, const Snapshot& s, double now);
    void scansat_scene(Canvas& c, bool art, const Snapshot& s, double now);
    /// The shared ORBIT drawing inside `well` with this skin's planet material and lettering.
    void orbit_view(Canvas& c, const Rect& well, const Snapshot& s);

    Display& d_;
    bool steampunk_;
    double render_now_ = 0;
    std::unique_ptr<FlightDeck> flight_deck_;
    std::unique_ptr<OrbitArt> orbit_art_;
    WaitingGlobe waiting_globe_;  ///< the waiting screen's planet: the game's cached look only
    int day_hours_;
    std::string server_text_;
    NetInfo net_;
    SDL_Texture* panel_ = nullptr;
    Key key_;
    double failed_at_ = -1e9;  ///< last failed art upload: retried a second later, plain background meanwhile
    bool failed_ = false;
};

}  // namespace ksphmi
