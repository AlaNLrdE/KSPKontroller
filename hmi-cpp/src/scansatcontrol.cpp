#include "scansatcontrol.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

#include "fmt.hpp"

namespace ksphmi {
namespace {

constexpr double PI_ = 3.14159265358979323846, D2R = PI_ / 180, R2D = 180 / PI_;

double wrap180(double lon) { return std::fmod(std::fmod(lon + 180.0, 360.0) + 360.0, 360.0) - 180.0; }

std::string upper(std::string s) {
    for (char& ch : s) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

double bearing_deg(double lat1, double lon1, double lat2, double lon2) {
    const double a = lat1 * D2R, b = lat2 * D2R, d = (lon2 - lon1) * D2R;
    const double y = std::sin(d) * std::cos(b), x = std::cos(a) * std::sin(b) - std::sin(a) * std::cos(b) * std::cos(d);
    const double deg = std::atan2(y, x) * R2D;
    return std::fmod(deg + 360.0, 360.0);
}

bool same(const std::pair<double, double>& p, double lat, double lon) {
    return std::fabs(p.first - lat) < 1e-6 && std::fabs(wrap180(p.second - lon)) < 1e-6;
}

std::string with_commas(long long v) {
    std::string digits = std::to_string(v < 0 ? -v : v), out;
    for (size_t i = 0; i < digits.size(); ++i) {
        if (i && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return (v < 0 ? "-" : "") + out;
}

}  // namespace

std::vector<ScansatPoiRow> scansat_poi_rows(const ScansatReport& r, double radius) {
    std::vector<ScansatPoiRow> rows;
    for (const ScansatPoi& p : scansat_pois(r)) {
        ScansatPoiRow row;
        row.poi = p;
        row.label = p.name.empty() ? "UNKNOWN ANOMALY" : p.name;
        row.state = p.kind == ScansatPoi::Kind::Target     ? "TARGET"
                    : p.kind == ScansatPoi::Kind::Waypoint ? "WAYPOINT"
                    : p.identified                         ? "IDENTIFIED"
                                                           : "DETECTED";
        if (r.has_vessel) {
            if (radius > 0) row.distance = scansat_arc_degrees(r.lat, r.lon, p.lat, p.lon) * D2R * radius;
            row.bearing = bearing_deg(r.lat, r.lon, p.lat, p.lon);
        }
        rows.push_back(std::move(row));
    }
    if (r.has_vessel)
        std::stable_sort(rows.begin(), rows.end(), [&](const ScansatPoiRow& a, const ScansatPoiRow& b) {
            return scansat_arc_degrees(r.lat, r.lon, a.poi.lat, a.poi.lon) <
                   scansat_arc_degrees(r.lat, r.lon, b.poi.lat, b.poi.lon);
        });
    return rows;
}

std::string scansat_distance(std::optional<double> metres) {
    if (!metres || !std::isfinite(*metres)) return "--";
    if (*metres < 1000) return fmt::str("%.0f m", *metres);
    if (*metres < 10000) return fmt::str("%.1f km", *metres / 1000);
    return with_commas(std::llround(*metres / 1000)) + " km";
}

std::string scansat_latlon(double lat, double lon) {
    lon = wrap180(lon);
    return fmt::str("%.1f %s  %.1f %s", std::fabs(lat), lat < 0 ? "S" : "N", std::fabs(lon), lon < 0 ? "W" : "E");
}

std::string ScansatControl::resource_name(const ScansatReport* r) {
    return r && !r->resources.empty() ? r->resources.front().name : std::string();
}

double ScansatControl::type_coverage(const ScansatReport& r) const {
    auto best = [&](ScanType a, ScanType b) {
        const double x = r.covered(a), y = r.covered(b);
        if (!std::isfinite(x)) return y;
        if (!std::isfinite(y)) return x;
        return std::max(x, y);
    };
    switch (type) {
        case ScansatMapType::Biome: return r.covered(ScanType::Biome);
        case ScansatMapType::Visual: return best(ScanType::VisualLo, ScanType::VisualHi);
        default: return best(ScanType::AltLo, ScanType::AltHi);
    }
}

std::optional<ScansatControl::Centre> ScansatControl::centre(const ScansatReport* r, double radius) const {
    if (!r || !r->ok() || r->body.empty()) return std::nullopt;
    Centre c;
    bool found = false;
    if (focus == Focus::Vessel && r->has_vessel) {
        c.focus_lat = r->lat, c.focus_lon = r->lon, c.name = upper(r->vessel.empty() ? "VESSEL" : r->vessel);
        c.locked = "VESSEL", found = true;
    } else if (focus == Focus::Point && point_) {
        c.focus_lat = point_->first, c.focus_lon = point_->second;
        c.name = scansat_latlon(c.focus_lat, c.focus_lon), c.locked = "MAP POINT", found = true;
    } else {
        const auto rows = scansat_poi_rows(*r, radius);
        const ScansatPoiRow* pick = rows.empty() ? nullptr : &rows.front();
        if (poi_)
            for (const auto& row : rows)
                if (same(*poi_, row.poi.lat, row.poi.lon)) pick = &row;
        if (pick) {
            c.focus_lat = pick->poi.lat, c.focus_lon = pick->poi.lon, c.name = upper(pick->label);
            c.locked = "POINT OF INTEREST", found = true;
        } else if (r->has_vessel) {  // nothing to point at yet: the vessel
            c.focus_lat = r->lat, c.focus_lon = r->lon, c.name = upper(r->vessel.empty() ? "VESSEL" : r->vessel);
            c.locked = "VESSEL", found = true;
        }
    }
    if (!found) return std::nullopt;
    if (const ScansatWaypoint* t = r->target())
        c.target = std::fabs(t->lat - c.focus_lat) < 1e-4 && std::fabs(wrap180(t->lon - c.focus_lon)) < 1e-4;
    c.lat = std::clamp(c.focus_lat + pan_lat_, -89.0, 89.0);
    c.lon = wrap180(c.focus_lon + pan_lon_);
    return c;
}

std::string ScansatControl::apply(const ScansatHit& h, const ScansatReport* r, double radius) {
    switch (h.kind) {
        case ScansatHit::Tab: break;
        case ScansatHit::Type: type = ScansatMapType(std::clamp(h.index, 0, 3)); break;
        case ScansatHit::Projection: projection = ScansatProjection(std::clamp(h.index, 0, 2)); break;
        case ScansatHit::Resource: resource = !resource && !resource_name(r).empty(); break;
        case ScansatHit::Colour: colour = !colour; break;
        case ScansatHit::Overlay:
            if (h.index == 0) track = !track;
            else if (h.index == 1) sites = !sites;
            else waypoints = !waypoints;
            break;
        case ScansatHit::MapPoint:
            point_ = std::make_pair(std::clamp(h.lat, -90.0, 90.0), wrap180(h.lon));
            focus = Focus::Point, pan_lat_ = pan_lon_ = 0;
            break;
        case ScansatHit::Poi:
            poi_ = std::make_pair(h.lat, h.lon), focus = Focus::Poi, pan_lat_ = pan_lon_ = 0;
            break;
        case ScansatHit::Prev:
        case ScansatHit::Next: {
            if (!r) break;
            const auto rows = scansat_poi_rows(*r, radius);
            if (rows.empty()) break;
            int at = -1;
            if (focus == Focus::Poi) {
                const auto c = centre(r, radius);
                for (size_t i = 0; c && i < rows.size(); ++i)
                    if (same({rows[i].poi.lat, rows[i].poi.lon}, c->focus_lat, c->focus_lon)) at = int(i);
            }
            const int n = int(rows.size());
            const int next = at < 0 ? (h.kind == ScansatHit::Next ? 0 : n - 1)
                                    : ((at + (h.kind == ScansatHit::Next ? 1 : -1)) % n + n) % n;
            poi_ = std::make_pair(rows[size_t(next)].poi.lat, rows[size_t(next)].poi.lon);
            focus = Focus::Poi, pan_lat_ = pan_lon_ = 0;
            break;
        }
        case ScansatHit::Vessel: focus = Focus::Vessel, pan_lat_ = pan_lon_ = 0; break;
        case ScansatHit::Target: {
            const auto c = centre(r, radius);
            if (!c) break;
            if (c->target) return scansat_clear_command();
            return scansat_target_command(c->focus_lat, c->focus_lon);
        }
        case ScansatHit::ZoomIn: zoom_ = std::min(zoom_ + 1, ZOOMS - 1); break;
        case ScansatHit::ZoomOut: zoom_ = std::max(zoom_ - 1, 0); break;
        case ScansatHit::Pan: {
            // a quarter of the inset's width (360 / zoom degrees across) a press; latitude half that (2:1)
            const double step = 90.0 / zoom();
            pan_lon_ = wrap180(pan_lon_ + h.dx * step);
            pan_lat_ = std::clamp(pan_lat_ - h.dy * step / 2, -90.0, 90.0);
            break;
        }
    }
    return {};
}

ScansatWants ScansatControl::wants(const ScansatReport* r, bool shown, int map_w, int map_h, int zoom_w,
                                   int zoom_h) const {
    ScansatWants w;
    w.shown = shown;
    if (!shown || !r || !r->ok() || r->body.empty()) return w;
    ScansatMapRequest m;
    m.body = r->body, m.type = type, m.projection = projection, m.width = map_w, m.height = map_h, m.color = colour;
    if (resource) m.resource = resource_name(r);
    w.map = m;
    if (const auto c = centre(r)) {
        ScansatMapRequest z = m;
        z.projection = ScansatProjection::Rect, z.width = zoom_w, z.height = zoom_h, z.zoom = zoom();
        double lat = c->lat, lon = c->lon;
        if (focus == Focus::Vessel) {  // a grid of a sixteenth of the inset's width
            const double grid = 360.0 / zoom() / 16;
            lat = std::round(lat / grid) * grid, lon = wrap180(std::round(lon / grid) * grid);
        }
        z.lat = lat, z.lon = lon;
        w.zoom = z;
        w.site = true, w.site_lat = c->focus_lat, w.site_lon = c->focus_lon;
        if (focus == Focus::Vessel) w.site_lat = lat, w.site_lon = lon;
    }
    return w;
}

void ScansatControl::note(const ScansatReport& r) {
    if (!r.ok() || !r.has_vessel) return;
    if (r.body != track_body_) track_.clear(), track_body_ = r.body;
    if (!track_.empty() && std::fabs(track_.back().first - r.lat) < .25 &&
        std::fabs(wrap180(track_.back().second - r.lon)) < .25)
        return;
    track_.emplace_back(r.lat, r.lon);
    if (track_.size() > TRACK_POINTS) track_.erase(track_.begin(), track_.begin() + long(track_.size() - TRACK_POINTS));
}

std::string ScansatControl::key() const {
    std::string k = std::to_string(int(type)) + std::to_string(int(projection)) + (colour ? "c" : "-") +
                    (resource ? "r" : "-") + (track ? "t" : "-") + (sites ? "s" : "-") + (waypoints ? "w" : "-") +
                    std::to_string(int(focus)) + std::to_string(zoom_);
    if (poi_) k += fmt::str("|%.4f,%.4f", poi_->first, poi_->second);
    if (point_) k += fmt::str("|p%.4f,%.4f", point_->first, point_->second);
    k += fmt::str("|%.3f,%.3f", pan_lat_, pan_lon_);
    return k;
}

bool scansat_available(const Snapshot& s) {
    return s.scansat && s.scansat->status != ScansatReport::Status::Missing;
}

void ScansatControl::hear(const std::optional<ScansatReply>& reply, double now) {
    if (!reply || (heard_ && heard_->seq == reply->seq)) return;
    heard_ = reply, heard_at_ = now;
}

std::optional<ScansatReply> ScansatControl::answer(double now, double seconds) const {
    if (!heard_ || now < heard_at_ || now - heard_at_ > seconds) return std::nullopt;
    return heard_;
}

}  // namespace ksphmi
