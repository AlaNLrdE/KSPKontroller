#include "canvas.hpp"
#include "gputextures.hpp"

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <stdexcept>

#include "log.hpp"
#include "pixfont.hpp"

namespace ksphmi {

namespace {

constexpr float TAU = 6.28318530717958647692f;

int segments_for(float radius, double sweep = TAU) {
    int n = static_cast<int>(std::ceil(std::sqrt(std::max(radius, 1.0f)) * 4.0 * sweep / TAU)) + 6;
    return std::max(6, std::min(n, 180));
}

Color transparent(Color c) { return {c.r, c.g, c.b, 0}; }

bool file_exists(const std::string& p) {
    std::ifstream f(p);
    return f.good();
}

}  // namespace

// =============================================================================================== UTF-8
std::vector<uint32_t> utf8_decode(const std::string& s) {
    std::vector<uint32_t> out;
    for (size_t i = 0; i < s.size();) {
        auto b = static_cast<unsigned char>(s[i]);
        int extra = b < 0x80 ? 0 : (b >> 5) == 6 ? 1 : (b >> 4) == 14 ? 2 : (b >> 3) == 30 ? 3 : -1;
        if (extra < 0 || i + static_cast<size_t>(extra) >= s.size() + (extra == 0)) {
            out.push_back(0xFFFD);
            ++i;
            continue;
        }
        uint32_t cp = extra == 0 ? b : b & (0x3F >> extra);
        bool ok = true;
        for (int k = 1; k <= extra; ++k) {
            auto c = static_cast<unsigned char>(s[i + k]);
            if ((c & 0xC0) != 0x80) ok = false;
            cp = (cp << 6) | (c & 0x3F);
        }
        out.push_back(ok ? cp : 0xFFFD);
        i += ok ? static_cast<size_t>(extra) + 1 : 1;
    }
    return out;
}

std::string find_font() {
    if (const char* env = std::getenv("KSPHMI_FONT"))
        if (*env) return env;
    for (const char* p : {"/usr/share/fonts/truetype/freefont/FreeSansBold.ttf",
                          "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
                          "/System/Library/Fonts/Supplemental/Arial Bold.ttf"})
        if (file_exists(p)) return p;
#if defined(__EMSCRIPTEN__)
    // The web bundle preloads FreeSansBold at its Linux path when the build had it (./ci build_hmi_web), else this.
    if (file_exists("/app/assets/fonts/RobotoCondensed-SemiBold.ttf")) return "/app/assets/fonts/RobotoCondensed-SemiBold.ttf";
#endif
#if defined(_WIN32)
    // MSYS2 ships no FreeSans: Windows' own Arial Bold (./ci points KSPHMI_FONT at FreeSansBold when it has one).
    for (const char* p : {"C:/Windows/Fonts/arialbd.ttf", "C:/Windows/Fonts/segoeuib.ttf"})
        if (file_exists(p)) return p;
#endif
    return "/usr/share/fonts/truetype/freefont/FreeSansBold.ttf";
}

// =============================================================================================== Font
Font::Font(SDL_Renderer* renderer, const std::string& path, int px, bool bold) : renderer_(renderer), px_(px) {
    // Font sizes are nominal pixel sizes (size units * u): the point size is 0.6875 of them (the layout was tuned
    // that way). Capitals come out at about 0.485 of the size, Crimson Pro 0.40 (see type_ramp in canvas.hpp).
    font_ = TTF_OpenFont(path.c_str(), std::max(1, static_cast<int>(px * 0.6875)));
    if (!font_) throw std::runtime_error("cannot open font " + path + ": " + TTF_GetError());
    if (bold) TTF_SetFontStyle(font_, TTF_STYLE_BOLD);
    TTF_SetFontKerning(font_, 1);
    height_ = TTF_FontHeight(font_);
    // Room for ~160 glyphs; non-power-of-two textures are fine on the Pi's V3D and in software.
    atlas_w_ = atlas_h_ = std::min(4096, static_cast<int>(std::ceil(10.6 * height_)) + 4);
    atlas_ = gpu::create(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, atlas_w_, atlas_h_);
    if (!atlas_) throw std::runtime_error(std::string("cannot create the glyph atlas: ") + SDL_GetError());
    SDL_SetTextureBlendMode(atlas_, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(atlas_, SDL_ScaleModeNearest);
    std::vector<uint32_t> zero(static_cast<size_t>(atlas_w_) * 64, 0);
    for (int y = 0; y < atlas_h_; y += 64) {
        SDL_Rect r{0, y, atlas_w_, std::min(64, atlas_h_ - y)};
        SDL_UpdateTexture(atlas_, &r, zero.data(), atlas_w_ * 4);
    }
}

Font::Font(SDL_Renderer* renderer, int face, int scale)
    : renderer_(renderer), face_(std::clamp(face, 0, 2)), scale_(std::max(1, scale)) {
    const pixfont::Metrics m = pixfont::metrics(pixfont::Face(face_));
    height_ = m.h * scale_;
    px_ = height_;
    atlas_w_ = atlas_h_ = 16 * (m.w * scale_ + 1) + 2;  // room for ~200 glyphs
    atlas_ = gpu::create(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, atlas_w_, atlas_h_);
    if (!atlas_) throw std::runtime_error(std::string("cannot create the glyph atlas: ") + SDL_GetError());
    SDL_SetTextureBlendMode(atlas_, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(atlas_, SDL_ScaleModeNearest);
    std::vector<uint32_t> zero(static_cast<size_t>(atlas_w_) * atlas_h_, 0);
    SDL_UpdateTexture(atlas_, nullptr, zero.data(), atlas_w_ * 4);
}

Font::~Font() {
    if (atlas_) gpu::destroy(atlas_);
    if (font_) TTF_CloseFont(font_);
}

int Font::kerning(uint32_t previous, uint32_t current) const {
    if (!font_) return 0;
    return TTF_GetFontKerningSizeGlyphs32(font_, previous, current);
}

const Font::Glyph& Font::glyph(uint32_t cp) {
    auto it = glyphs_.find(cp);
    if (it != glyphs_.end()) return it->second;
    if (!font_) {  // a bitmap face: white dots, `scale_` px each; a box for a character the face lacks
        const pixfont::Face face = pixfont::Face(face_);
        const pixfont::Metrics m = pixfont::metrics(face);
        const uint32_t shown = pixfont::folded(face, cp);
        if (shown != cp) return glyphs_[cp] = glyph(shown);
        Glyph g;
        g.advance = m.advance * scale_;
        const int gw = m.w * scale_, gh = m.h * scale_;
        if (cp != ' ') {
            if (pen_x_ + gw + 1 > atlas_w_) pen_x_ = 1, pen_y_ += gh + 1;
            if (pen_y_ + gh + 1 > atlas_h_) return glyphs_[cp] = cp == '?' ? g : glyph('?');
            std::vector<uint32_t> px(static_cast<size_t>(gw) * gh, 0);
            for (int y = 0; y < gh; ++y) {
                const uint8_t bits = pixfont::row(face, cp, y / scale_);
                for (int x = 0; x < gw; ++x)
                    if (bits & (1 << (m.w - 1 - x / scale_))) px[static_cast<size_t>(y) * gw + x] = 0xffffffffu;
            }
            g.src = {pen_x_, pen_y_, gw, gh};
            SDL_UpdateTexture(atlas_, &g.src, px.data(), gw * 4);
            pen_x_ += gw + 1;
        }
        return glyphs_[cp] = g;
    }
    if (cp != '?' && !TTF_GlyphIsProvided32(font_, cp)) return glyphs_[cp] = glyph('?');
    Glyph g;
    int minx = 0, maxx = 0, miny = 0, maxy = 0, advance = 0;
    TTF_GlyphMetrics32(font_, cp, &minx, &maxx, &miny, &maxy, &advance);
    g.advance = advance;
    g.xoff = std::min(0, minx);  // a one-glyph rendering starts at the leftmost ink when it overhangs the pen
    SDL_Surface* s = (cp == ' ') ? nullptr : TTF_RenderGlyph32_Blended(font_, cp, SDL_Color{255, 255, 255, 255});
    if (s) {
        SDL_Surface* argb = s->format->format == SDL_PIXELFORMAT_ARGB8888 ? s
                                                                          : SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_ARGB8888, 0);
        if (pen_x_ + argb->w + 1 > atlas_w_) {
            pen_x_ = 1;
            pen_y_ += shelf_h_ + 1;
            shelf_h_ = 0;
        }
        if (argb->w + 2 <= atlas_w_ && pen_y_ + argb->h + 1 <= atlas_h_) {
            g.src = {pen_x_, pen_y_, argb->w, argb->h};
            SDL_UpdateTexture(atlas_, &g.src, argb->pixels, argb->pitch);
            pen_x_ += argb->w + 1;
            shelf_h_ = std::max(shelf_h_, argb->h);
        } else if (cp != '?') {  // atlas full: show a placeholder rather than nothing
            if (argb != s) SDL_FreeSurface(argb);
            SDL_FreeSurface(s);
            return glyphs_[cp] = glyph('?');
        }
        if (argb != s) SDL_FreeSurface(argb);
        SDL_FreeSurface(s);
    }
    return glyphs_[cp] = g;
}

// =============================================================================================== Canvas
Canvas::Canvas(SDL_Renderer* renderer, int width, int height, bool antialias, std::string font_path)
    : w(width), h(height), u(height / 100.0), renderer_(renderer), aa_(antialias), font_path_(std::move(font_path)),
      clip_(0, 0, width, height) {
    if (!TTF_WasInit() && TTF_Init() != 0) throw std::runtime_error(std::string("TTF_Init: ") + TTF_GetError());
    if (!file_exists(font_path_)) throw std::runtime_error("font not found: " + font_path_ + " (apt install fonts-freefont-ttf, or set KSPHMI_FONT)");
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    SDL_RenderSetClipRect(renderer_, nullptr);
    vertices_.reserve(1 << 16);
    indices_.reserve(1 << 17);
}

Canvas::~Canvas() {
    fonts_.clear();
    if (pixel_tex_) gpu::destroy(pixel_tex_);
}

void Canvas::flush() {
    if (!indices_.empty()) {
        // SDL's software rasteriser blends each triangle through a temporary surface: opaque untextured
        // batches (everything drawn without anti-aliasing) are written directly instead.
        // Untextured geometry takes the renderer's draw blend mode, captured when SDL queues the call: set it for
        // every batch. Assuming BLEND was still set let a NONE left behind by a render-target clear (VESSEL 3D,
        // MAP VIEW sphere caches) turn every later translucent shape opaque on the GPU renderers (the Pi,
        // 2026-12-04: a solid Tracking Station sweep); the software path happened to reset it on its next opaque batch.
        bool direct = !aa_ && !batch_texture_ && batch_opaque_;
        SDL_SetRenderDrawBlendMode(renderer_, direct ? SDL_BLENDMODE_NONE : blend_);
        SDL_RenderGeometry(renderer_, batch_texture_, vertices_.data(), static_cast<int>(vertices_.size()),
                           indices_.data(), static_cast<int>(indices_.size()));
        if (direct) SDL_SetRenderDrawBlendMode(renderer_, blend_);
    }
    vertices_.clear();
    indices_.clear();
    batch_opaque_ = true;
}

void Canvas::begin(SDL_Texture* texture, int vertices, int indices) {
    if (texture != batch_texture_ || vertices_.size() + static_cast<size_t>(vertices) > 60000) {
        flush();
        batch_texture_ = texture;
    }
    (void)indices;
}

int Canvas::vertex(float x, float y, Color c, float tu, float tv) {
    SDL_Vertex v;
    v.position = {x, y};
    v.color = {c.r, c.g, c.b, c.a};
    v.tex_coord = {tu, tv};
    batch_opaque_ = batch_opaque_ && c.a == 255;
    vertices_.push_back(v);
    return static_cast<int>(vertices_.size()) - 1;
}

void Canvas::tri(int a, int b, int c) {
    indices_.push_back(a);
    indices_.push_back(b);
    indices_.push_back(c);
}

namespace {
double luminance(Color c) { return .3 * c.r + .59 * c.g + .11 * c.b; }
bool same_rgb(Color a, Color b) { return a.r == b.r && a.g == b.g && a.b == b.b; }
Color with_alpha(Color c, uint8_t a) { return Color{c.r, c.g, c.b, a}; }
}  // namespace

Color Canvas::Retro::nearest(Color c) const {
    Color best = bg;
    long least = -1;
    for (int i = 0; i < colors; ++i) {
        const Color& p = palette[i];
        // weighted by the eye's sensitivity, plus the difference in colourfulness: a grey stays a grey
        const long dr = long(c.r) - p.r, dg = long(c.g) - p.g, db = long(c.b) - p.b;
        const long cs = std::max({c.r, c.g, c.b}) - std::min({c.r, c.g, c.b});
        const long ps = std::max({p.r, p.g, p.b}) - std::min({p.r, p.g, p.b});
        const long d = 3 * dr * dr + 4 * dg * dg + 2 * db * db + 2 * (cs - ps) * (cs - ps);
        if (least < 0 || d < least) least = d, best = p;
    }
    return best;
}

bool Canvas::flat_ink(Color& c) const {
    if (c.a < 128) return false;
    c = retro->nearest(c);
    c.a = 255;
    return true;
}

void Canvas::pixel_rects(const std::vector<SDL_Rect>& rects, Color c) {
    if (rects.empty()) return;
    flush();
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, 255);
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_NONE);
    SDL_RenderFillRects(renderer_, rects.data(), static_cast<int>(rects.size()));
    SDL_SetRenderDrawBlendMode(renderer_, blend_);
}

