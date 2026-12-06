// Approved KSP1 Stock / KSP2 Redux instrument skins; both work with either telemetry backend.
#pragma once
#include <SDL.h>

#include <string>
#include <vector>

#include "canvas.hpp"
#include "model.hpp"
#include "netinfo.hpp"
#include "orbitart.hpp"
#include "waitglobe.hpp"
namespace ksphmi {
class Display;
std::string game_skin_font(bool redux);
/// KSP1 / KSP2 waiting screens (LINK SEARCH, LINK LOST, NOT IN FLIGHT) on the main screen's portrait canvas: LINK
/// SEARCH across the width below the header's second row, LINK STATUS and CONNECTION side by side below it, the
/// detail, network and build lines at the foot (visual QA 2026-12-06, W-01 / W-04).
struct WaitingPortrait {
    Rect search, status, connection;
    double dial_y = 0;     ///< the dial's centre (the cached planet's crosshair)
    double caption_y = 0;  ///< "LINK SEARCH / ILLUSTRATION", below the dial's bezel
    double detail_y = 0, net_y = 0, build_y = 0;
};
WaitingPortrait waiting_portrait(const Canvas& c);
/// The bottom of the KSP1 / KSP2 header's second row on the main screen's portrait canvas.
double game_header_bottom(const Canvas& c);
class GameSkin {
   public:
    GameSkin(Display& display, bool redux);
    ~GameSkin();
    GameSkin(const GameSkin&) = delete;
    GameSkin& operator=(const GameSkin&) = delete;
    void draw(const Snapshot& s, double now);
    int builds = 0;

   private:
    void build(const Snapshot& s, const std::string& key);
    void paint(Canvas& c, bool art, const Snapshot& s, double now);
    void header(Canvas& c, bool art, const Snapshot& s, double now);
    void flight(Canvas& c, bool art, const Snapshot& s, double now);
    void waiting(Canvas& c, bool art, const Snapshot& s, double now);
    void facility(Canvas& c, bool art, const Snapshot& s);
    void editor(Canvas& c, bool art, const Snapshot& s);
    void construction(Canvas& c, bool art, const Snapshot& s);
    void orbit(Canvas& c, const Rect& r, const Snapshot& s);
    void events(Canvas& c, bool art, const Rect& r, const Snapshot& s);
    void staging(Canvas& c, bool art, const Rect& r, const Snapshot& s);
    Display& d_;
    bool redux_;
    SDL_Texture* panel_ = nullptr;
    std::string key_;
    double failed_at_ = -1e9;  ///< last failed art build: retried a second later, plain background meanwhile
    std::string failed_key_;
    OrbitArt orbit_art_;
    WaitingGlobe waiting_globe_;  ///< the waiting screen's planet: the game's cached look only
    NetInfo net_;
};
}  // namespace ksphmi
