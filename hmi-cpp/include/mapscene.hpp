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
#include "gameicons.hpp"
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
    /// vessels: drawn in the view; vessels_listed: passing KSP's map filter (shown=1) of vessels_total reported.
    int sites = 0;           ///< launch sites, KSC and waypoints drawn (plugin 0.19.23.0)
    int game_icons = 0;      ///< icons drawn with the game's own art
    int bodies = 0, spheres = 0, vessels = 0, vessels_listed = 0, vessels_total = 0, patches = 0, plan = 0, nodes = 0,
        markers = 0;
    int ray_spheres = 0;     ///< spheres ray-cast this frame (the eye close to them or a face behind it)
    int cloud_shells = 0;    ///< EVE cloud layers drawn this frame (meshes and ray-cast)
    size_t triangles = 0, line_points = 0;
    int sphere_renders = 0;  ///< cached sphere textures redrawn this frame (meshes and ray-cast ones)
    bool framing = false;    ///< FOLLOW GAME outside the game's map: the framing KSP's map view opens with
    double ms = 0;           ///< time spent drawing the view
    struct Event {
        std::string label;
        double seconds = 0;
        bool planned = false;
        std::string detail;  ///< shown after the countdown in the value column (CLOSEST: the distance)
    };
    std::vector<Event> events;  ///< next node, encounters, escapes, closest approach (soonest first)
    std::string target;
    /// Screen positions of drawn markers by name ("vessel", "Ap", "Pe", "AN", "DN", "node", "encounter",
    /// "escape", "approach", "body:<name>", "ghost:<name>"), tests.
    std::vector<std::pair<std::string, Pt>> marks;
    /// Review R-034: three or more labelled markers within 4u of each other drawn as one pin ("KERBIN ·5"); its
    /// members (name, value) are listed in the MAP DATA column.
    struct Cluster {
        std::string legend;
        Pt at;
        std::vector<std::pair<std::string, std::string>> members;
        Rect pin;  ///< the pin's box (lifted off the focused body's centre, user 2026-12-05)
    };
    std::vector<Cluster> clusters;
    int pins_moved = 0;           ///< cluster pins lifted off the focused body's centre this frame
    std::string focus_body;       ///< the body the camera's focus belongs to (a body itself, a vessel's main body)
    Pt focus_centre;              ///< its disc's centre on screen
    double focus_radius = -1;     ///< its disc's screen radius in pixels (-1: not in front of the camera)
    int tags = 0;  ///< marker labels placed beside their markers this frame (none hidden)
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
    /// The game's own map icons (ksp1 skin with game art) or null: the drawn icons.
    const GameIcons* icons = nullptr;

private:
    struct Texture {
        SDL_Texture* texture = nullptr;
        /// The oceans' gloss (white where water, half the map's size, drawn added): KSP's soft sun glint.
        SDL_Texture* gloss = nullptr;
        /// The light over the surface: grey per texel from the game's normal map (its size, at most 1024 x 512) or
        /// else the relief's normals (512 x 256) and the Sun, multiplied over the map (redrawn when the Sun moves a
        /// quarter degree over the body).
        SDL_Texture* shade = nullptr;
        int shade_w = 0, shade_h = 0;
        std::string shade_key;
        std::vector<uint32_t> shade_px;
        std::string key;
        std::vector<uint32_t> pixels;  ///< the same colour map (ARGB) for the ray-cast spheres (empty: `detail`'s)
        std::shared_ptr<const BodyDetail> detail;  ///< the detail look this map comes from (its pixels, its gloss)
        int w = 0, h = 0;
        const uint32_t* argb() const { return detail ? detail->argb.data() : pixels.empty() ? nullptr : pixels.data(); }
    };
    std::map<std::string, Texture> textures_;
    /// Large spheres (with their halo) drawn once into a texture and copied while nothing visible changed.
    struct SphereCache {
        SDL_Texture* texture = nullptr;
        int w = 0, h = 0;
        std::string key;
    };
    std::map<std::string, SphereCache> spheres_;
    /// View-sized sphere caches at most (about 10 MB each at 2520x1680): further large spheres are drawn directly.
    static constexpr size_t MAX_SPHERE_CACHES = 3;
    /// Spheres the eye is close to, ray-cast per pixel at a reduced resolution into a streaming texture (a mesh
    /// would fold behind the eye and its flat faces would rise above a vessel near the surface).
    struct RayCache {
        SDL_Texture* texture = nullptr;
        int w = 0, h = 0;
        std::string key;
        std::vector<uint32_t> pixels;
    };
    std::map<std::string, RayCache> rays_;
    /// EVE cloud layers' textures (by detail look name), freed when a frame no longer draws them.
    struct CloudTexture {
        SDL_Texture* texture = nullptr;
        std::string hash;
    };
    std::map<std::string, CloudTexture> clouds_;
    /// Per body: its cloud layers merged into one texture when they turn together (key: their hashes and tints).
    struct MergedClouds {
        std::string key;
        std::shared_ptr<const BodyDetail> texture;
    };
    std::map<std::string, MergedClouds> merged_;
    std::vector<std::string> clouds_used_;
    SDL_Texture* cloud_texture(Canvas& c, const std::string& name, const BodyDetail& d);
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* body_texture(Canvas& c, const MapBody& b, double u0, double du);
    SDL_Texture* surface_shade(Canvas& c, Texture& slot, const BodyRelief* relief, const BodyDetail* normal, const MapBody& b,
                               double dt, const Vec3& light, double u0, double du);
    std::vector<Vec3> stars_;
};

/// Draw the scene below the skin's header: the art pass (ribbon, frames, unlit buttons, key caps) or the live pass
/// (lit tab and buttons, the view through `draw_view`, which returns what it showed, and the data column).
void paint_map_scene(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, const MapControl* control,
                     const std::function<MapFrameInfo(const Rect&)>& draw_view);

}  // namespace ksphmi