// Bresenham from a to b on whole pixels (the pixel at floor(x), floor(y)), as runs along the major axis; a thick
// line is the same run widened across the minor axis.
void Canvas::pixel_line(Pt a, Pt b, int t, std::vector<SDL_Rect>& out) const {
    int x0 = static_cast<int>(std::floor(a.x)), y0 = static_cast<int>(std::floor(a.y));
    const int x1 = static_cast<int>(std::floor(b.x)), y1 = static_cast<int>(std::floor(b.y));
    const int limit = 4 * (w + h) + 64;  // a far-away end point: the clip check passed, never loop for long
    if (std::abs(x1 - x0) > limit || std::abs(y1 - y0) > limit) return;
    const int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    const bool steep = -dy > dx;
    const int off = (t - 1) / 2;
    int err = dx + dy, run_x = x0, run_y = y0, len = 1;
    auto emit = [&](int ex, int ey) {
        if (steep) out.push_back({run_x - off, std::min(run_y, ey), t, std::abs(ey - run_y) + 1});
        else out.push_back({std::min(run_x, ex), run_y - off, std::abs(ex - run_x) + 1, t});
    };
    (void)len;
    int px = x0, py = y0;
    while (true) {
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        int nx = x0, ny = y0;
        if (e2 >= dy) err += dy, nx += sx;
        if (e2 <= dx) err += dx, ny += sy;
        if (steep ? nx != run_x : ny != run_y) {  // the minor coordinate steps: close the run
            emit(px, py);
            run_x = nx, run_y = ny;
        }
        x0 = nx, y0 = ny;
        px = x0, py = y0;
    }
    emit(px, py);
}

