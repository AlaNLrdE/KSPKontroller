#include "navball.hpp"

#include "cockpit.hpp"
#include "gputextures.hpp"

#include <chrono>
#include <cmath>
#include <stdexcept>

#include "fmt.hpp"
#include "navmath.hpp"
#include "theme.hpp"
#include "steampunk.hpp"

namespace ksphmi {

using namespace theme;

namespace {

long long py_round(double v) { return fmt::round_half_even(v); }
float rnd(double v) { return static_cast<float>(py_round(v)); }
long long pymod(long long a, long long b) { return ((a % b) + b) % b; }

std::string upper(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

std::string sprite_key(const std::string& text, bool heading, bool sky) {
    return text + (heading ? "|b" : "|n") + (sky ? "|s" : "|g");
}

}  // namespace

Navball::Navball() {
    for (int pitch = -90; pitch < 90; pitch += 10)
        for (int heading = 0; heading < 360; heading += 10) {
            Cell cell;
            cell.v[0] = globe(pitch, heading);
            cell.v[1] = globe(pitch + 10, heading);
            cell.v[2] = globe(pitch + 10, heading + 10);
            cell.v[3] = globe(pitch, heading + 10);
            cell.color = pitch >= 0 ? SKY : GROUND;
            cells_.push_back(cell);
        }
    Line equator{{}, 2};
    for (int h = 0; h <= 360; h += 3) equator.points.push_back(globe(0, h));
    lines_.push_back(equator);
    // Stock-style broken parallels distinguish the +/-45 degree bands from the local five-degree ladder ticks.
    // Gaps fall halfway between meridians, leaving space for the bold compass bearings printed there.
    for (int pitch : {-45, 45})
        for (int heading = 0; heading < 360; heading += 45) {
            Line l{{}, 1};
            for (int offset = 28; offset < 63; offset += 2) l.points.push_back(globe(pitch, heading + offset));
            lines_.push_back(l);
        }
    // Local pitch ladders: long numbered ten-degree ticks and short five-degree ticks.
    for (int pitch = -85; pitch < 86; pitch += 5) {
        if (pitch == 0) continue;
        double half_width = pitch % 10 == 0 ? 4.5 : 2.5;
        for (int heading = 0; heading < 360; heading += 45) {
            Line l{{}, pitch % 10 == 0 ? 2 : 1};
            for (int i = -4; i < 5; ++i) l.points.push_back(globe(pitch, heading + half_width * i / 4));
            lines_.push_back(l);
        }
    }
    for (int heading = 0; heading < 360; heading += 45) {
        Line l{{}, 1};
        for (int p = -90; p < 91; p += 2) l.points.push_back(globe(p, heading));
        lines_.push_back(l);
    }
    // Like the stock NavBall, a broken meridian runs through each compass bearing, halfway between two columns:
    // 3-degree dashes every 6 degrees, interrupted around the bearing labels on the horizon and +/-45 bands.
    for (int heading = 0; heading < 360; heading += 45)
        for (int p = -84; p < 84; p += 6) {
            bool near_label = false;
            for (int band : {5, 45, -45}) near_label = near_label || (p + 3 > band - 5 && p < band + 5);
            if (near_label) continue;
            Line l{{}, 1};
            for (int q = p; q <= p + 3; ++q) l.points.push_back(globe(q, heading + 22.5));
            lines_.push_back(l);
        }
    // Separate heading and pitch labels: the bold compass bearings sit halfway between two meridian columns (user,
    // 2026-11-16: on the column they crowded its line, ticks and pitch numbers), while the numbers flanking each
    // column measure degrees above/below the horizon. Horizon bearings are lifted 5 degrees into the blue
    // hemisphere so their backgrounds never straddle the brown ground, including when inverted.
    for (int p : {5, 45, -45})
        for (int h = 0; h < 360; h += 45) labels_.push_back({std::to_string(h), double(p), h + 22.5, true});
    for (int p = -80; p < 81; p += 10) {
        if (p == 0) continue;
        for (int h = 0; h < 360; h += 45)
            for (int offset : {-7, 7})
                labels_.push_back({std::to_string(p), double(p), double(pymod(h + offset, 360)), false});
    }
}

Navball::~Navball() {
    if (label_atlas_) gpu::destroy(label_atlas_);
    if (lighting_) gpu::destroy(lighting_);
}

void Navball::build_labels(Canvas& c) {
    // Knock out the grid under the numerals, like the stock texture: each label is white text on its
    // hemisphere's colour, composed once into one atlas.
    int px = std::max(8, static_cast<int>(2.3 * c.u));
    if (label_atlas_ && label_px_ == px && renderer_ == c.renderer() && label_font_ == c.font_path()) return;
    if (label_atlas_) gpu::destroy(label_atlas_);
    label_atlas_ = nullptr;
    sprites_.clear();
    renderer_ = c.renderer();
    label_px_ = px;
    label_font_ = c.font_path();
    Font& normal = c.font_px(px, false);
    Font& bold = c.font_px(px, true);
    struct Item {
        std::string key;
        SDL_Surface* surface;
    };
    std::vector<Item> items;
    for (const Label& l : labels_) {
        bool sky = l.pitch >= 0;
        std::string key = sprite_key(l.text, l.is_heading, sky);
        bool seen = false;
        for (const auto& it : items) seen = seen || it.key == key;
        if (seen) continue;
        TTF_Font* f = (l.is_heading ? bold : normal).ttf();
        SDL_Surface* glyph = TTF_RenderUTF8_Blended(f, l.text.c_str(), SDL_Color{WHITE.r, WHITE.g, WHITE.b, 255});
        if (!glyph) continue;
        SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, glyph->w, TTF_FontHeight(f), 32, SDL_PIXELFORMAT_ARGB8888);
        Color bg = sky ? SKY : GROUND;
        SDL_FillRect(s, nullptr, SDL_MapRGBA(s->format, bg.r, bg.g, bg.b, 255));
        SDL_SetSurfaceBlendMode(glyph, SDL_BLENDMODE_BLEND);
        SDL_BlitSurface(glyph, nullptr, s, nullptr);
        SDL_FreeSurface(glyph);
        items.push_back({key, s});
    }
    int width = 512, x = 1, y = 1, shelf = 0;
    std::vector<SDL_Rect> places;
    for (const auto& it : items) {
        if (x + it.surface->w + 1 > width) x = 1, y += shelf + 1, shelf = 0;
        places.push_back({x, y, it.surface->w, it.surface->h});
        x += it.surface->w + 1;
        shelf = std::max(shelf, it.surface->h);
    }
    atlas_w_ = width;
    atlas_h_ = y + shelf + 1;
    SDL_Surface* atlas = SDL_CreateRGBSurfaceWithFormat(0, atlas_w_, atlas_h_, 32, SDL_PIXELFORMAT_ARGB8888);
    SDL_FillRect(atlas, nullptr, 0);
    for (size_t i = 0; i < items.size(); ++i) {
        SDL_SetSurfaceBlendMode(items[i].surface, SDL_BLENDMODE_NONE);
        SDL_Rect dst = places[i];
        SDL_BlitSurface(items[i].surface, nullptr, atlas, &dst);
        sprites_[items[i].key] = {places[i]};
        SDL_FreeSurface(items[i].surface);
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    label_atlas_ = gpu::from_surface(c.renderer(), atlas);
    SDL_FreeSurface(atlas);
    if (label_atlas_) {
        SDL_SetTextureBlendMode(label_atlas_, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(label_atlas_, SDL_ScaleModeLinear);
    }
}

void Navball::build_lighting(Canvas& c, int size, double radius) {
    // Fixed screen-space light: sphere normals give volume while the attitude rotates underneath. Computed once
    // per size (shade and highlight merged into one straight-alpha layer), never in the frame loop.
    if (lighting_ && lighting_size_ == size && lighting_radius_ == radius && renderer_ == c.renderer()) return;
    if (lighting_) gpu::destroy(lighting_);
    lighting_size_ = size;
    lighting_radius_ = radius;
    std::vector<uint32_t> pixels(static_cast<size_t>(size) * size, 0);
    for (int iy = 0; iy < size; ++iy) {
        double y = (iy + .5 - size / 2.0) / radius;
        for (int ix = 0; ix < size; ++ix) {
            double x = (ix + .5 - size / 2.0) / radius;
            double squared = x * x + y * y;
            if (squared >= 1) continue;
            double z = std::sqrt(1 - squared);
            double diffuse = std::max(0.0, -.35 * x - .42 * y + .837 * z);
            double brightness = std::max(.26, .40 + .60 * diffuse - .13 * (1 - z) * (1 - z));
            double shade = py_round(255 * (1 - brightness)) / 255.0;
            double reflection = std::pow(std::max(0.0, -.28 * x - .37 * y + .885 * z), 28);
            double shine = py_round(38 * reflection) / 255.0;
            double a = 1 - (1 - shade) * (1 - shine);
            if (a <= 0) continue;
            auto ch = [&](double v) { return static_cast<uint32_t>(std::lround(std::min(255.0, v * shine / a))); };
            uint32_t alpha = static_cast<uint32_t>(std::lround(a * 255));
            pixels[static_cast<size_t>(iy) * size + ix] = alpha << 24 | ch(230) << 16 | ch(242) << 8 | ch(255);
        }
    }
    lighting_ = gpu::create(c.renderer(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, size, size);
    if (!lighting_) return;
    SDL_UpdateTexture(lighting_, nullptr, pixels.data(), size * 4);
    SDL_SetTextureBlendMode(lighting_, SDL_BLENDMODE_BLEND);
}

void Navball::symbol(Canvas& c, const std::string& kind, Color color, float x, float y, float s) {
    float w = std::max(1.0f, rnd(s * 0.17));
    auto seg = [&](double a, double r0, double r1) {
        c.line({x + static_cast<float>(r0 * std::cos(a)), y + static_cast<float>(r0 * std::sin(a))},
               {x + static_cast<float>(r1 * std::cos(a)), y + static_cast<float>(r1 * std::sin(a))}, w, color);
    };
    if (kind == "prograde" || kind == "retrograde") {
        c.ring(x, y, s * .58f, w, color);
        if (kind == "retrograde") {
            for (int dx : {-1, 1})
                c.line({x - dx * s * .42f, y - s * .42f}, {x + dx * s * .42f, y + s * .42f}, w, color);
        } else {
            c.circle(x, y, std::max(1.0f, s * .13f), color);
        }
        for (int angle : {-90, 30, 150}) seg(radians(angle), s * .6, s);
    } else if (kind == "normal" || kind == "anti_normal") {
        std::vector<Pt> p = {{x, y - s}, {x + s * .87f, y + s * .5f}, {x - s * .87f, y + s * .5f}};
        if (kind == "anti_normal")
            for (Pt& q : p) q.y = 2 * y - q.y;
        c.polyline(p, true, w, color);
        c.circle(x, y, std::max(1.0f, s * .15f), color);
    } else if (kind == "radial" || kind == "anti_radial") {
        c.ring(x, y, s * .65f, w, color);
        for (int angle = 0; angle < 360; angle += 90) seg(radians(angle), s * .7, s * 1.1);
        if (kind == "anti_radial") {
            c.line({x - s * .4f, y - s * .4f}, {x + s * .4f, y + s * .4f}, w, color);
            c.line({x - s * .4f, y + s * .4f}, {x + s * .4f, y - s * .4f}, w, color);
        }
    } else if (kind == "target" || kind == "anti_target") {
        c.ring(x, y, s * .55f, w, color);
        c.line({x - s, y}, {x + s, y}, w, color);
        c.line({x, y - s}, {x, y + s}, w, color);
        if (kind == "anti_target") c.line({x - s * .7f, y - s * .7f}, {x + s * .7f, y + s * .7f}, w, color);
    } else if (kind == "maneuver") {
        c.ring(x, y, s * .6f, w, color);
        for (int a = 0; a < 360; a += 120) seg(radians(a), s * .6, s * 1.15);
    }
}

Quat Navball::smooth(const Quat& shown, const Quat& target, double dt) {
    if (!(dt > 0) || angle_between(shown, target) > SNAP_DEG) return target;
    return slerp(shown, target, 1 - std::exp(-dt / SMOOTHING_S));
}

Navball::Globe Navball::globe_geometry(const Canvas& c, const Rect& rect, bool classic, bool flight_deck) {
    // The main screen's portrait INSTRUMENTS (two displays): the NavBall spans the width, so the globe grows with the
    // height and stays centred between the readout columns.
    const bool tall = main_portrait(c);
    Globe g{rect.centerx() - (tall ? 0.0 : 1.8 * c.u), rect.y + rect.h * .46,
            tall ? std::min(rect.h * .33, rect.w * .24) : std::min(rect.h * .31, rect.w * .31)};
    if (flight_deck) return Globe{double(rect.centerx()), rect.y + rect.h * .46, tall ? std::min(rect.h * .36, rect.w * .24) : std::min(rect.h * .335, rect.w * .28)};
    if (!classic) return g;
    // Above the globe: the speed box (5.4u) and .3u; below it: the HDG caption (.9u + about 3.4u), a 1.4u gap and
    // the SAS MODE row 8.5u above the bottom. A short panel shrinks the globe until both fit.
    const double above = 5.7 * c.u, below = (.9 + 3.4 + 1.4 + 8.5) * c.u;
    g.r = std::max(std::min(g.r, (rect.h - above - below) / 2), 4 * c.u);
    g.cy = std::clamp(g.cy, rect.y + g.r + above, rect.bottom() - g.r - below);
    return g;
}

Rect Navball::sas_gadget(const Canvas& c, const Rect& rect, int i) {
    const double u = c.u, gap = .4 * u, y = rect.bottom() - 8.5 * u;
    const double width = std::min(6.1 * u, (rect.w - 4 * u - 9 * gap) / 10);
    const double start = rect.centerx() - (10 * width + 9 * gap) / 2;
    return Rect::f(start + i * (width + gap), y, width, 2.7 * u);
}

const std::vector<std::pair<const char*, const char*>>& Navball::sas_modes() {
    static const std::vector<std::pair<const char*, const char*>> modes = {
        {"stability_assist", "HOLD"}, {"prograde", "PRO"}, {"retrograde", "RET"}, {"normal", "N+"},
        {"anti_normal", "N-"},        {"radial", "R+"},    {"anti_radial", "R-"}, {"target", "TGT"},
        {"anti_target", "ANTI"},      {"maneuver", "NODE"}};
    return modes;
}

void Navball::draw(Canvas& c, const Rect& rect, const std::optional<Navigation>& nav) {
    const double u = c.u;
    if (chrome) {
        panel(c, rect);
        c.text("NAVBALL", 2.6, {122, 140, 164}, rect.x + 1.8 * u, rect.y + 1.8 * u);
    }
    if (!nav) {
        animating_ = false;
        last_nav_.reset();
        if (chrome) c.text("Attitude unavailable", 3.4, WHITE, rect.centerx(), rect.centery(), Anchor::Center);
        return;
    }
    const Navigation& n = *nav;
    advance(n.rotation);
    last_nav_ = n, last_rect_ = rect, last_chrome_ = chrome;
    last_font_ = c.font_path();
    if (before_globe) before_globe(globe_square(c, rect, chrome, flight_deck));
    attitude_layer(c, rect, n);
}

void Navball::advance(const Quat& target) {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (hold) {
        shown_ = *hold, shown_at_ = now, animating_ = true;
        return;
    }
    if (stale && shown_at_ >= 0) {  // frozen: no interpolation towards an old sample
        shown_at_ = now, animating_ = false;
        return;
    }
    shown_ = shown_at_ < 0 ? target : smooth(shown_, target, now - shown_at_);
    shown_at_ = now;
    animating_ = angle_between(shown_, target) > 0.05;
}

Rect Navball::globe_square(const Canvas& c, const Rect& rect, bool classic, bool flight_deck) {
    const Globe g = globe_geometry(c, rect, classic, flight_deck);
    const int size = static_cast<int>(std::ceil(2 * g.r + 4));
    const double origin = size / 2.0;
    return Rect(static_cast<int>(g.cx - origin), static_cast<int>(g.cy - origin), size, size);
}

bool Navball::redraw(Canvas& c) {
    if (!last_nav_) return false;
    TypefaceScope face(c, last_font_);
    advance(last_nav_->rotation);
    const bool keep = chrome;
    chrome = last_chrome_;
    attitude_layer(c, last_rect_, *last_nav_);
    chrome = keep;
    return true;
}

void Navball::attitude_layer(Canvas& c, const Rect& rect, const Navigation& n) {
    const double u = c.u;
    const Globe g = globe_geometry(c, rect, chrome, flight_deck);
    const double radius = g.r;
    const double cx = g.cx, cy = g.cy;
    Basis axes;
    try {
        axes = basis(shown_);
    } catch (const std::invalid_argument&) {  // a zero quaternion: show the globe level rather than nothing
        axes = basis(Quat{0, 0, 0, 1});
    }
    const double r = radius;
    // The ball is composed at an integer offset (whole-pixel blit of its surface).
    const Rect square = globe_square(c, rect, chrome, flight_deck);
    const int size = square.w, bx = square.x, by = square.y;
    const double origin = size / 2.0;
    auto point = [&](const Vec3& v) { return Pt{static_cast<float>(bx + origin + v.x * r), static_cast<float>(by + origin + v.y * r)}; };

    const Rect previous_clip = c.clip();
    c.set_clip(previous_clip.clip(Rect(bx, by, size, size)));
    std::vector<Vec3> projected_cell(4);
    std::vector<Pt> pts;
    if (wire) c.circle(float(cx), float(cy), float(r), wire->bg);  // clears the disc: nothing is filled
    if (wire && wire->disc) wire->disc(c, cx, cy, r, axes);
    for (const Cell& cell : cells_) {
        if (wire) break;
        for (int i = 0; i < 4; ++i) projected_cell[i] = projected(cell.v[i], axes);
        auto vertices = front_polygon(projected_cell);
        if (vertices.size() < 3) continue;
        pts.clear();
        for (const Vec3& v : vertices) pts.push_back(point(v));
        c.polygon(pts, cell.color, false);
    }
    auto stroke_line = [&](const std::vector<Pt>& segment, int width) {
        if (segment.size() < 2) return;
        float stroke = std::max(1.0f, rnd(width * .13 * u));
        c.polyline(segment, false, stroke, INK);
    };
    if (wire && !wire->disc) {
        if (wire_lines_.empty()) {
            for (int pitch = -80; pitch <= 60; pitch += 10) {
                if (pitch == 0 || (pitch > 0 && pitch % 30 != 0)) continue;
                Line l{{}, pitch % 30 == 0 ? 2 : 1};
                for (int h = 0; h <= 360; h += 4) l.points.push_back(globe(pitch, h));
                wire_lines_.push_back(l);
            }
            for (int heading = 15; heading < 360; heading += 15) {  // half meridians: the ground's denser net
                if (heading % 45 == 0) continue;
                Line l{{}, 1};
                for (int p = -90; p <= 0; p += 3) l.points.push_back(globe(p, heading));
                wire_lines_.push_back(l);
            }
        }
        const float thin = std::max(1.0f, rnd(.1 * u)), bold = std::max(2.0f, rnd(.28 * u));
        std::vector<Pt> segment;
        auto net = [&](const Line& line, Color ink, float width) {
            segment.clear();
            for (const Vec3& vector : line.points) {
                const Vec3 v = projected(vector, axes);
                if (v.z >= .005) segment.push_back(point(v));
                else {
                    if (segment.size() > 1) c.polyline(segment, false, width, ink);
                    segment.clear();
                }
            }
            if (segment.size() > 1) c.polyline(segment, false, width, ink);
        };
        auto net_all = [&](const std::vector<Line>& lines, bool own) {
            for (size_t i = 0; i < lines.size(); ++i) {
                if (!own && i == 0) continue;  // the horizon goes last, over the net
                segment.clear();
                net(lines[i], lines[i].width > 1 ? wire->strong : wire->net, thin);
            }
        };
        net_all(wire_lines_, true);
        net_all(lines_, false);
        net(lines_[0], wire->horizon, bold);
        // Pitch numbers and bearings: plain upright text where the sprites would be, faded out towards the limb.
        // Not reported to the layout hooks: they move with the globe and cross the net on purpose.
        auto on_text = std::move(c.on_text);
        auto on_layout = std::move(c.on_layout_text);
        auto* log = c.text_log;
        c.on_text = nullptr, c.on_layout_text = nullptr, c.text_log = nullptr;
        for (const Label& l : labels_) {
            const auto projection = label_projection(l.pitch, l.heading, axes);
            if (!projection || projection->alpha < 150) continue;
            // every 30 degrees of pitch only: plain text at every 10 crowded the net
            if (!l.is_heading && int(std::lround(std::fabs(l.pitch))) % 30 != 0) continue;
            const Pt centre = point(projection->v);
            c.text(l.text, l.is_heading ? 2.0f : 1.6f, l.is_heading ? wire->bearing : wire->label, centre.x, centre.y,
                   Anchor::Center);
        }
        c.on_text = std::move(on_text), c.on_layout_text = std::move(on_layout), c.text_log = log;
    }
    std::vector<Pt> segment;
    // Every skin draws the same full markings (meridians, pitch ladders, bearings and labels). The Apollo
    // Flight Deck once drew a single local ladder with sparse meridians: incomplete beside Classic and
    // Steampunk, and a fan pointing anywhere with the nose straight up (user, 2026-11-16).
    for (const Line& line : lines_) {
        if (wire) break;
        segment.clear();
        for (const Vec3& vector : line.points) {
            Vec3 v = projected(vector, axes);
            if (v.z >= .005) {
                segment.push_back(point(v));
            } else {
                stroke_line(segment, line.width);
                segment.clear();
            }
        }
        stroke_line(segment, line.width);
    }
    if (!wire) build_labels(c);
    if (label_atlas_ && !wire) {
        std::vector<SDL_Vertex> verts;
        std::vector<int> idx;
        for (const Label& l : labels_) {
            auto projection = label_projection(l.pitch, l.heading, axes);
            if (!projection) continue;
            auto it = sprites_.find(sprite_key(l.text, l.is_heading, l.pitch >= 0));
            if (it == sprites_.end()) continue;
            const SDL_Rect& src = it->second.src;
            // Foreshorten the lettering with the globe, rather than hide colliding rectangles as the ship rolls.
            double iw = std::max(1.0, static_cast<double>(py_round(src.w * projection->width)));
            double ih = std::max(1.0, static_cast<double>(py_round(src.h * projection->height)));
            Pt centre = point(projection->v);
            double a = radians(projection->angle), ca = std::cos(a), sa = std::sin(a);
            const double corners[4][2] = {{-iw / 2, -ih / 2}, {iw / 2, -ih / 2}, {iw / 2, ih / 2}, {-iw / 2, ih / 2}};
            const float uv[4][2] = {{float(src.x), float(src.y)},
                                    {float(src.x + src.w), float(src.y)},
                                    {float(src.x + src.w), float(src.y + src.h)},
                                    {float(src.x), float(src.y + src.h)}};
            int base = static_cast<int>(verts.size());
            auto alpha = static_cast<uint8_t>(projection->alpha);
            for (int k = 0; k < 4; ++k) {
                SDL_Vertex v;
                v.position = {static_cast<float>(centre.x + corners[k][0] * ca - corners[k][1] * sa),
                              static_cast<float>(centre.y + corners[k][0] * sa + corners[k][1] * ca)};
                v.color = {255, 255, 255, alpha};
                v.tex_coord = {uv[k][0] / atlas_w_, uv[k][1] / atlas_h_};
                verts.push_back(v);
            }
            for (int k : {0, 1, 2, 0, 2, 3}) idx.push_back(base + k);
        }
        if (!idx.empty())
            c.triangles(label_atlas_, verts.data(), static_cast<int>(verts.size()), idx.data(), static_cast<int>(idx.size()));
    }
    if (!wire) build_lighting(c, size, r);
    if (lighting_ && !wire) c.image(lighting_, static_cast<float>(bx), static_cast<float>(by), size, size);
    c.set_clip(previous_clip);

    const float fx = static_cast<float>(cx), fy = static_cast<float>(cy), fr = static_cast<float>(r);
    const float fu = static_cast<float>(u);
    if (chrome) {
        c.ring(fx, fy, fr + 1.7f * fu, std::max(2.0f, rnd(2.6 * u)), {91, 104, 114});
        // The arc rect is 2 * (r + 1.7u) wide, truncated to whole pixels.
        float bezel = static_cast<int>(2 * (r + 1.7 * u)) / 2.0f;
        c.arc(fx, fy, bezel, PI / 4, 5 * PI / 4, std::max(1.0f, rnd(.7 * u)), {151, 164, 171});
        c.arc(fx, fy, bezel, 5 * PI / 4, 9 * PI / 4, std::max(1.0f, rnd(.7 * u)), {48, 57, 64});
    }
    c.ring(fx, fy, fr + .25f * fu, std::max(1.0f, rnd(.25 * u)), {181, 190, 194});
    // Roll scale and fixed top index: stationary while the globe turns.
    if (!flight_deck) for (int deg = -60; deg <= 60; deg += 10) {
        double a = radians(deg - 90);
        double outer = r + 2.6 * u, inner = outer - (deg % 30 == 0 ? .9 : .5) * u;
        c.line({static_cast<float>(cx + inner * std::cos(a)), static_cast<float>(cy + inner * std::sin(a))},
               {static_cast<float>(cx + outer * std::cos(a)), static_cast<float>(cy + outer * std::sin(a))},
               std::max(1.0f, rnd(.15 * u)), INK);
    }
    c.polygon({{fx, fy - fr - 1.5f * fu}, {fx - .8f * fu, fy - fr - 3 * fu}, {fx + .8f * fu, fy - fr - 3 * fu}}, flight_deck ? WHITE : GOLD);

    const struct {
        const char* kind;
        const char* opposite;
        const std::optional<Vec3>* vector;
        Color color;
    } markers[] = {{"prograde", "retrograde", &n.prograde, GOLD},
                   {"normal", "anti_normal", &n.normal, MAGENTA},
                   {"radial", "anti_radial", &n.radial, CYAN},
                   {"target", "anti_target", &n.target, MAGENTA},
                   {"maneuver", nullptr, &n.maneuver, {65, 140, 255}}};
    for (const auto& m : markers) {
        if (!*m.vector) continue;
        auto vector = unit(**m.vector);
        if (!vector) continue;
        std::vector<std::pair<const char*, Vec3>> versions = {{m.kind, *vector}};
        if (m.opposite) versions.push_back({m.opposite, -*vector});
        for (const auto& [kind, direction] : versions) {
            Vec3 p = projected(direction, axes);
            if (p.z < .03) continue;
            // Keep the entire glyph inside the rim, even near the limb.
            double marker_size = MARKER_SIZE * u;
            double limit = std::min(.91, 1 - 1.2 * marker_size / r);
            double length = std::hypot(p.x, p.y);
            double x = p.x, y = p.y;
            if (length > limit) x = x * limit / length, y = y * limit / length;
            // Stale telemetry: drawn glyphs in the dim colour, never the game's coloured icons.
            if (wire && wire->symbol) {  // the pixel skins' sprites
                wire->symbol(c, kind, stale ? *stale : m.vector == &n.prograde ? wire->hot : wire->marker,
                             static_cast<float>(cx + x * r), static_cast<float>(cy + y * r));
                continue;
            }
            if (stale || !icons ||
                !icons->draw(c, std::string("navball.") + kind, static_cast<float>(cx + x * r), static_cast<float>(cy + y * r),
                             static_cast<float>(2.2 * marker_size)))
                symbol(c, kind, stale ? *stale : wire ? (m.vector == &n.prograde ? wire->hot : wire->marker) : m.color, static_cast<float>(cx + x * r), static_cast<float>(cy + y * r),
                       static_cast<float>(marker_size));
        }
    }
    // Fixed stock-style gold aircraft / boresight symbol with a dark outline and a centre dot.
    if (wire && wire->symbol) {
        wire->symbol(c, "level", stale ? *stale : wire->hot, fx, fy);
    } else if (stale) {  // dim, drawn, never the game's gold icon
        std::vector<Pt> wings = {{fx - 5 * fu, fy},         {fx - 2.3f * fu, fy}, {fx - .8f * fu, fy + 1.2f * fu},
                                 {fx + .8f * fu, fy + 1.2f * fu}, {fx + 2.3f * fu, fy}, {fx + 5 * fu, fy}};
        c.polyline(wings, false, std::max(3.0f, rnd(.75 * u)), {30, 32, 34});
        c.polyline(wings, false, std::max(2.0f, rnd(.35 * u)), *stale);
        c.circle(fx, fy, std::max(2.0f, .55f * fu), {30, 32, 34});
        c.circle(fx, fy, std::max(1.0f, .3f * fu), *stale);
    } else if (!icons || !icons->draw(c, "navball.level", fx, fy, 9 * fu)) {
        std::vector<Pt> wings = {{fx - 5 * fu, fy},         {fx - 2.3f * fu, fy}, {fx - .8f * fu, fy + 1.2f * fu},
                                 {fx + .8f * fu, fy + 1.2f * fu}, {fx + 2.3f * fu, fy}, {fx + 5 * fu, fy}};
        c.polyline(wings, false, std::max(3.0f, rnd(.75 * u)), {44, 30, 9});
        c.polyline(wings, false, std::max(2.0f, rnd(.35 * u)), GOLD);
        c.circle(fx, fy, std::max(2.0f, .55f * fu), {44, 30, 9});
        c.circle(fx, fy, std::max(1.0f, .3f * fu), GOLD);
    }
    if (!chrome) return;

    // Style review S-013: one title row instead of seven annotations around the bezel. Left of the heading pointer,
    // after the NAVBALL title: SPEED · <reference> 2.2u and the speed 3.4u; right of it: SAS and RCS as lit chips
    // (2.2u legends) and P / R 3.0u right-aligned. A narrow panel shrinks each side, never drops anything.
    {
        const double row = rect.y + 3.1 * u, right = rect.right() - 1.8 * u, gap = 2.0 * u;
        const double x0 = rect.x + 1.8 * u + c.text_width(c.font(2.6f), "NAVBALL") + 2.0 * u;
        const std::string pr = fmt::str("P %+.1f\xC2\xB0  R %+.1f\xC2\xB0", n.pitch, n.roll);
        const std::string caption = "SPEED \xC2\xB7 " + upper(n.speed_mode);
        const std::string speed = n.speed ? fmt::speed(*n.speed) : "-- m/s";
        const double left_w = c.text_width(c.font(2.2f), caption) + .8 * u + c.text_width(c.font(3.4f), speed);
        const double kl = std::min(1.0, (cx - gap - x0) / std::max(1.0, left_w));
        const Color label{122, 140, 164};
        const double cap_w = c.text(caption, float(2.2 * kl), label, x0, row, Anchor::MidLeft).w;
        c.text(speed, float(3.4 * kl), GREEN, x0 + cap_w + .8 * u * kl, row, Anchor::MidLeft);
        const double chip_w = 6.4 * u, chips = n.eva ? 0 : 2 * chip_w + .7 * u + 1.6 * u;
        const double right_w = chips + c.text_width(c.font(3.0f), pr);
        const double kr = std::min(1.0, (right - cx - gap) / std::max(1.0, right_w));
        const double pr_x = right - c.text(pr, float(3.0 * kr), INK, right, row, Anchor::MidRight).w;
        if (!n.eva) {  // a kerbal on EVA has neither
            const char* names[] = {"SAS", "RCS"};
            const bool on[] = {n.sas, n.rcs};
            double x = pr_x - 1.6 * u * kr - (2 * chip_w + .7 * u) * kr;
            for (int i = 0; i < 2; ++i) {
                const Rect chip = Rect::f(x, row - 1.4 * u, chip_w * kr, 2.8 * u);
                c.rounded_rect(chip, rnd(.4 * u), on[i] ? GREEN : Color{37, 46, 54});
                c.text(names[i], float(2.2 * kr), on[i] ? Color{14, 24, 10} : Color{150, 162, 170}, chip.centerx(),
                       chip.centery(), Anchor::Center);
                x += (chip_w + .7 * u) * kr;
            }
        }
    }
    // Just under the rim, so it keeps clear of the SAS mode row below at every screen size.
    c.text(fmt::str("HDG %03lld\xC2\xB0", pymod(py_round(n.heading), 360)), 2.8, GREEN, cx, cy + r + .9 * u,
           Anchor::MidTop);

    // Throttle and G-force arcs, placed like the stock navball bezel (a kerbal on EVA has no throttle).
    Color g_color = n.g_force < 5 ? GREEN : n.g_force < 10 ? Color{255, 186, 72} : Color{255, 92, 92};
    for (int side : {-1, 1}) {
        if (side == -1 && n.eva) continue;
        double value = side == -1 ? n.throttle : n.g_force, maximum = side == -1 ? 1 : 15;
        const char* label = side == -1 ? "THR" : "G";
        Color color = side == -1 ? WHITE : g_color;
        std::vector<Pt> arc;
        for (int i = 0; i < 81; ++i) {
            double angle = radians(side == -1 ? 140 + i : -40 + i);
            arc.push_back({static_cast<float>(cx + (r + 3.7 * u) * std::cos(angle)),
                           static_cast<float>(cy + (r + 3.7 * u) * std::sin(angle))});
        }
        c.polyline(arc, false, std::max(2.0f, rnd(.7 * u)), {66, 78, 85});
        if (side == 1)
            c.polyline(std::vector<Pt>(arc.begin(), arc.begin() + 20), false, std::max(2.0f, rnd(.6 * u)), {144, 64, 57});
        std::vector<std::pair<int, double>> ticks;
        if (side == -1) ticks = {{0, 140}, {100, 220}};
        else ticks = {{0, 40}, {5, 13.333}, {10, -13.333}, {15, -40}};
        for (const auto& [number, deg] : ticks) {
            double angle = radians(deg), inner = r + 3.2 * u, outer = r + 4.2 * u;
            c.line({static_cast<float>(cx + inner * std::cos(angle)), static_cast<float>(cy + inner * std::sin(angle))},
                   {static_cast<float>(cx + outer * std::cos(angle)), static_cast<float>(cy + outer * std::sin(angle))},
                   std::max(1.0f, rnd(.15 * u)), INK);
            // the main screen of two displays (1680x2520): 2.1u, the 1.5u numbers were ~10 px caps (visual QA CL-10)
            const double out = c.main_of_two ? 5.6 : 5.2;
            c.text(std::to_string(number), c.main_of_two ? 2.1 : 1.5, INK, cx + (r + out * u) * std::cos(angle),
                   cy + (r + out * u) * std::sin(angle), Anchor::Center);
        }
        long long count = std::max(1LL, std::min(80LL, py_round(value / maximum * 80)));
        std::vector<Pt> filled = side == -1 ? std::vector<Pt>(arc.begin(), arc.begin() + count + 1)
                                            : std::vector<Pt>(arc.end() - count - 1, arc.end());
        c.polyline(filled, false, std::max(2.0f, rnd(.45 * u)), color);
        double x = cx + side * (r + 5.8 * u);
        c.text(label, 2, INK, x, cy - 2 * u, Anchor::Center);
        c.text(side == -1 ? fmt::str("%lld%%", py_round(n.throttle * 100)) : fmt::str("%.1f", n.g_force), VALUE_FLOOR, color, x,
               cy + 1 * u, Anchor::Center);
    }
    if (n.node_remaining) {
        // Below the title row only (S-013); the remaining delta-v is in the NODE line at the bottom.
        std::vector<Pt> arc;
        const float below = float(rect.y + 5.4 * u);
        for (int i = 0; i < 101; ++i) {
            const Pt p{static_cast<float>(cx + (r + 8 * u) * std::cos(radians(-70 + i))),
                       static_cast<float>(cy + (r + 8 * u) * std::sin(radians(-70 + i)))};
            if (p.y >= below) arc.push_back(p);
        }
        if (arc.size() < 2) arc = {{float(cx + r + 8 * u), float(cy)}, {float(cx + r + 8 * u), float(cy + 1)}};
        c.polyline(arc, false, std::max(2.0f, rnd(.6 * u)), {57, 71, 53});
        double remaining = std::max(0.0, *n.node_remaining);
        double dv = n.node_dv && *n.node_dv != 0 ? *n.node_dv : remaining;
        double fraction = std::min(1.0, remaining / std::max(dv, 1.0));
        const long long count = std::max(1LL, py_round(double(arc.size() - 1) * fraction));
        c.polyline(std::vector<Pt>(arc.end() - count - 1, arc.end()), false, std::max(2.0f, rnd(.4 * u)), GREEN);
    }
    // SAS mode gadgets follow the game's selected mode; a click picks that mode as COCKPIT's buttons do (R-010,
    // instrument_buttons()). A kerbal on EVA has no SAS and cannot plan maneuvers: neither the gadgets nor
    // "NO MANEUVER NODE" are shown.
    if (n.eva && !n.node_remaining && !n.node_dv) return;
    const auto& modes = sas_modes();
    for (int i = 0; i < 10 && !n.eva; ++i) {
        const Rect button = sas_gadget(c, rect, i);
        bool active = n.sas && n.sas_mode == modes[i].first;
        // D-007: on the main screen of two displays (no touch) an unlit mode is a dark lamp, not a raised button
        const bool lamp = c.main_of_two;
        c.rounded_rect(button, std::max(1.0f, rnd(.3 * u)),
                       active ? Color{62, 91, 63} : lamp ? Color{10, 14, 20} : Color{37, 46, 54});
        // larger on the main screen of two displays (CL-10: ~11 px caps), as long as the legend fits its gadget
        float units = 1.6f;
        if (lamp)
            for (float want = 2.2f; want > units; want -= .1f)
                if (c.text_width(c.font(want), modes[i].second) <= button.w - .8 * u) {
                    units = want;
                    break;
                }
        c.text(modes[i].second, units, active ? GREEN : lamp ? Color{122, 140, 164} : INK, button.centerx(), button.centery(),
               Anchor::Center);
    }
    if (n.node_remaining) {
        double remaining = std::max(*n.node_remaining, 0.0);
        double total = std::max(n.node_dv && *n.node_dv != 0 ? *n.node_dv : remaining, 1.0);
        Rect bar = Rect::f(rect.x + 2 * u, rect.bottom() - 5.2 * u, rect.w - 4 * u, .6 * u);
        c.rect(bar, {53, 65, 62});
        c.rect(Rect(bar.x, bar.y, static_cast<int>(bar.w * std::min(1.0, remaining / total)), bar.h), GREEN);
        std::string burn = n.burn_seconds ? fmt::duration(*n.burn_seconds) : "--";
        std::string countdown = n.node_time ? fmt::countdown(*n.node_time) : "--";  // "T-9:39"
        // R-006: node data at the 2.2u value floor; both lines move up to keep inside the panel.
        c.text("NODE " + fmt::speed(remaining) + "   " + countdown + "   EST BURN " + burn, VALUE_FLOOR, GREEN,
               rect.centerx(), rect.bottom() - 4.3 * u, Anchor::MidTop);
        if (n.burn_seconds && n.node_time)
            c.text("START IN " + fmt::mmss(*n.node_time - *n.burn_seconds / 2), VALUE_FLOOR, INK, rect.centerx(),
                   rect.bottom() - 2.0 * u, Anchor::MidTop);
    } else if (n.node_dv) {  // known node, no burn progress estimate
        c.text("NODE " + fmt::speed(*n.node_dv) + "   " + (n.node_time ? fmt::countdown(*n.node_time) : "--"),
               VALUE_FLOOR, GREEN, rect.centerx(), rect.bottom() - 4.3 * u, Anchor::MidTop);
    } else {
        c.text("NO MANEUVER NODE", 2.1, {108, 126, 141}, rect.centerx(), rect.bottom() - 3.8 * u, Anchor::MidTop);
    }
}

}  // namespace ksphmi
