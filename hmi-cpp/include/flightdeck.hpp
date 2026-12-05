// Apollo Flight Deck: painted aerospace panels (proposal A), Mission Control NavBall (proposal B).
#pragma once
#include <SDL.h>
#include <functional>
#include <string>
#include <vector>
#include "canvas.hpp"
#include "model.hpp"
#include "orbitart.hpp"
namespace ksphmi {
class Display;
std::string flight_deck_font();
class FlightDeck {
   public:
    explicit FlightDeck(Display& display) : d_(display) {}
    ~FlightDeck();
    FlightDeck(const FlightDeck&) = delete;
    FlightDeck& operator=(const FlightDeck&) = delete;
    void draw(Canvas& c, bool art, const Snapshot& s, double now);
    std::function<void(const std::string&, const Color*)> on_lamp;
    /// The full-screen ORBIT scene's view in this skin: the same green phosphor CRT as the INSTRUMENTS ORBIT panel
    /// (planet, atmosphere, curves, markers and lettering) in a dark well filling `view`, with the scanline glass
    /// cached at the scene's size.
    void orbit_scene_view(Canvas& c, const Rect& view, const Snapshot& s);

   private:
    void orbit(Canvas& c, const Rect& rect, const Snapshot& s);
    void history(Canvas& c, bool art, const Rect& rect, const Snapshot& s);
    struct Sample {
        double ut, altitude, speed;
    };
    std::vector<Sample> history_;
    std::string vessel_;
    Display& d_;
    OrbitArt orbit_art_;
    OrbitArt scene_art_;  ///< the ORBIT scene's phosphor planet, kept apart from the panel's (no rebuild per switch)
};
}  // namespace ksphmi