bool Canvas::set_pixels(int scale) {
    if (scale <= 1) scale = 1;
    if (scale == pixel_scale_) return true;
    flush();
    if (pixel_scale_ > 1) {  // back to the real screen
        w = real_w_, h = real_h_, u *= pixel_scale_;
        aa_ = real_aa_;
        gpu::destroy(pixel_tex_), pixel_tex_ = nullptr;
        pixel_scale_ = 1;
        clip_ = Rect(-1, -1, -1, -1);
        SDL_SetRenderTarget(renderer_, screen_);
        set_clip(Rect(0, 0, w, h));
    }
    if (scale == 1) return true;
    if (w / scale < 16 || h / scale < 16 || !SDL_RenderTargetSupported(renderer_)) return false;
    SDL_Texture* t = gpu::create(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w / scale, h / scale);
    if (!t) return false;
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_NONE);
    SDL_SetTextureScaleMode(t, SDL_ScaleModeNearest);
    pixel_tex_ = t;
    real_w_ = w, real_h_ = h, real_aa_ = aa_;
    pixel_scale_ = scale;
    w /= scale, h /= scale, u /= scale;
    aa_ = false;
    clip_ = Rect(-1, -1, -1, -1);
    SDL_SetRenderTarget(renderer_, pixel_tex_);
    set_clip(Rect(0, 0, w, h));
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 0);
    SDL_RenderClear(renderer_);
    SDL_SetRenderDrawBlendMode(renderer_, blend_);
    return true;
}

void Canvas::present_pixels() {
    if (pixel_scale_ <= 1 || !pixel_tex_) return;
    flush();
    SDL_SetRenderTarget(renderer_, screen_);
    SDL_RenderSetClipRect(renderer_, nullptr);
    if (w * pixel_scale_ != real_w_ || h * pixel_scale_ != real_h_) {  // the remainder: cleared, never stale
        SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_NONE);
        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 0);
        SDL_RenderClear(renderer_);
        SDL_SetRenderDrawBlendMode(renderer_, blend_);
    }
    const SDL_Rect dst{0, 0, w * pixel_scale_, h * pixel_scale_};
    SDL_SetTextureColorMod(pixel_tex_, 255, 255, 255);
    SDL_SetTextureAlphaMod(pixel_tex_, 255);
    SDL_RenderCopy(renderer_, pixel_tex_, nullptr, &dst);
    // The real screen stays selected (a read-back or present follows); set_target(nullptr) selects the logical
    // canvas again and applies its clip there.
}

Color Canvas::Retro::shape(Color c) const {
    for (const Color& step : {bg, faint, dim, ink, value, hot})
        if (same_rgb(c, step)) return c;
    const double l = luminance(c);
    const int hi = std::max({c.r, c.g, c.b}), lo = std::min({c.r, c.g, c.b});
    Color m;
    if (c.r >= 200 && c.b <= 130 && c.g <= 205) m = hot;                 // amber, orange, red: cautions and warnings
    else if (c.b >= 225 && c.r >= 150 && c.g <= 175 && c.r < c.b) m = value;  // violet: planned (dashed by its painter)
    else if (l < 30) m = bg;
    else if (l < 75) m = faint;
    else if (l < 150) m = hi - lo > 90 ? ink : dim;  // a saturated colour is a line with a meaning, grey a caption
    else if (l < 215) m = ink;
    else m = value;
    return with_alpha(m, c.a);
}

Color Canvas::Retro::text(Color c) const {
    const Color m = shape(c);
    if (is_bg(m)) return with_alpha(hot, c.a);   // dark lettering: it was meant for a lit face
    if (same_rgb(m, faint)) return with_alpha(dim, c.a);
    return m;
}

void retro_quantise(uint32_t* argb, size_t count, const Canvas::Retro& ramp) {
    if (ramp.flat) {  // a pixel skin: the nearest palette colour, and no partial alpha
        uint32_t last = 0, last_out = 0;
        bool have = false;
        for (size_t i = 0; i < count; ++i) {
            const uint32_t p = argb[i];
            if ((p >> 24) < 128) {
                argb[i] = 0;
                continue;
            }
            const uint32_t rgb = p & 0xffffffu;
            if (!have || rgb != last) {
                const Color n = ramp.nearest(Color{uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb)});
                last = rgb, last_out = 0xff000000u | uint32_t(n.r) << 16 | uint32_t(n.g) << 8 | n.b, have = true;
            }
            argb[i] = last_out;
        }
        return;
    }
    const Color steps[6] = {ramp.bg, ramp.faint, ramp.dim, ramp.ink, ramp.value, ramp.hot};
    uint32_t packed[6];
    for (int i = 0; i < 6; ++i) packed[i] = uint32_t(steps[i].r) << 16 | uint32_t(steps[i].g) << 8 | steps[i].b;
    for (size_t i = 0; i < count; ++i) {
        const uint32_t p = argb[i];
        const unsigned l = (77 * ((p >> 16) & 255) + 151 * ((p >> 8) & 255) + 28 * (p & 255)) >> 8;
        const int k = l < 12 ? 0 : l < 45 ? 1 : l < 110 ? 2 : l < 185 ? 3 : l < 238 ? 4 : 5;
        argb[i] = (p & 0xff000000u) | packed[k];
    }
}

