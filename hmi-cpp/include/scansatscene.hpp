// The SCANSAT flight scene (user, 2026-12-12: "a Scansat Screen with all of its features to discover points of
// interest in the map ... the map rendered in the HMI screen, similar to how Scan sat map is displayed in game"),
// after MAP VIEW in the Ctrl+"+" / Ctrl+"-" cycle and on its own ribbon tab while SCANsat is installed. SCANsat's own
// map of the vessel's body (ALTIMETRY, SLOPE, BIOME or VISUAL; RECT, KAV-VII or POLAR; colour or grey; the first
// resource's overlay), drawn by SCANsat in game and shown as it is in every skin (scansat.hpp), with the HMI's
// overlays on it: the vessel and its track, anomalies (identified "!", detected "?"), waypoints, SCANsat's landing
// target and the zoom's focus. Beside it the ZOOM inset (SCANsat's zoom map around a point of interest, the vessel or
// a point pressed on the map, with a scale bar), the POINTS OF INTEREST nearest first (distance, bearing, state) and
// the SELECTED SITE (SCANsat's readout of the focus: biome, elevation, slope, resource). Below the map the SCANNERS
// aboard (types, state, the altitude band with the vessel's altitude) and the body's COVERAGE per scan type.
// SET TARGET (plugin opt-in HmiScansatTarget) sets SCANsat's landing target on the focus. One layout for every skin,
// drawn with its CockpitPainter; the map pictures are drawn by the caller's `image` callback (Display: one streaming
// texture each, never dithered).
#pragma once

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "canvas.hpp"
#include "cockpit.hpp"
#include "model.hpp"
#include "scansatcontrol.hpp"

namespace ksphmi {

struct ScansatSceneLayout {
    RibbonLayout ribbon;
    Rect map_frame;  ///< SCANSAT: the map, its legend and its buttons
    Rect map;        ///< the map picture (2:1, letterboxed in the frame)
    Rect legend;     ///< the colour legend and coverage line under the map
    std::array<Rect, 4> types{};        ///< ALTIMETRY, SLOPE, BIOME, VISUAL
    std::array<Rect, 3> projections{};  ///< RECT, KAV-VII, POLAR
    Rect resource, colour;              ///< ORE, COLOUR
    Rect zoom_frame, zoom;              ///< the ZOOM inset's frame and picture (2:1)
    std::array<Rect, 4> zoom_keys{};    ///< ZOOM -, ZOOM +, VESSEL, SET TARGET
    Rect poi_frame, prev, next;         ///< POINTS OF INTEREST with PREV / NEXT in its title row
    Rect poi_header;                    ///< the NAME / DIST / BRG / STATE captions
    std::vector<Rect> poi_rows;         ///< as many rows as fit
    Rect site_frame;                    ///< SELECTED SITE
    std::vector<Rect> site_rows;        ///< POSITION, BIOME, ELEVATION, SLOPE, resource, TARGET
    Rect scanners, coverage;            ///< SCANNERS, COVERAGE
};
ScansatSceneLayout scansat_scene_layout(const Canvas& c);

/// What a press on the scene does (ScansatHit::Tab: a ribbon tab). A press on the map picture needs the map shown
/// (`map`, else the full map's framing for `projection`) to find the point of the body under it; `rows` are the POI
/// list's rows in order, to name the point of a row.
std::optional<ScansatHit> scansat_scene_hit(const ScansatSceneLayout& l, const ScansatMap* map,
                                            ScansatProjection projection, const std::vector<ScansatPoiRow>& rows,
                                            int x, int y);

/// The state the live pass shows, kept by the display: the controls, the time, and a line on the last SET TARGET
/// answer while it is fresh.
struct ScansatView {
    const ScansatControl* control = nullptr;
    double now = 0;
    std::string flash;
};

/// Why the map shows no picture (empty when it does): the headline and a hint below it.
struct ScansatNotice {
    std::string headline, hint;
};
ScansatNotice scansat_notice(const Snapshot& s);

/// SCANsat's answer to a SET / CLEAR TARGET command, as the scene shows it.
std::string scansat_reply_text(const std::string& command, const std::string& reply);

/// Draw the scene below the skin's header: the art pass (ribbon, frames, captions, unlit buttons) or the live pass
/// (lit tab and buttons, the pictures through `image(slot, rect, map)` (slot 0 the map, 1 the zoom), overlays and
/// values).
void paint_scansat_scene(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, const ScansatView& view,
                         const std::function<void(int, const Rect&, const ScansatMap&)>& image);

}  // namespace ksphmi
