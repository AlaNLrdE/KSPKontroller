// The CAMERAS flight scene (user, 2026-12-04): what the active vessel's cameras see (docking ports, claws,
// RasterPropMonitor and Hullcam cameras), streamed by the plugin's camera channel (camerafeed.hpp), reached like every
// flight scene with Ctrl+"+" / Ctrl+"-", the ribbon tabs or the game PC's numpad * and / (between INSTRUMENTS and
// COCKPIT PANEL). The picture large on the left; on the right the camera list (a click picks one), PREV / NEXT
// (Ctrl+6 / Ctrl+7 here, numpad 6 / 7 through the numpad remote, as on MAP VIEW) and the frame's facts: part, kind,
// field of view, frame age, rate, size, link. Empty states: no camera link (older plugin, port blocked), no cameras on
// this vessel, waiting for the first frame, KSP 2. One layout for every skin, drawn with its CockpitPainter; the
// picture itself is drawn by the caller's `image` callback (Display::camera_image: one streaming texture).
#pragma once

#include <functional>
#include <optional>
#include <vector>

#include "camerafeed.hpp"
#include "canvas.hpp"
#include "cockpit.hpp"
#include "model.hpp"

namespace ksphmi {

struct CamerasSceneLayout {
    RibbonLayout ribbon;
    Rect view;      ///< the picture's frame
    Rect viewport;  ///< inside it: the picture, letterboxed
    Rect side, list, prev, next, prev_key, next_key, info;
    std::vector<Rect> rows;  ///< the list's camera rows (as many as fit)
};
CamerasSceneLayout cameras_scene_layout(const Canvas& c);

/// The largest `aspect` (w / h) rectangle centred in `area`.
Rect letterbox(const Rect& area, double aspect);

/// What a click on the CAMERAS scene hits: a ribbon tab (its FlightScene index), PREV / NEXT, or a list row (its
/// camera index; rows past the list's cameras hit nothing). The list scrolls so the selected camera is shown.
struct CamerasHit {
    enum Kind { Tab, Prev, Next, Pick } kind = Tab;
    int index = 0;
};
std::optional<CamerasHit> cameras_scene_hit(const CamerasSceneLayout& l, const CameraFeedState* feed, int x, int y);

/// The first camera index shown in the list: pages of `rows` keep the selected camera visible.
int camera_list_first(int rows, int count, int selected);

/// Frame age for the readout: "120 ms", "2.4 s", "--".
std::string camera_age_text(double seconds);

/// Draw the scene below the skin's header: the art pass (ribbon, frames, captions, unlit buttons and key caps) or the
/// live pass (lit tab, list, values, the picture through `image(viewport)` or why there is none).
void paint_cameras_scene(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, const CameraFeedState* feed,
                         double now, const std::function<void(const Rect&)>& image);

}  // namespace ksphmi