void retro_dither(const uint32_t* src, uint32_t* dst, int w, int h, Color on, Color off) {
    static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    const uint32_t a = 0xff000000u | uint32_t(on.r) << 16 | uint32_t(on.g) << 8 | on.b;
    const uint32_t b = 0xff000000u | uint32_t(off.r) << 16 | uint32_t(off.g) << 8 | off.b;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const uint32_t p = src[size_t(y) * size_t(w) + size_t(x)];
            const unsigned l = (77 * ((p >> 16) & 255) + 151 * ((p >> 8) & 255) + 28 * (p & 255)) >> 8;
            dst[size_t(y) * size_t(w) + size_t(x)] = l > unsigned(bayer[y & 3][x & 3]) * 16 + 8 ? a : b;
        }
}

void Canvas::clear(Color c) {
    flush();
    SDL_RenderSetClipRect(renderer_, nullptr);
    clip_ = {0, 0, w, h};
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, 255);
    SDL_RenderClear(renderer_);
}

void Canvas::set_clip(const Rect& r) {
    if (r == clip_) return;
    flush();
    clip_ = r;
    if (r == Rect(0, 0, w, h)) {
        SDL_RenderSetClipRect(renderer_, nullptr);
    } else {
        SDL_Rect s{r.x, r.y, std::max(0, r.w), std::max(0, r.h)};
        if (s.w == 0 || s.h == 0) s = {r.x, r.y, 0, 0};
        SDL_RenderSetClipRect(renderer_, &s);
    }
}

void Canvas::set_blend(SDL_BlendMode mode) {
    if (mode == blend_) return;
    flush();
    blend_ = mode;
    SDL_SetRenderDrawBlendMode(renderer_, blend_);
}

void Canvas::set_screen(SDL_Texture* texture) {
    screen_ = texture;
    set_target(nullptr);
}

void Canvas::set_target(SDL_Texture* texture) {
    flush();
    SDL_SetRenderTarget(renderer_, texture ? texture : pixel_tex_ ? pixel_tex_ : screen_);
    Rect keep = clip_;
    clip_ = Rect(-1, -1, -1, -1);  // force set_clip to apply it to this target
    set_clip(keep);
}

void Canvas::blit(SDL_Texture* texture, const Rect& src, const Rect& dst) {
    flush();
    SDL_RenderSetClipRect(renderer_, nullptr);
    SDL_SetTextureColorMod(texture, 255, 255, 255);
    SDL_SetTextureAlphaMod(texture, 255);
    SDL_Rect s{src.x, src.y, src.w, src.h}, d{dst.x, dst.y, dst.w, dst.h};
    SDL_RenderCopy(renderer_, texture, &s, &d);
    Rect keep = clip_;
    clip_ = Rect(-1, -1, -1, -1);
    set_clip(keep);
}

void Canvas::fill_rect(float x, float y, float rw, float rh, Color c) {
    if (rw <= 0 || rh <= 0) return;
    if (flat() && blend_ == SDL_BLENDMODE_BLEND) {  // whole pixels: the edges rounded, never a row lost
        if (!flat_ink(c)) return;
        const float x1 = std::floor(x + rw + .5f), y1 = std::floor(y + rh + .5f);
        x = std::floor(x + .5f), y = std::floor(y + .5f);
        rw = std::max(1.0f, x1 - x), rh = std::max(1.0f, y1 - y);
    }
    if (guarded()) {  // a background fill clears, a thin fill is a stroke, anything else becomes its outline
        const RetroRaw raw(*this);
        const Color m = retro->shape(c);
        if (retro->is_bg(m) || std::min(rw, rh) <= std::max(2.0f, float(.45 * u))) return fill_rect(x, y, rw, rh, m);
        const float s = std::min(retro_stroke(), std::min(rw, rh) / 2);
        fill_rect(x, y, rw, rh, with_alpha(retro->bg, c.a));
        fill_rect(x, y, rw, s, m), fill_rect(x, y + rh - s, rw, s, m);
        fill_rect(x, y + s, s, rh - 2 * s, m), fill_rect(x + rw - s, y + s, s, rh - 2 * s, m);
        return;
    }
    if (!aa_) {  // software renderer: SDL_FillRect / blended fill, far faster than rasterising two triangles
        flush();
        SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
        SDL_SetRenderDrawBlendMode(renderer_, c.a == 255 ? SDL_BLENDMODE_NONE : blend_);
        SDL_FRect r{x, y, rw, rh};
        SDL_RenderFillRectF(renderer_, &r);
        SDL_SetRenderDrawBlendMode(renderer_, blend_);
        return;
    }
    begin(nullptr, 4, 6);
    int a = vertex(x, y, c), b = vertex(x + rw, y, c), d = vertex(x + rw, y + rh, c), e = vertex(x, y + rh, c);
    tri(a, b, d);
    tri(a, d, e);
}

void Canvas::rect(const Rect& r, Color c) { fill_rect(r.x, r.y, r.w, r.h, c); }

void Canvas::feather_edge(Pt a, Pt b, Pt outward, Color c) {
    Color t = transparent(c);
    int i0 = vertex(a.x, a.y, c), i1 = vertex(b.x, b.y, c);
    int o0 = vertex(a.x + outward.x, a.y + outward.y, t), o1 = vertex(b.x + outward.x, b.y + outward.y, t);
    tri(i0, i1, o1);
    tri(i0, o1, o0);
}

void Canvas::check_mark(float x, float cy, float h, Color c) {
    // Two strokes of 0.22h, each a parallelogram (convex): short down-right, long up-right; they meet at the foot.
    const float top = cy - h / 2, t = h * .11f;
    auto stroke = [&](Pt a, Pt b) {
        const float dx = b.x - a.x, dy = b.y - a.y, l = std::sqrt(dx * dx + dy * dy);
        const Pt n{-dy / l * t, dx / l * t};
        polygon({{a.x + n.x, a.y + n.y}, {b.x + n.x, b.y + n.y}, {b.x - n.x, b.y - n.y}, {a.x - n.x, a.y - n.y}}, c);
    };
    const Pt start{x + h * .10f, top + h * .55f}, foot{x + h * .42f, top + h * .88f}, tip{x + h * 1.05f, top + h * .12f};
    stroke(start, foot);
    stroke({foot.x - t * .5f, foot.y + t * .3f}, tip);
}

