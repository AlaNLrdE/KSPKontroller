// Small symbols shared by several screens.
#pragma once

#include <string>

#include "canvas.hpp"

namespace ksphmi {

/// KSP's map symbol for a vessel type (kRPC VesselType name: "ship", "probe", "relay", "station", "base",
/// "lander", "rover", "plane", "eva", "flag", "space_object"; anything else is drawn as debris), centred on `p`.
/// `s` is the symbol's half size in pixels; the symbol is solid `ink` with no backing disc.
void vessel_glyph(Canvas& c, Pt p, const std::string& type, double s, Color ink);

}  // namespace ksphmi
