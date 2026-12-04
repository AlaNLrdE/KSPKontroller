// The MAP VIEW flight scene (user, 2026-12-04): KSP's map view on the Pi, in 3D and rotatable. The seventh flight
// scene (Ctrl+"+" / Ctrl+"-", its ribbon tab, the game PC's numpad * and /). A perspective view like KSP's: the
// bodies as lit, textured spheres turning with the game (the game's own colour maps from KSPHMIBodies), their
// orbits, the active vessel's patched conics and flight plan in KSP's colours (dashed where KSP dashes them), Ap / Pe
// with altitude and time, AN / DN against the target, closest approach, maneuver nodes, SOI encounter and escape
// markers with the encountered body's ghost, the target's orbit, the other vessels by type (KSP's map filter), and
// a data column with the camera buttons: FOLLOW GAME (KSP's map camera) / FREE (drag to rotate, wheel or pinch to
// zoom; also Ctrl+6 / numpad 6), FOCUS (Ctrl+7 / numpad 7), RESET, ZOOM. One layout for every skin, drawn with its
// CockpitPainter; the view itself keeps KSP's look in every skin. Contents are clipped to the view and the caller's
// clip is restored on every exit path.
#pragma once

#include <SDL.h>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "canvas.hpp"
#include "cockpit.hpp"
#include "mapview.hpp"
#include "model.hpp"

namespace ksphmi {

struct MapSceneLayout {
    RibbonLayout ribbon;
    Rect view;      ///< the frame
    Rect viewport;  ///< where the 3D view is drawn (inside the frame)
    Rect data;
    Rect follow, free, focus, reset, zoom_in, zoom_out, follow_key, focus_key;
};
MapSceneLayout map_scene_layout(const Canvas& c);

/// What a click on the MAP VIEW scene hits: a ribbon tab (its FlightScene index), the view (drag to rotate) or a
/// camera button.
struct MapHit {
    enum Kind { Tab, View, Follow, Free, Focus, Reset, ZoomIn, ZoomOut } kind = Tab;
    int index = 0;
};
std::optional<MapHit> map_scene_hit(const MapSceneLayout& l, int x, int y);

/// What the last view showed, for the data column and tests.
struct MapFrameInfo {
    bool drawn = false;
    std::string source;      ///< "plugin", "krpc" or "" (nothing to draw)
    std::string problem;     ///< why the plugin's map is missing
    bool following = false;  ///< drawn from KSP's camera
    bool game_map = false;   ///< KSP shows its map view
    bool game_camera = false;
    std::string focus;
    double distance = 0, yaw = 0, pitch = 0, t = 0;
    int bodies = 0, spheres = 0, vessels = 0, vessels_total = 0, patches = 0, plan = 0, nodes = 0, markers = 0;
    size_t triangles = 0, line_points = 0;
    int sphere_renders = 0;  ///< cached sphere textures redrawn this frame
    double ms = 0;           ///< time spent drawing the view
    struct Event {
        std::string label;
        double seconds = 0;
        bool planned = false;
    };
    std::vector<Event> events;  ///< next node, encounters, escapes, closest approach (soonest first)
    std::string target;
    /// Screen positions of drawn markers by name ("vessel", "Ap", "Pe", "AN", "DN", "node", "encounter",
    /// "escape", "approach", "body:<name>"), tests.
    std::vector<std::pair<std::string, Pt>> marks;
};

/// The 3D map drawing with its cached textures (body colour maps, the star field). Display thread only.
class MapRenderer {
public:
    MapRenderer() = default;
    ~MapRenderer();
    MapRenderer(const MapRenderer&) = delete;
    MapRenderer& operator=(const MapRenderer&) = delete;
    /// Draw the map of `s` into `area` with `control`'s camera at monotonic `now`; clipped to `area`, the caller's
    /// clip restored. Returns what it showed.
    MapFrameInfo draw(Canvas& c, const Rect& area, const Snapshot& s, MapControl& control, double now);

private:
    struct Texture {
        SDL_Texture* texture = nullptr;
        std::string key;
    };
    std::map<std::string, Texture> textures_;
    /// Large spheres (with their halo) drawn once into a texture and copied while nothing visible changed.
    struct SphereCache {
        SDL_Texture* texture = nullptr;
        int w = 0, h = 0;
        std::string key;
    };
    std::map<std::string, SphereCache> spheres_;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* body_texture(Canvas& c, const std::string& name);
    std::vector<Vec3> stars_;
};

/// Draw the scene below the skin's header: the art pass (ribbon, frames, unlit buttons, key caps) or the live pass
/// (lit tab and buttons, the view through `draw_view`, which returns what it showed, and the data column).
void paint_map_scene(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, const MapControl* control,
                     const std::function<MapFrameInfo(const Rect&)>& draw_view);

}  // namespace ksphmi