void Canvas::polygon(const std::vector<Pt>& p, Color c, bool feather) {
    if (p.size() < 3) return;
    if (flat() && !flat_ink(c)) return;
    if (guarded()) {
        const RetroRaw raw(*this);
        const Color m = retro->shape(c);
        float bx0 = p[0].x, by0 = p[0].y, bx1 = bx0, by1 = by0, area = 0;
        for (size_t i = 0; i < p.size(); ++i) {
            const Pt& a = p[i];
            const Pt& b = p[(i + 1) % p.size()];
            bx0 = std::min(bx0, a.x), by0 = std::min(by0, a.y), bx1 = std::max(bx1, a.x), by1 = std::max(by1, a.y);
            area += a.x * b.y - b.x * a.y;
        }
        // the mean thickness across its longer side: a sliver (a stroke drawn as a quad, a small arrow head) stays
        const float thickness = std::fabs(area) / 2 / std::max(1.0f, std::max(bx1 - bx0, by1 - by0));
        if (retro->is_bg(m) || thickness <= std::max(2.0f, float(.4 * u))) return polygon(p, m, feather);
        polygon(p, with_alpha(retro->bg, c.a), false);
        polyline(p, true, retro_stroke(), m);
        return;
    }
    float x0 = p[0].x, y0 = p[0].y, x1 = x0, y1 = y0;
    for (const Pt& q : p) x0 = std::min(x0, q.x), y0 = std::min(y0, q.y), x1 = std::max(x1, q.x), y1 = std::max(y1, q.y);
    if (outside(x0, y0, x1, y1)) return;
    int n = static_cast<int>(p.size());
    begin(nullptr, n * 3, n * 9);
    int first = static_cast<int>(vertices_.size());
    for (const Pt& q : p) vertex(q.x, q.y, c);
    for (int i = 1; i + 1 < n; ++i) tri(first, first + i, first + i + 1);
    if (!(feather && aa_)) return;
    float cx = 0, cy = 0;
    for (const Pt& q : p) cx += q.x, cy += q.y;
    cx /= n, cy /= n;
    auto out = [&](const Pt& q) {
        float dx = q.x - cx, dy = q.y - cy, l = std::sqrt(dx * dx + dy * dy);
        return l > 1e-3f ? Pt{dx / l, dy / l} : Pt{0, 0};
    };
    Color t = transparent(c);
    int ring = static_cast<int>(vertices_.size());
    for (const Pt& q : p) {
        Pt o = out(q);
        vertex(q.x + o.x, q.y + o.y, t);
    }
    for (int i = 0; i < n; ++i) {
        int j = (i + 1) % n;
        tri(first + i, first + j, ring + j);
        tri(first + i, ring + j, ring + i);
    }
}

void Canvas::gradient_polygon(const std::vector<Pt>& p, const std::vector<Color>& colors) {
    if (p.size() < 3 || colors.size() != p.size()) return;
    if (flat()) {  // no gradients: the mean colour, or nothing when it fades out
        int r = 0, g = 0, b = 0, a = 0;
        for (const Color& k : colors) r += k.r, g += k.g, b += k.b, a += k.a;
        const int n = static_cast<int>(colors.size());
        return polygon(p, Color{uint8_t(r / n), uint8_t(g / n), uint8_t(b / n), uint8_t(a / n)}, false);
    }
    if (guarded()) {  // a glow fading to nothing is not drawn; a shaded face is outlined in its brightest step
        Color best = colors[0];
        for (const Color& k : colors) {
            if (k.a == 0) return;
            if (luminance(k) > luminance(best)) best = k;
        }
        polygon(p, best, false);
        return;
    }
    float x0 = p[0].x, y0 = p[0].y, x1 = x0, y1 = y0;
    for (const Pt& q : p) x0 = std::min(x0, q.x), y0 = std::min(y0, q.y), x1 = std::max(x1, q.x), y1 = std::max(y1, q.y);
    if (outside(x0, y0, x1, y1)) return;
    const int n = static_cast<int>(p.size());
    begin(nullptr, n, (n - 2) * 3);
    const int first = static_cast<int>(vertices_.size());
    for (int i = 0; i < n; ++i) vertex(p[size_t(i)].x, p[size_t(i)].y, colors[size_t(i)]);
    for (int i = 1; i + 1 < n; ++i) tri(first, first + i, first + i + 1);
}

void Canvas::rounded_rect(const Rect& r, float radius, Color c) {
    if (flat()) return fill_rect(float(r.x), float(r.y), float(r.w), float(r.h), c);  // square corners
    if (guarded()) return fill_rect(float(r.x), float(r.y), float(r.w), float(r.h), c);  // square corners, outlined
    float rr = std::floor(std::min({radius, r.w / 2.0f, r.h / 2.0f}));
    if (rr < 1 || c.a < 255) {  // translucent: one polygon, so no overlap is blended twice
        if (rr < 1) {
            rect(r, c);
            return;
        }
    } else {
        // The side strips overlap the corner fans by a pixel row: SDL's software rasteriser leaves the row just
        // above a fan's horizontal edge open at the left (visual QA CL-20: the SIMULATOR badge's top-left corner
        // showed the backing through it as a square corner with a stray tick). Opaque, so the overlap is invisible.
        const float o = rr > 1 ? 1.0f : 0.0f;
        fill_rect(r.x + rr, r.y, r.w - 2 * rr, r.h, c);
        fill_rect(r.x, r.y + rr - o, rr, r.h - 2 * rr + 2 * o, c);
        fill_rect(r.right() - rr, r.y + rr - o, rr, r.h - 2 * rr + 2 * o, c);
        int k = std::max(3, std::min(16, static_cast<int>(rr / 2)));
        const float corners[4][3] = {{r.right() - rr, r.y + rr, -TAU / 4},
                                     {r.right() - rr, r.bottom() - rr, 0},
                                     {r.x + rr, r.bottom() - rr, TAU / 4},
                                     {r.x + rr, r.y + rr, TAU / 2}};
        for (const auto& corner : corners) {
            std::vector<Pt> p = {{corner[0], corner[1]}};
            for (int i = 0; i <= k; ++i) {
                float a = corner[2] + TAU / 4 * i / k;
                p.push_back({corner[0] + rr * std::cos(a), corner[1] + rr * std::sin(a)});
            }
            polygon(p, c, false);
            if (aa_) {  // feather only the rounded edge
                Color t = transparent(c);
                begin(nullptr, 2 * (k + 1), 6 * k);
                int first = static_cast<int>(vertices_.size());
                for (int i = 0; i <= k; ++i) {
                    float a = corner[2] + TAU / 4 * i / k;
                    vertex(corner[0] + rr * std::cos(a), corner[1] + rr * std::sin(a), c);
                    vertex(corner[0] + (rr + 0.8f) * std::cos(a), corner[1] + (rr + 0.8f) * std::sin(a), t);
                }
                for (int i = 0; i < k; ++i) {
                    int q = first + 2 * i;
                    tri(q, q + 2, q + 3);
                    tri(q, q + 3, q + 1);
                }
            }
        }
        return;
    }
    int k = std::max(3, std::min(16, static_cast<int>(rr / 2)));
    std::vector<Pt> p;
    p.reserve(4 * (k + 1));
    const float corners[4][3] = {{r.right() - rr, r.y + rr, -TAU / 4},
                                 {r.right() - rr, r.bottom() - rr, 0},
                                 {r.x + rr, r.bottom() - rr, TAU / 4},
                                 {r.x + rr, r.y + rr, TAU / 2}};
    for (const auto& corner : corners)
        for (int i = 0; i <= k; ++i) {
            float a = corner[2] + TAU / 4 * i / k;
            p.push_back({corner[0] + rr * std::cos(a), corner[1] + rr * std::sin(a)});
        }
    polygon(p, c);
}

