// The waiting / LINK screens' planet (user, 2026-12-05: "the LINK SEARCH screen still draws the ugly built-in
// Kerbin"). The planet is drawn only from the game's own look of Kerbin that an earlier game session left in the
// look cache (~/.cache/ksphmi/looks: colour map, normal map, EVE cloud layers; game-derived, never in the repo), with
// MAP VIEW's ray-cast sphere (normal-map light, ocean glint, terminator, atmosphere glow, cloud shells). Without such
// a look (a fresh install, or the simulator as the source) no planet is drawn at all and the screens lay their text
// out in its place: never the stock illustration from assets/bodies.
#pragma once

#include <SDL.h>

#include <memory>
#include <string>
#include <vector>

#include "bodylooks.hpp"
#include "canvas.hpp"

namespace ksphmi {

struct Snapshot;

/// A body's look read back from the look cache: what MAP VIEW drew it with in a game session.
struct GlobeLook {
    std::string body;
    std::shared_ptr<const BodyDetail> color;                ///< the colour map (required)
    std::shared_ptr<const BodyDetail> normal;               ///< "BODY#normal" (null: smooth)
    std::vector<std::shared_ptr<const BodyDetail>> clouds;  ///< "BODY#clouds:LAYER" textures, by layer name
    std::string key;                                        ///< the files' hashes
};

/// The newest cached look of `body` in `dir` (files `<name, %-escaped>-<hash>.png` as the telemetry thread writes them,
/// each checked against its hash); null when the colour map is missing or broken.
std::shared_ptr<const GlobeLook> load_globe_look(const std::string& dir, const std::string& body = "Kerbin");

/// MAP VIEW's ray-cast sphere of `look` (mapscene.cpp) as a `size` x `size` straight-alpha ARGB image, transparent
/// around: the body `radius` pixels across from the centre, seen from above longitude `lon` (radians) and 20 degrees
/// north, lit from the upper left with the terminator on the right, its atmosphere glow and haze in `air`, the cloud
/// textures as shells 2 km and more above the surface.
std::vector<uint32_t> render_globe(const GlobeLook& look, int size, double radius, Color air, double lon = -1.3);

/// The look the waiting screens may draw for snapshot `s`: Kerbin's from the game's look cache, null for any other
/// source (the simulator) or when the cache holds none. Rescans the cache when its directory changes (at most every
/// two seconds; at once when $KSPHMI_LOOK_CACHE / the cache path changes). Display thread.
std::shared_ptr<const GlobeLook> waiting_globe_look(const Snapshot& s);

/// One skin's waiting-screen planet: the rendered globe as a texture, redrawn when the look, size or ink changes.
class WaitingGlobe {
public:
    WaitingGlobe() = default;
    ~WaitingGlobe();
    WaitingGlobe(const WaitingGlobe&) = delete;
    WaitingGlobe& operator=(const WaitingGlobe&) = delete;
    /// True when `s` has a real look to draw (the screens' layout follows it).
    static bool shown(const Snapshot& s) { return waiting_globe_look(s) != nullptr; }
    /// Draw the globe centred at (x, y), the body `radius` pixels across; `crt`: Apollo's green phosphor. False
    /// (nothing drawn) without a real look.
    bool draw(Canvas& c, const Snapshot& s, double x, double y, double radius, bool crt);

private:
    SDL_Texture* texture_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    std::string key_;
    int size_ = 0;
};

}  // namespace ksphmi
