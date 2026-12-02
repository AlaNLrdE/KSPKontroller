#include "glyphs.hpp"

#include <algorithm>

namespace ksphmi {

void vessel_glyph(Canvas& c, Pt p, const std::string& type, double s, Color ink) {
    const float x = p.x, y = p.y;
    auto P = [&](double dx, double dy) { return Pt{static_cast<float>(x + dx * s), static_cast<float>(y + dy * s)}; };
    const float w = static_cast<float>(std::max(1.5, .26 * s));
    auto line = [&](Pt a, Pt b) { c.line(a, b, w, ink); };
    if (type == "ship" || type == "unknown" || type.empty()) {
        c.polygon({P(0, -1.1), P(.38, -.45), P(.38, .55), P(-.38, .55), P(-.38, -.45)}, ink);  // body and nose
        c.polygon({P(-.38, .1), P(-.8, .8), P(-.38, .55)}, ink);                                // fins
        c.polygon({P(.38, .1), P(.8, .8), P(.38, .55)}, ink);
        c.polygon({P(-.2, .55), P(.2, .55), P(.3, .95), P(-.3, .95)}, ink);  // engine bell
    } else if (type == "probe") {
        c.circle(x, y + static_cast<float>(.15 * s), static_cast<float>(.55 * s), ink);
        line(P(0, -.4), P(0, -1.1));
        line(P(-.35, -1.1), P(.35, -1.1));
    } else if (type == "station") {
        c.polygon({P(-.35, -.35), P(.35, -.35), P(.35, .35), P(-.35, .35)}, ink);
        line(P(-1.1, 0), P(1.1, 0));
        c.polygon({P(-1.1, -.45), P(-.6, -.45), P(-.6, .45), P(-1.1, .45)}, ink);
        c.polygon({P(.6, -.45), P(1.1, -.45), P(1.1, .45), P(.6, .45)}, ink);
    } else if (type == "lander") {
        c.polygon({P(-.5, .2), P(-.5, -.3), P(-.25, -.65), P(.25, -.65), P(.5, -.3), P(.5, .2)}, ink);
        line(P(-.4, .2), P(-.9, .9)), line(P(.4, .2), P(.9, .9));
        line(P(-1.1, .9), P(-.7, .9)), line(P(.7, .9), P(1.1, .9));
    } else if (type == "rover") {
        c.polygon({P(-.95, -.45), P(.95, -.45), P(.95, .25), P(-.95, .25)}, ink);
        c.circle(x - static_cast<float>(.55 * s), y + static_cast<float>(.55 * s), static_cast<float>(.32 * s), ink);
        c.circle(x + static_cast<float>(.55 * s), y + static_cast<float>(.55 * s), static_cast<float>(.32 * s), ink);
    } else if (type == "base") {
        c.polygon({P(-.8, -.1), P(0, -.9), P(.8, -.1)}, ink);
        c.polygon({P(-.6, -.1), P(.6, -.1), P(.6, .8), P(-.6, .8)}, ink);
    } else if (type == "relay") {
        c.polygon({P(-.9, -.6), P(.9, -.6), P(0, .15)}, ink);  // the dish
        line(P(0, .1), P(0, .9));
        line(P(-.45, .9), P(.45, .9));
    } else if (type == "plane") {
        c.polygon({P(0, -1.1), P(.22, -.6), P(.22, .7), P(-.22, .7), P(-.22, -.6)}, ink);
        c.polygon({P(-1.05, .25), P(0, -.35), P(1.05, .25), P(1.05, .45), P(-1.05, .45)}, ink);
        c.polygon({P(-.45, .9), P(0, .6), P(.45, .9)}, ink);
    } else if (type == "eva") {
        c.circle(x, y - static_cast<float>(.6 * s), static_cast<float>(.35 * s), ink);
        line(P(0, -.25), P(0, .45));
        line(P(-.6, -.05), P(.6, -.05));
        line(P(0, .45), P(-.45, 1.0)), line(P(0, .45), P(.45, 1.0));
    } else if (type == "flag") {
        line(P(-.5, -1.0), P(-.5, 1.0));
        c.polygon({P(-.5, -1.0), P(.8, -.7), P(-.5, -.3)}, ink);
    } else if (type == "space_object") {
        c.polygon({P(-.8, -.3), P(-.3, -.85), P(.5, -.7), P(.9, -.1), P(.6, .7), P(-.2, .85), P(-.85, .35)}, ink);
    } else {  // debris, dropped parts, deployed science
        c.polygon({P(-.9, -.5), P(-.3, -.8), P(-.4, -.1)}, ink);
        c.polygon({P(.2, -.6), P(.9, -.3), P(.4, .1)}, ink);
        c.polygon({P(-.4, .3), P(.3, .4), P(-.1, .95)}, ink);
    }
}

}  // namespace ksphmi