bool Canvas::outside(float x0, float y0, float x1, float y1) const {
    // Shapes far outside the clip (an escape trajectory's vessel marker) are skipped: huge coordinates would
    // overflow the software rasteriser's fixed point.
    return x1 < clip_.x - 2 || y1 < clip_.y - 2 || x0 > clip_.right() + 2 || y0 > clip_.bottom() + 2;
}

void Canvas::circle(float cx, float cy, float radius, Color c) {
    if (radius <= 0 || outside(cx - radius, cy - radius, cx + radius, cy + radius)) return;
    if (flat()) {  // a scanline disc on whole pixels
        if (!flat_ink(c)) return;
        std::vector<SDL_Rect> rows;
        const float rr = std::max(radius, .6f);
        for (int yy = static_cast<int>(std::floor(cy - rr)); yy <= static_cast<int>(std::ceil(cy + rr)); ++yy) {
            const float dy = yy + .5f - cy;
            if (std::fabs(dy) > rr) continue;
            const float half = std::sqrt(rr * rr - dy * dy);
            const int x0 = static_cast<int>(std::ceil(cx - half - .5f)), x1 = static_cast<int>(std::floor(cx + half - .5f));
            if (x1 >= x0) rows.push_back({x0, yy, x1 - x0 + 1, 1});
        }
        if (rows.empty()) rows.push_back({static_cast<int>(std::floor(cx)), static_cast<int>(std::floor(cy)), 1, 1});
        return pixel_rects(rows, c);
    }
    if (guarded()) {
        const RetroRaw raw(*this);
        const Color m = retro->shape(c);
        if (retro->is_bg(m) || radius <= std::max(2.0f, float(.5 * u))) return circle(cx, cy, radius, m);  // a dot
        circle(cx, cy, radius, with_alpha(retro->bg, c.a));
        arc(cx, cy, radius, 0, TAU, std::min(retro_stroke(), radius), m);
        return;
    }
    int n = segments_for(radius);
    float core = aa_ ? std::max(0.0f, radius - 0.5f) : radius;
    begin(nullptr, 2 * n + 1, 9 * n);
    int center = vertex(cx, cy, c);
    int first = static_cast<int>(vertices_.size());
    for (int i = 0; i < n; ++i) {
        float a = TAU * i / n;
        vertex(cx + core * std::cos(a), cy + core * std::sin(a), c);
    }
    for (int i = 0; i < n; ++i) tri(center, first + i, first + (i + 1) % n);
    if (!aa_) return;
    int outer = static_cast<int>(vertices_.size());
    Color t = transparent(c);
    for (int i = 0; i < n; ++i) {
        float a = TAU * i / n;
        vertex(cx + (radius + 0.5f) * std::cos(a), cy + (radius + 0.5f) * std::sin(a), t);
    }
    for (int i = 0; i < n; ++i) {
        int j = (i + 1) % n;
        tri(first + i, first + j, outer + j);
        tri(first + i, outer + j, outer + i);
    }
}

void Canvas::arc(float cx, float cy, float radius, double start, double stop, float width, Color c) {
    if (radius <= 0 || width <= 0 || outside(cx - radius, cy - radius, cx + radius, cy + radius)) return;
    if (flat()) {  // points along the middle of the band, a square brush as wide as the band
        if (!flat_ink(c)) return;
        while (stop < start) stop += TAU;
        const int t = std::max(1, static_cast<int>(width + .5f));
        const float mid = std::max(.5f, radius - width / 2);
        const int n = std::max(8, static_cast<int>((stop - start) * mid * 1.5f));
        std::vector<SDL_Rect> dots;
        int lx = INT32_MIN, ly = INT32_MIN;
        for (int i = 0; i <= n; ++i) {
            const double a = start + (stop - start) * i / n;
            const int x = static_cast<int>(std::floor(cx + mid * std::cos(a) - (t - 1) / 2.0f));
            const int y = static_cast<int>(std::floor(cy - mid * std::sin(a) - (t - 1) / 2.0f));
            if (x == lx && y == ly) continue;
            dots.push_back({x, y, t, t});
            lx = x, ly = y;
        }
        return pixel_rects(dots, c);
    }
    if (guarded()) {
        const RetroRaw raw(*this);
        const Color m = retro->shape(c);
        const float limit = std::max(2.0f, float(.32 * u));
        if (!retro->is_bg(m) && width > limit) radius -= (width - limit) / 2, width = limit;  // a band becomes a stroke
        if (retro->halo && c.a == 255 && luminance(m) > luminance(retro->dim)) {
            const float h = std::max(1.0f, float(.14 * u));
            arc(cx, cy, radius + h, start, stop, width + 2 * h, retro->faint);
        }
        arc(cx, cy, radius, start, stop, width, m);
        return;
    }
    while (stop < start) stop += TAU;
    double sweep = stop - start;
    int n = segments_for(radius, sweep);
    float inner = std::max(0.0f, radius - width);
    // Pixel rings: [inner, radius], plus a feather outside each edge on a GPU.
    float radii[4] = {inner - 0.8f, inner, radius, radius + 0.8f};
    int rings = aa_ ? 4 : 2;
    const float* rs = aa_ ? radii : radii + 1;
    begin(nullptr, (n + 1) * rings, 6 * n * (rings - 1));
    int first = static_cast<int>(vertices_.size());
    for (int i = 0; i <= n; ++i) {
        double a = start + sweep * i / n;
        float ca = static_cast<float>(std::cos(a)), sa = static_cast<float>(std::sin(a));
        for (int k = 0; k < rings; ++k) {
            bool edge = aa_ && (k == 0 || k == 3);
            float rk = std::max(0.0f, rs[k]);
            vertex(cx + rk * ca, cy - rk * sa, edge ? transparent(c) : c);  // y up (mathematical angles)
        }
    }
    for (int i = 0; i < n; ++i)
        for (int k = 0; k + 1 < rings; ++k) {
            int a = first + i * rings + k, b = a + rings;
            tri(a, b, b + 1);
            tri(a, b + 1, a + 1);
        }
}

void Canvas::ring(float cx, float cy, float radius, float width, Color c) {
    if (width <= 0 || width >= radius) {
        circle(cx, cy, radius, c);
        return;
    }
    arc(cx, cy, radius, 0, TAU, width, c);
}

