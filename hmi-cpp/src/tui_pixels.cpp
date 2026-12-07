// ksptui phase 3: camera pictures on a terminal (tui_pixels.hpp, docs/tui.rst "Pictures").
#include "tui_pixels.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#if defined(KSPHMI_HAVE_ZLIB)
#include <zlib.h>
#endif

namespace ksphmi::tui {

namespace {
const char* const NAMES[] = {"auto", "off", "cells", "half", "kitty", "sixel"};

std::vector<int> numbers(const std::string& s) {
    std::vector<int> out;
    int v = 0;
    bool any = false;
    for (char c : s) {
        if (c >= '0' && c <= '9') v = v * 10 + (c - '0'), any = true;
        else if (c == ';') out.push_back(any ? v : 0), v = 0, any = false;
        else break;
    }
    out.push_back(any ? v : 0);
    return out;
}

std::string base64(const uint8_t* p, size_t n) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((n + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < n; i += 3) {
        const uint32_t v = uint32_t(p[i]) << 16 | uint32_t(p[i + 1]) << 8 | p[i + 2];
        out += T[v >> 18 & 63], out += T[v >> 12 & 63], out += T[v >> 6 & 63], out += T[v & 63];
    }
    if (i + 1 == n) {
        const uint32_t v = uint32_t(p[i]) << 16;
        out += T[v >> 18 & 63], out += T[v >> 12 & 63], out += "==";
    } else if (i + 2 == n) {
        const uint32_t v = uint32_t(p[i]) << 16 | uint32_t(p[i + 1]) << 8;
        out += T[v >> 18 & 63], out += T[v >> 12 & 63], out += T[v >> 6 & 63], out += '=';
    }
    return out;
}

/// The box average of the source pixels under output pixel (x, y), as RGB.
void box_mean(const std::vector<uint32_t>& src, int sw, int sh, int dw, int dh, int x, int y, uint8_t out[3]) {
    const int x0 = x * sw / dw, x1 = std::max(x0 + 1, (x + 1) * sw / dw);
    const int y0 = y * sh / dh, y1 = std::max(y0 + 1, (y + 1) * sh / dh);
    uint32_t r = 0, g = 0, b = 0, n = 0;
    for (int yy = y0; yy < y1 && yy < sh; ++yy)
        for (int xx = x0; xx < x1 && xx < sw; ++xx) {
            const uint32_t p = src[size_t(yy) * size_t(sw) + size_t(xx)];
            r += p >> 16 & 255, g += p >> 8 & 255, b += p & 255, ++n;
        }
    n = std::max(n, 1u);
    out[0] = uint8_t(r / n), out[1] = uint8_t(g / n), out[2] = uint8_t(b / n);
}
}  // namespace

const char* pictures_name(Pictures p) { return NAMES[int(p)]; }

std::optional<Pictures> parse_pictures(const std::string& text) {
    for (int i = 0; i < 6; ++i)
        if (text == NAMES[i]) return Pictures(i);
    return std::nullopt;
}

std::string kitty_query() { return "\x1b_Gi=31,s=1,v=1,a=q,t=d,f=24;AAAA\x1b\\"; }

void apply_graphics_reply(GraphicsCaps& caps, const std::string& r) {
    if (r.compare(0, 3, "\x1b_G") == 0) {
        if (r.find("i=31") != std::string::npos && r.find(";OK") != std::string::npos) caps.kitty = true;
        return;
    }
    if (r.size() >= 4 && r.compare(0, 3, "\x1b[?") == 0 && r.back() == 'c') {
        const auto v = numbers(r.substr(3));
        for (size_t i = 1; i < v.size(); ++i)  // the first number is the terminal class (62 = VT220 ...)
            if (v[i] == 4) caps.sixel = true;
        return;
    }
    if (r.size() >= 6 && r.compare(0, 4, "\x1b[6;") == 0 && r.back() == 't') {
        const auto v = numbers(r.substr(4));
        if (v.size() >= 2 && v[0] > 0 && v[1] > 0 && v[0] < 200 && v[1] < 200) caps.cell_h = v[0], caps.cell_w = v[1];
    }
}

Pictures resolve_pictures(Pictures wanted, Tier tier, const GraphicsCaps& caps) {
    if (tier == Tier::T0) return Pictures::Off;
    if (wanted != Pictures::Auto) return wanted;
    if (!caps.multiplexer && tier >= Tier::T2) {
        if (caps.kitty) return Pictures::Kitty;
        if (caps.sixel) return Pictures::Sixel;
    }
    return caps.apple_terminal ? Pictures::Cells : Pictures::Half;
}

Image scale_picture(const std::vector<uint32_t>& src, int sw, int sh, int dw, int dh) {
    Image img(dw, dh);
    if (sw <= 0 || sh <= 0 || src.size() < size_t(sw) * size_t(sh)) return img;
    uint8_t c[3];
    for (int y = 0; y < dh; ++y)
        for (int x = 0; x < dw; ++x) {
            box_mean(src, sw, sh, dw, dh, x, y, c);
            img.set(x, y, Rgb(c[0], c[1], c[2]));
        }
    return img;
}

std::vector<uint8_t> scale_rgb(const std::vector<uint32_t>& src, int sw, int sh, int dw, int dh) {
    std::vector<uint8_t> out(size_t(dw) * size_t(dh) * 3);
    if (sw <= 0 || sh <= 0 || src.size() < size_t(sw) * size_t(sh)) return out;
    for (int y = 0; y < dh; ++y)
        for (int x = 0; x < dw; ++x) box_mean(src, sw, sh, dw, dh, x, y, &out[(size_t(y) * size_t(dw) + size_t(x)) * 3]);
    return out;
}

void draw_picture(Buffer& b, int x, int y, int cols, int rows, const std::vector<uint32_t>& argb, int w, int h,
                  bool cells) {
    if (cols <= 0 || rows <= 0) return;
    if (cells) {
        const Image img = scale_picture(argb, w, h, cols, rows);
        for (int r = 0; r < rows; ++r)
            for (int c = 0; c < cols; ++c) b.put(x + c, y + r, U' ', img.get(c, r), img.get(c, r));
        return;
    }
    halfblocks(b, x, y, scale_picture(argb, w, h, cols, rows * 2));
}

std::string kitty_image(const std::vector<uint8_t>& rgb, int w, int h, int cols, int rows, int id) {
    std::string payload(reinterpret_cast<const char*>(rgb.data()), rgb.size());
    std::string keys = "a=T,f=24,s=" + std::to_string(w) + ",v=" + std::to_string(h) + ",c=" + std::to_string(cols) +
                       ",r=" + std::to_string(rows) + ",i=" + std::to_string(id) + ",p=1,C=1,q=2";
#if defined(KSPHMI_HAVE_ZLIB)
    uLongf len = compressBound(uLong(rgb.size()));
    std::string packed(len, '\0');
    if (compress2(reinterpret_cast<Bytef*>(&packed[0]), &len, rgb.data(), uLong(rgb.size()), 1) == Z_OK) {
        packed.resize(len);
        payload.swap(packed);
        keys += ",o=z";
    }
#endif
    const std::string data = base64(reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
    std::string out;
    out.reserve(data.size() + data.size() / 4096 * 16 + 96);
    for (size_t i = 0; i < data.size() || i == 0; i += 4096) {
        const bool more = i + 4096 < data.size();
        out += "\x1b_G";
        if (i == 0) out += keys + ",";
        out += more ? "m=1;" : "m=0;";
        out.append(data, i, 4096);
        out += "\x1b\\";
        if (data.empty()) break;
    }
    return out;
}

std::string kitty_delete(int id) { return "\x1b_Ga=d,d=I,i=" + std::to_string(id) + ",q=2\x1b\\"; }

std::string sixel_image(const std::vector<uint8_t>& rgb, int w, int h) {
    auto level = [](uint8_t v) { return (int(v) * 5 + 127) / 255; };  // 0..5
    std::vector<uint8_t> idx(size_t(w) * size_t(h));
    std::vector<bool> used(216, false);
    for (size_t i = 0; i < idx.size(); ++i) {
        const int k = level(rgb[i * 3]) * 36 + level(rgb[i * 3 + 1]) * 6 + level(rgb[i * 3 + 2]);
        idx[i] = uint8_t(k), used[size_t(k)] = true;
    }
    // DCS P1=0 (aspect 2:1 is overridden by the raster), P2=1 (pixels left as they are), q; raster 1:1, w x h
    std::string out = "\x1bP0;1;0q\"1;1;" + std::to_string(w) + ";" + std::to_string(h);
    for (int k = 0; k < 216; ++k)
        if (used[size_t(k)])
            out += "#" + std::to_string(k) + ";2;" + std::to_string(k / 36 * 20) + ";" + std::to_string(k / 6 % 6 * 20) +
                   ";" + std::to_string(k % 6 * 20);
    std::vector<uint8_t> bits(static_cast<size_t>(w), 0);
    for (int band = 0; band < h; band += 6) {
        std::vector<bool> in_band(216, false);
        for (int y = band; y < std::min(h, band + 6); ++y)
            for (int x = 0; x < w; ++x) in_band[idx[size_t(y) * size_t(w) + size_t(x)]] = true;
        bool first = true;
        for (int k = 0; k < 216; ++k) {
            if (!in_band[size_t(k)]) continue;
            std::fill(bits.begin(), bits.end(), 0);
            for (int y = band; y < std::min(h, band + 6); ++y)
                for (int x = 0; x < w; ++x)
                    if (idx[size_t(y) * size_t(w) + size_t(x)] == k) bits[size_t(x)] |= uint8_t(1 << (y - band));
            if (!first) out += '$';
            first = false;
            out += "#" + std::to_string(k);
            for (int x = 0; x < w;) {
                int run = 1;
                while (x + run < w && bits[size_t(x + run)] == bits[size_t(x)]) ++run;
                const char ch = char(63 + bits[size_t(x)]);
                if (run > 3) out += "!" + std::to_string(run) + ch;
                else out.append(size_t(run), ch);
                x += run;
            }
        }
        out += '-';
    }
    out += "\x1b\\";
    return out;
}

std::pair<int, int> picture_pixels(int cols, int rows, const GraphicsCaps& caps, int frame_w, int frame_h, int max_w,
                                   bool sixel) {
    // unknown cell size: small enough (7 x 14) that the image never spills out of its cells in common fonts
    const int cw = caps.cell_w > 0 ? caps.cell_w : 7, ch = caps.cell_h > 0 ? caps.cell_h : 14;
    int w = cols * cw, h = rows * ch;
    if (frame_w > 0 && frame_h > 0) {  // fit the frame's aspect inside the area
        if (int64_t(w) * frame_h > int64_t(h) * frame_w) w = int(int64_t(h) * frame_w / frame_h);
        else h = int(int64_t(w) * frame_h / frame_w);
    }
    if (w > max_w) h = int(int64_t(h) * max_w / w), w = max_w;
    if (sixel) h -= h % 6;
    return {std::max(1, w), std::max(sixel ? 6 : 1, h)};
}

}  // namespace ksphmi::tui