void Canvas::line(Pt a, Pt b, float width, Color c) {
    if (flat()) {
        if (!flat_ink(c)) return;
        const float pad = width + 2;
        if (outside(std::min(a.x, b.x) - pad, std::min(a.y, b.y) - pad, std::max(a.x, b.x) + pad, std::max(a.y, b.y) + pad))
            return;
        std::vector<SDL_Rect> runs;
        if (retro->line_shadow && !(c == *retro->line_shadow)) {  // bit16: a stroke's one-pixel shadow, laid first
            pixel_line(Pt{a.x + 1, a.y + 1}, Pt{b.x + 1, b.y + 1}, std::max(1, static_cast<int>(width + .5f)), runs);
            pixel_rects(runs, *retro->line_shadow);
            runs.clear();
        }
        pixel_line(a, b, std::max(1, static_cast<int>(width + .5f)), runs);
        return pixel_rects(runs, c);
    }
    if (guarded()) {
        const Color m = retro->shape(c);
        c = m;
        if (!retro->is_bg(m)) width = std::min(width, std::max(2.0f, float(.32 * u)));
    }
    float dx = b.x - a.x, dy = b.y - a.y, l = std::sqrt(dx * dx + dy * dy);
    float pad = width + 2;
    if (l < 1e-4f || outside(std::min(a.x, b.x) - pad, std::min(a.y, b.y) - pad, std::max(a.x, b.x) + pad,
                             std::max(a.y, b.y) + pad))
        return;
    float nx = -dy / l, ny = dx / l;
    float half = aa_ ? std::max(width / 2 - 0.25f, 0.35f) : std::max(width / 2, 0.5f);
    begin(nullptr, 8, 18);
    int i0 = vertex(a.x + nx * half, a.y + ny * half, c), i1 = vertex(b.x + nx * half, b.y + ny * half, c);
    int i2 = vertex(b.x - nx * half, b.y - ny * half, c), i3 = vertex(a.x - nx * half, a.y - ny * half, c);
    tri(i0, i1, i2);
    tri(i0, i2, i3);
    if (!aa_) return;
    Color t = transparent(c);
    float f = half + 0.9f;
    int o0 = vertex(a.x + nx * f, a.y + ny * f, t), o1 = vertex(b.x + nx * f, b.y + ny * f, t);
    int o2 = vertex(b.x - nx * f, b.y - ny * f, t), o3 = vertex(a.x - nx * f, a.y - ny * f, t);
    tri(i0, o0, o1);
    tri(i0, o1, i1);
    tri(i3, i2, o2);
    tri(i3, o2, o3);
}

void Canvas::polyline(const std::vector<Pt>& p, bool closed, float width, Color c) {
    if (flat()) {  // one batch for the whole line
        if (!flat_ink(c) || p.size() < 2) return;
        const int t = std::max(1, static_cast<int>(width + .5f));
        std::vector<SDL_Rect> runs;
        auto seg = [&](Pt a, Pt b) {
            const float pad = width + 2;
            if (!outside(std::min(a.x, b.x) - pad, std::min(a.y, b.y) - pad, std::max(a.x, b.x) + pad, std::max(a.y, b.y) + pad))
                pixel_line(a, b, t, runs);
        };
        if (retro->line_shadow && !(c == *retro->line_shadow)) {  // the whole line's shadow first, then the line
            for (size_t i = 1; i < p.size(); ++i) seg(Pt{p[i - 1].x + 1, p[i - 1].y + 1}, Pt{p[i].x + 1, p[i].y + 1});
            if (closed && p.size() > 2) seg(Pt{p.back().x + 1, p.back().y + 1}, Pt{p.front().x + 1, p.front().y + 1});
            pixel_rects(runs, *retro->line_shadow);
            runs.clear();
        }
        for (size_t i = 1; i < p.size(); ++i) seg(p[i - 1], p[i]);
        if (closed && p.size() > 2) seg(p.back(), p.front());
        return pixel_rects(runs, c);
    }
    if (guarded()) {
        const RetroRaw raw(*this);
        const Color m = retro->shape(c);
        if (!retro->is_bg(m)) width = std::min(width, std::max(2.0f, float(.32 * u)));
        if (retro->halo && c.a == 255 && luminance(m) > luminance(retro->dim))
            polyline(p, closed, width + 2 * std::max(1.0f, float(.14 * u)), retro->faint);
        polyline(p, closed, width, m);
        return;
    }
    for (size_t i = 1; i < p.size(); ++i) line(p[i - 1], p[i], width, c);
    if (closed && p.size() > 2) line(p.back(), p.front(), width, c);
}

void Canvas::triangles(SDL_Texture* texture, const SDL_Vertex* v, int nv, const int* idx, int ni) {
    if (retro && retro_textures_ == 0) return;  // raw meshes and textures are not in the ramp
    begin(texture, nv, ni);
    int base = static_cast<int>(vertices_.size());
    vertices_.insert(vertices_.end(), v, v + nv);
    for (int i = 0; i < ni; ++i) indices_.push_back(base + idx[i]);
}

void Canvas::copy(SDL_Texture* texture, const SDL_Rect& src, const SDL_FRect& dst, Color mod) {
    flush();
    SDL_SetTextureColorMod(texture, mod.r, mod.g, mod.b);
    SDL_SetTextureAlphaMod(texture, mod.a);
    SDL_RenderCopyF(renderer_, texture, &src, &dst);
}

void Canvas::image(SDL_Texture* texture, float x, float y, float iw, float ih, Color mod) {
    if (retro && retro_textures_ == 0) return;
    if (flat()) {  // never a translucent copy: the texture's own pixels are in the palette, a blend would not be
        if (mod.a < 128) return;
        mod = Color{255, 255, 255, 255};
    }
    if (!aa_) {
        int tw = 0, th = 0;
        SDL_QueryTexture(texture, nullptr, nullptr, &tw, &th);
        copy(texture, SDL_Rect{0, 0, tw, th}, SDL_FRect{x, y, iw, ih}, mod);
        return;
    }
    begin(texture, 4, 6);
    int a = vertex(x, y, mod, 0, 0), b = vertex(x + iw, y, mod, 1, 0);
    int d = vertex(x + iw, y + ih, mod, 1, 1), e = vertex(x, y + ih, mod, 0, 1);
    tri(a, b, d);
    tri(a, d, e);
}

std::string Canvas::use_font(const std::string& path) {
    const std::string previous = font_path_;
    font_path_ = path;
    return previous;
}

Font& Canvas::font_px(int px, bool bold) {
    if (flat()) return bitmap_font(px);
    auto key = std::make_tuple(font_path_, px, bold);
    auto it = fonts_.find(key);
    if (it == fonts_.end()) it = fonts_.emplace(key, std::make_unique<Font>(renderer_, font_path_, px, bold)).first;
    return *it->second;
}

// The pixel skins' faces by nominal size (retro_pixel.hpp "Lettering"): the 5x7 face at 1x from the floor up, at 2x
// and 3x where the layout's size has room for the wider cell, and the 3x5 tiny face at the readable floor (2.0u and
// below, or under 7 logical pixels): what the fitters shrink a legend to before they shorten it.
Font& Canvas::bitmap_font(double px) {
    int face = 1, scale = 1;
    if (retro && retro->tall) {
        // bit16 (retro_bit16.hpp "Lettering"), by nominal pixels alone: 3x5 under 7, 5x7 under 10, the tall 6x10 face
        // under 20, at 2x under 30 and at 3x above. No 5x7 at 2x: between two lines of the tall face it reads as
        // shouting capitals (prose keeps its lower case at every size from 10 up).
        if (px < 7.0) face = 0;
        else if (px < 10.0) face = 1;
        else face = 2, scale = px < 20.0 ? 1 : px < 30.0 ? 2 : 3;
    } else {
        const bool tiny = px < 7.0 || px <= 2.0 * u + .01;
        face = tiny ? 0 : 1;
        scale = tiny ? 1 : px >= 27.0 ? 3 : px >= 17.0 ? 2 : 1;
    }
    const auto key = std::make_tuple(std::string("#pixfont"), face * 10 + scale, false);
    auto it = fonts_.find(key);
    if (it == fonts_.end()) it = fonts_.emplace(key, std::make_unique<Font>(renderer_, face, scale)).first;
    return *it->second;
}

Font& Canvas::font(float size_units, bool bold) {
    if (flat()) return bitmap_font(size_units * u);
    return font_px(std::max(8, static_cast<int>(size_units * u)), bold);
}

namespace {
/// The one-hue retro skins letter in capitals only (ASCII; anything else is drawn as written).
void retro_caps(std::vector<uint32_t>& cps) {
    for (uint32_t& cp : cps)
        if (cp >= 'a' && cp <= 'z') cp -= 32;
}
}  // namespace
int Canvas::tracking(Font& f, const std::vector<uint32_t>& codepoints) const {
    if (retro) return 0;  // one monospaced face: no extra tracking
    if (!track_caps || codepoints.size() < 2 || u <= 0) return 0;
    bool capital = false;
    for (uint32_t cp : codepoints) {
        if (cp >= 'a' && cp <= 'z') return 0;
        capital = capital || (cp >= 'A' && cp <= 'Z');
    }
    if (!capital) return 0;
    const double size = f.px() / u, em = f.px() * 0.6875;  // the point size (Font::Font)
    const double track = size <= 2.6 + 1e-6 ? .08 : size <= 3.4 + 1e-6 ? .04 : 0;
    return static_cast<int>(std::lround(track * em));
}

int Canvas::text_width(Font& f, const std::string& s) {
    int width = 0;
    uint32_t previous = 0;
    std::vector<uint32_t> cps = utf8_decode(s);
    if (retro && !retro->tall) retro_caps(cps);
    for (uint32_t cp : cps) {
        if (previous) width += f.kerning(previous, cp);
        width += f.glyph(cp).advance;
        previous = cp;
    }
    return width + tracking(f, cps) * std::max(0, int(cps.size()) - 1);
}

Rect Canvas::text(const std::string& s, float size_units, Color c, double x, double y, Anchor anchor) {
    c = ink(c);
    bool unseen = false, dark_text = false;
    if (flat()) {  // lettering is opaque and in the palette; a faded text keeps a readable step, never black on black
        const bool dark = dark_text = int(c.r) + c.g + c.b < 120;
        unseen = c.a < 60;
        Color m = retro->nearest(Color{uint8_t(c.r * c.a / 255), uint8_t(c.g * c.a / 255), uint8_t(c.b * c.a / 255), 255});
        if (!dark && retro->is_bg(m)) m = retro->dim;
        c = m;
    } else if (retro) c = retro->text(c);
    Font& f = font(size_units);
    int tw = text_width(f, s), th = f.height();
    int ix = static_cast<int>(x), iy = static_cast<int>(y);
    Rect r(ix, iy, tw, th);
    switch (anchor) {
        case Anchor::TopLeft: break;
        case Anchor::TopRight: r.x = ix - tw; break;
        case Anchor::Center: r.x = ix - tw / 2, r.y = iy - th / 2; break;
        case Anchor::MidTop: r.x = ix - tw / 2; break;
        case Anchor::MidLeft: r.y = iy - th / 2; break;
        case Anchor::MidRight: r.x = ix - tw, r.y = iy - th / 2; break;
    }
    if (measuring_) {
        if (flat()) r.h += 2;  // a bitmap face has no leading of its own: stacked lines get it from the measure
        return r;
    }
    if (unseen) return r;
    SDL_Texture* atlas = f.texture();
    float aw = 0, ah = 0;
    {
        int qw = 0, qh = 0;
        SDL_QueryTexture(atlas, nullptr, nullptr, &qw, &qh);
        aw = static_cast<float>(qw), ah = static_cast<float>(qh);
    }
    std::vector<uint32_t> cps = utf8_decode(s);
    if (retro && !retro->tall) retro_caps(cps);  // capitals only; the hooks below still get the text as written
    const int track = tracking(f, cps);
    auto pass = [&](int dx, int dy, Color ink) {
        int pen = r.x + dx;
        uint32_t previous = 0;
        for (uint32_t cp : cps) {
            if (previous) pen += f.kerning(previous, cp) + track;
            const Font::Glyph& g = f.glyph(cp);
            if (g.src.w > 0 && !aa_) {
                copy(atlas, g.src, SDL_FRect{static_cast<float>(pen + g.xoff), static_cast<float>(r.y + dy),
                                             static_cast<float>(g.src.w), static_cast<float>(g.src.h)}, ink);
            } else if (g.src.w > 0) {
                begin(atlas, 4, 6);
                float x0 = static_cast<float>(pen + g.xoff), y0 = static_cast<float>(r.y + dy);
                float x1 = x0 + g.src.w, y1 = y0 + g.src.h;
                float u0 = g.src.x / aw, v0 = g.src.y / ah, u1 = (g.src.x + g.src.w) / aw, v1 = (g.src.y + g.src.h) / ah;
                int a = vertex(x0, y0, ink, u0, v0), b = vertex(x1, y0, ink, u1, v0);
                int d = vertex(x1, y1, ink, u1, v1), e = vertex(x0, y1, ink, u0, v1);
                tri(a, b, d);
                tri(a, d, e);
            }
            pen += g.advance;
            previous = cp;
        }
    };
    // bit16: every text has a one-pixel drop shadow; dark lettering (a lit face's) a light edge instead
    if (flat() && dark_text && retro->emboss) pass(1, 1, *retro->emboss);
    else if (flat() && !dark_text && retro->shadow && !(c == *retro->shadow)) pass(1, 1, *retro->shadow);
    pass(0, 0, c);
    if (on_text) on_text(s, r);
    if (on_layout_text) on_layout_text(s, r, text_owner);
    if (text_log) text_log->push_back(r);
    if (text_runs) {
        std::string shown = s;
        if (retro)
            for (char& ch : shown)
                if (ch >= 'a' && ch <= 'z') ch = char(ch - 32);
        text_runs->push_back({shown, font_path_, r, f.px(), c, text_owner && text_owner->kind == LayoutBox::Key});
    }
    return r;
}

bool window_output_size(SDL_Renderer* renderer, int* w, int* h) {
    SDL_Texture* target = SDL_GetRenderTarget(renderer);
    if (target) SDL_SetRenderTarget(renderer, nullptr);
    const bool ok = SDL_GetRendererOutputSize(renderer, w, h) == 0;
    if (target) SDL_SetRenderTarget(renderer, target);  // its clip is gone: Canvas::set_target applies it again
    return ok;
}

}  // namespace ksphmi
