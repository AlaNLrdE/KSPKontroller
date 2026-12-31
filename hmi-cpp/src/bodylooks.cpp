#include "bodylooks.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <sstream>

#ifdef KSPHMI_HAVE_ZLIB
#include <zlib.h>
#endif

namespace ksphmi {
namespace {

constexpr int64_t MAX_PNG_PIXELS = int64_t(8192) * 4096;  // the largest body map (2:1): memory stays bounded
constexpr double PI_ = 3.14159265358979323846;

std::string unescape(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            const std::string hex = s.substr(i + 1, 2);
            char* end = nullptr;
            const long v = std::strtol(hex.c_str(), &end, 16);
            if (*end == 0) {
                out += static_cast<char>(v);
                i += 2;
                continue;
            }
        }
        out += s[i];
    }
    return out;
}

bool size_ok(int w, int h) { return w > 0 && h > 0 && w <= 4096 && h <= 4096; }

uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

std::mutex& wanted_mutex() {
    static std::mutex m;
    return m;
}
std::map<std::string, double>& wanted_map() {
    static std::map<std::string, double> m;
    return m;
}

}  // namespace

std::optional<std::vector<uint8_t>> base64_decode(const std::string& text) {
    std::vector<uint8_t> out;
    out.reserve(text.size() * 3 / 4);
    uint32_t acc = 0;
    int bits = 0;
    for (char ch : text) {
        int v;
        if (ch >= 'A' && ch <= 'Z') v = ch - 'A';
        else if (ch >= 'a' && ch <= 'z') v = ch - 'a' + 26;
        else if (ch >= '0' && ch <= '9') v = ch - '0' + 52;
        else if (ch == '+') v = 62;
        else if (ch == '/') v = 63;
        else if (ch == '=') break;
        else return std::nullopt;
        acc = (acc << 6) | uint32_t(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(uint8_t((acc >> bits) & 0xff));
        }
    }
    return out;
}

std::optional<std::map<std::string, std::string>> parse_body_look_list(const std::string& text) {
    std::istringstream in(text);
    std::string v;
    int w = 0, h = 0;
    if (!(in >> v >> w >> h) || v != "v1" || !size_ok(w, h)) return std::nullopt;
    std::map<std::string, std::string> out;
    std::string item;
    while (in >> item) {
        const size_t eq = item.rfind('=');
        if (eq == std::string::npos || eq == 0) return std::nullopt;
        out[unescape(item.substr(0, eq))] = item.substr(eq + 1);
    }
    return out;
}

std::optional<BodyLook> parse_body_look(const std::string& text) {
    std::istringstream in(text);
    std::string v, data;
    BodyLook look;
    if (!(in >> v >> look.width >> look.height >> look.hash >> data) || v != "v1" || !size_ok(look.width, look.height))
        return std::nullopt;
    auto bytes = base64_decode(data);
    if (!bytes || bytes->size() != size_t(look.width) * size_t(look.height) * 3) return std::nullopt;
    look.rgb = std::move(*bytes);
    double sum[3] = {0, 0, 0}, weight = 0;
    for (int y = 0; y < look.height; ++y) {
        const double wgt = std::cos(((y + .5) / look.height - .5) * PI_);  // area of the row on the sphere
        for (int x = 0; x < look.width; ++x)
            for (int k = 0; k < 3; ++k) sum[k] += wgt * look.rgb[(size_t(y) * look.width + x) * 3 + k];
        weight += wgt * look.width;
    }
    for (int k = 0; k < 3; ++k) look.average[k] = uint8_t(std::clamp(sum[k] / std::max(weight, 1.0), 0.0, 255.0));
    return look;
}

std::optional<std::map<std::string, BodyDetailInfo>> parse_body_detail_list(const std::string& text) {
    std::istringstream in(text);
    std::string v;
    if (!(in >> v) || v != "v2") return std::nullopt;
    std::map<std::string, BodyDetailInfo> out;
    std::string item;
    while (in >> item) {
        const size_t eq = item.rfind('=');
        if (eq == std::string::npos || eq == 0) return std::nullopt;
        BodyDetailInfo info;
        char hash[17] = {0};
        unsigned long long bytes = 0;
        if (std::sscanf(item.c_str() + eq + 1, "%dx%d:%16[0-9a-f]:%llu", &info.width, &info.height, hash, &bytes) != 4 ||
            info.width <= 0 || info.height <= 0 || info.width > 8192 || info.height > 8192 || bytes == 0 || bytes > (256u << 20))
            return std::nullopt;
        info.hash = hash, info.bytes = size_t(bytes);
        out[unescape(item.substr(0, eq))] = info;
    }
    return out;
}

std::optional<BodyDetailPart> parse_body_detail_part(const std::string& text) {
    std::istringstream in(text);
    std::string v, data;
    BodyDetailPart part;
    long long total = -1, offset = -1;
    if (!(in >> v >> part.hash >> total >> offset >> data) || v != "v2" || total <= 0 || offset < 0 || offset >= total)
        return std::nullopt;
    auto bytes = base64_decode(data);
    if (!bytes || bytes->empty() || size_t(offset) + bytes->size() > size_t(total)) return std::nullopt;
    part.total = size_t(total), part.offset = size_t(offset), part.bytes = std::move(*bytes);
    return part;
}

std::string fnv1a_hex(const std::vector<uint8_t>& bytes) {
    uint32_t h = 2166136261u;
    for (uint8_t b : bytes) h = (h ^ b) * 16777619u;
    char hex[9];
    std::snprintf(hex, sizeof hex, "%08x", unsigned(h));
    return hex;
}

bool png_supported() {
#ifdef KSPHMI_HAVE_ZLIB
    return true;
#else
    return false;
#endif
}

std::optional<PngImage> decode_png(const std::vector<uint8_t>& png) {
#ifndef KSPHMI_HAVE_ZLIB
    (void)png;
    return std::nullopt;
#else
    static const uint8_t signature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (png.size() < 8 + 25 || !std::equal(signature, signature + 8, png.begin())) return std::nullopt;
    PngImage img;
    std::vector<uint8_t> idat;
    bool header = false, end = false;
    for (size_t at = 8; at + 12 <= png.size() && !end;) {
        const uint32_t n = be32(&png[at]);
        if (n > png.size() - at - 12) return std::nullopt;
        const std::string type(reinterpret_cast<const char*>(&png[at + 4]), 4);
        const uint8_t* data = &png[at + 8];
        if (type == "IHDR") {
            if (n < 13) return std::nullopt;
            img.width = int(be32(data)), img.height = int(be32(data + 4));
            const int depth = data[8], colour = data[9], interlace = data[12];
            if (depth != 8 || (colour != 2 && colour != 6) || interlace != 0 || img.width <= 0 || img.height <= 0 ||
                img.width > 8192 || img.height > 8192 || int64_t(img.width) * img.height > MAX_PNG_PIXELS)
                return std::nullopt;
            img.channels = colour == 6 ? 4 : 3;
            header = true;
        } else if (type == "IDAT") {
            idat.insert(idat.end(), data, data + n);
        } else if (type == "IEND") {
            end = true;
        }
        at += 12 + n;
    }
    if (!header || idat.empty()) return std::nullopt;
    const size_t stride = size_t(img.width) * size_t(img.channels);
    std::vector<uint8_t> raw((stride + 1) * size_t(img.height));
    uLongf got = uLongf(raw.size());
    if (uncompress(raw.data(), &got, idat.data(), uLong(idat.size())) != Z_OK || got != raw.size()) return std::nullopt;
    img.pixels.resize(stride * size_t(img.height));
    const int bpp = img.channels;
    for (int y = 0; y < img.height; ++y) {
        const uint8_t filter = raw[size_t(y) * (stride + 1)];
        const uint8_t* in = &raw[size_t(y) * (stride + 1) + 1];
        uint8_t* out = &img.pixels[size_t(y) * stride];
        const uint8_t* up = y > 0 ? out - stride : nullptr;
        for (size_t i = 0; i < stride; ++i) {
            const int a = i >= size_t(bpp) ? out[i - bpp] : 0, b = up ? up[i] : 0, c = up && i >= size_t(bpp) ? up[i - bpp] : 0;
            int predict = 0;
            switch (filter) {
                case 0: predict = 0; break;
                case 1: predict = a; break;
                case 2: predict = b; break;
                case 3: predict = (a + b) / 2; break;
                case 4: {
                    const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                    predict = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
                    break;
                }
                default: return std::nullopt;
            }
            out[i] = uint8_t(in[i] + predict);
        }
    }
    return img;
#endif
}

std::optional<BodyDetail> make_body_detail(const std::vector<uint8_t>& png, const std::string& hash) {
    auto img = decode_png(png);
    if (!img) return std::nullopt;
    BodyDetail d;
    d.width = img->width, d.height = img->height, d.hash = hash;
    const size_t n = size_t(d.width) * size_t(d.height);
    d.argb.resize(n);
    const int ch = img->channels;
    // Water is the bluer side of an alpha mask: mean (blue - red/green) over the texels above and below half.
    double blue[2] = {0, 0};
    size_t count[2] = {0, 0};
    for (size_t i = 0; i < n; ++i) {
        const uint8_t* p = &img->pixels[i * size_t(ch)];
        d.argb[i] = 0xff000000u | uint32_t(p[0]) << 16 | uint32_t(p[1]) << 8 | p[2];
        if (ch == 4 && (i % 7) == 0) {
            const int side = p[3] > 127;
            blue[side] += p[2] - (p[0] + p[1]) / 2.0;
            ++count[side];
        }
    }
    if (ch == 4 && count[0] > 0 && count[1] > 0) {
        const double low = blue[0] / double(count[0]), high = blue[1] / double(count[1]);
        if (std::fabs(high - low) > 8) {  // no clear water side: no gloss at all rather than shiny land
            d.gloss.resize(n);
            const bool water_high = high > low;
            for (size_t i = 0; i < n; ++i) {
                const uint8_t a = img->pixels[i * 4 + 3];
                d.gloss[i] = water_high ? a : uint8_t(255 - a);
            }
        }
    }
    return d;
}

std::optional<BodyDetail> make_cloud_detail(const std::vector<uint8_t>& png, const std::string& hash, int max_width) {
    auto img = decode_png(png);
    if (!img) return std::nullopt;
    BodyDetail d;
    d.width = img->width, d.height = img->height, d.hash = hash;
    const size_t n = size_t(d.width) * size_t(d.height);
    d.argb.resize(n);
    const int ch = img->channels;
    for (size_t i = 0; i < n; ++i) {
        const uint8_t* p = &img->pixels[i * size_t(ch)];
        d.argb[i] = uint32_t(ch == 4 ? p[3] : 255) << 24 | uint32_t(p[0]) << 16 | uint32_t(p[1]) << 8 | p[2];
    }
    while (d.width > std::max(2, max_width) && d.width % 2 == 0 && d.height % 2 == 0) {
        const int w = d.width / 2, h = d.height / 2;
        std::vector<uint32_t> half(size_t(w) * size_t(h));
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const uint32_t* a = &d.argb[size_t(2 * y) * size_t(d.width) + size_t(2 * x)];
                const uint32_t* b = a + d.width;
                uint32_t px = 0;
                for (int s = 0; s < 32; s += 8)
                    px |= ((((a[0] >> s) & 255u) + ((a[1] >> s) & 255u) + ((b[0] >> s) & 255u) + ((b[1] >> s) & 255u) + 2) / 4) << s;
                half[size_t(y) * size_t(w) + size_t(x)] = px;
            }
        d.argb.swap(half), d.width = w, d.height = h;
    }
    return d;
}

bool same_cloud_frame(const CloudLayer& a, const CloudLayer& b) {
    bool same = std::fabs(a.rate - b.rate) <= 1e-12 + 1e-6 * std::fabs(a.rate);
    for (int i = 0; i < 9; ++i) same = same && std::fabs(a.c[i] - b.c[i]) < 1e-6;
    for (int i = 0; i < 3; ++i) same = same && std::fabs(a.axis[i] - b.axis[i]) < 1e-6;
    return same;
}

std::optional<BodyDetail> merge_cloud_textures(const std::vector<const CloudLayer*>& layers,
                                               const std::vector<const BodyDetail*>& textures) {
    if (layers.empty() || layers.size() != textures.size()) return std::nullopt;
    const int w = textures[0]->width, h = textures[0]->height;
    for (size_t i = 0; i < layers.size(); ++i)
        if (!textures[i] || textures[i]->width != w || textures[i]->height != h ||
            textures[i]->argb.size() != size_t(w) * size_t(h) || !same_cloud_frame(*layers[0], *layers[i]))
            return std::nullopt;
    BodyDetail d;
    d.width = w, d.height = h;
    d.argb.assign(size_t(w) * size_t(h), 0u);
    std::string hashes;
    for (size_t k = 0; k < layers.size(); ++k) {
        const double* t = layers[k]->tint;
        hashes += textures[k]->hash;
        for (int c = 0; c < 4; ++c) hashes += ":" + std::to_string(std::lround(t[c] * 1000));
        for (size_t i = 0; i < d.argb.size(); ++i) {
            const uint32_t s = textures[k]->argb[i], u = d.argb[i];
            const double ta = std::clamp((s >> 24) * t[3], 0.0, 255.0) / 255, ua = (u >> 24) / 255.0, oa = ta + ua * (1 - ta);
            if (oa <= 0) continue;
            uint32_t px = uint32_t(std::lround(oa * 255)) << 24;
            for (int c = 0; c < 3; ++c) {
                const int shift = 16 - 8 * c;
                const double top = std::clamp(((s >> shift) & 255u) * t[c], 0.0, 255.0);
                px |= uint32_t(std::lround((top * ta + ((u >> shift) & 255u) * ua * (1 - ta)) / oa)) << shift;
            }
            d.argb[i] = px;
        }
    }
    d.hash = fnv1a_hex(std::vector<uint8_t>(hashes.begin(), hashes.end()));
    return d;
}

std::vector<const CloudLayer*> CloudReport::of(const std::string& body) const {
    std::vector<const CloudLayer*> out;
    for (const CloudLayer& l : layers)
        if (l.body == body) out.push_back(&l);
    return out;
}

std::optional<CloudReport> parse_cloud_report(const std::string& text) {
    std::istringstream in(text);
    std::string head;
    if (!std::getline(in, head)) return std::nullopt;
    std::istringstream h(head);
    std::string v, kind;
    CloudReport r;
    if (!(h >> v >> kind >> r.ut) || v != "v1" || kind != "clouds" || !std::isfinite(r.ut)) return std::nullopt;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::istringstream l(line);
        CloudLayer c;
        bool ok = bool(l >> c.name >> c.body >> c.detail >> c.altitude);
        for (double& x : c.tint) ok = ok && bool(l >> x);
        for (double& x : c.c) ok = ok && bool(l >> x);
        for (double& x : c.axis) ok = ok && bool(l >> x);
        ok = ok && bool(l >> c.rate);
        if (!ok) continue;
        bool finite = std::isfinite(c.altitude) && std::isfinite(c.rate);
        for (double x : c.tint) finite = finite && std::isfinite(x);
        for (double x : c.c) finite = finite && std::isfinite(x);
        for (double x : c.axis) finite = finite && std::isfinite(x);
        if (!finite) continue;
        c.name = unescape(c.name), c.body = unescape(c.body), c.detail = unescape(c.detail);
        const double n = std::sqrt(c.axis[0] * c.axis[0] + c.axis[1] * c.axis[1] + c.axis[2] * c.axis[2]);
        if (n > 1e-9) for (double& x : c.axis) x /= n;
        else c.axis[0] = c.axis[1] = 0, c.axis[2] = 1, c.rate = 0;
        r.layers.push_back(std::move(c));
    }
    return r;
}

void cloud_frame(const CloudLayer& l, double ut, double t, double out[9]) {
    // Rodrigues: Rot = I + sin K + (1 - cos) K^2 (the plugin's CloudFormat.AxisAngle), then C x Rot.
    const double a = l.rate * (t - ut), s = std::sin(a), k = 1 - std::cos(a);
    const double x = l.axis[0], y = l.axis[1], z = l.axis[2];
    const double rot[9] = {1 + k * (-y * y - z * z), -s * z + k * x * y,       s * y + k * x * z,
                           s * z + k * x * y,       1 + k * (-x * x - z * z), -s * x + k * y * z,
                           -s * y + k * x * z,      s * x + k * y * z,        1 + k * (-x * x - y * y)};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) out[i * 3 + j] = l.c[i * 3] * rot[j] + l.c[i * 3 + 1] * rot[3 + j] + l.c[i * 3 + 2] * rot[6 + j];
}

void cloud_uv(const double m[9], const double p[3], double* u, double* v) {
    const double x = m[0] * p[0] + m[1] * p[1] + m[2] * p[2];
    const double y = m[3] * p[0] + m[4] * p[1] + m[5] * p[2];
    const double z = m[6] * p[0] + m[7] * p[1] + m[8] * p[2];
    const double n = std::sqrt(x * x + y * y + z * z);
    *u = .5 + std::atan2(x, z) / (2 * 3.14159265358979323846);
    *v = n > 0 ? std::acos(std::clamp(y / n, -1.0, 1.0)) / 3.14159265358979323846 : .5;
}

std::optional<BodyRelief> parse_body_relief(const std::string& text, double radius) {
    std::istringstream in(text);
    std::string v, kind, name, data;
    BodyRelief r;
    int ocean = 0;
    if (!(in >> v >> kind >> name >> r.width >> r.height >> r.sig >> ocean >> data) || v != "v1" || kind != "relief" ||
        r.width < 4 || r.height < 2 || r.width > 4096 || r.height > 2048 || !(radius > 0))
        return std::nullopt;
    auto bytes = base64_decode(data);
    const size_t n = size_t(r.width) * size_t(r.height);
    if (!bytes || bytes->size() != n * 2) return std::nullopt;
    r.name = unescape(name), r.ocean = ocean != 0;
    r.heights.resize(n);
    for (size_t i = 0; i < n; ++i) r.heights[i] = int16_t(uint16_t((*bytes)[2 * i]) | uint16_t((*bytes)[2 * i + 1]) << 8);
    auto h = [&](int x, int y) {
        x = ((x % r.width) + r.width) % r.width;
        y = std::clamp(y, 0, r.height - 1);
        const double v = r.heights[size_t(y) * size_t(r.width) + size_t(x)];
        return r.ocean ? std::max(0.0, v) : v;
    };
    r.normals.resize(n * 3);
    const double dlat = PI_ / r.height, dlon = 2 * PI_ / r.width;
    for (int y = 0; y < r.height; ++y) {
        const double lat = PI_ / 2 - (y + .5) * dlat, cl = std::max(std::cos(lat), 1e-3);
        for (int x = 0; x < r.width; ++x) {
            r.highest = std::max(r.highest, h(x, y));
            // Slopes east and north (true scale), then the local up tilted against them.
            const double se = (h(x + 1, y) - h(x - 1, y)) / (2 * dlon * radius * cl);
            const double sn = (h(x, y - 1) - h(x, y + 1)) / (2 * dlat * radius);
            const double lon = -PI_ + (x + .5) * dlon;
            const double up[3] = {std::cos(lat) * std::cos(lon), std::cos(lat) * std::sin(lon), std::sin(lat)};
            const double east[3] = {-std::sin(lon), std::cos(lon), 0};
            const double north[3] = {-std::sin(lat) * std::cos(lon), -std::sin(lat) * std::sin(lon), std::cos(lat)};
            double nv[3], len = 0;
            for (int k = 0; k < 3; ++k) nv[k] = up[k] - east[k] * se - north[k] * sn, len += nv[k] * nv[k];
            len = std::sqrt(len);
            for (int k = 0; k < 3; ++k) r.normals[(size_t(y) * size_t(r.width) + size_t(x)) * 3 + size_t(k)] = float(nv[k] / len);
        }
    }
    return r;
}

double BodyRelief::height_at(double lat, double lon) const {
    if (heights.empty()) return 0;
    const double fx = (lon + PI_) / (2 * PI_) * width - .5, fy = (PI_ / 2 - lat) / PI_ * height - .5;
    const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
    const double ax = fx - x0, ay = fy - y0;
    auto at = [&](int x, int y) {
        x = ((x % width) + width) % width;
        y = std::clamp(y, 0, height - 1);
        const double v = heights[size_t(y) * size_t(width) + size_t(x)];
        return ocean ? std::max(0.0, v) : v;
    };
    return (at(x0, y0) * (1 - ax) + at(x0 + 1, y0) * ax) * (1 - ay) + (at(x0, y0 + 1) * (1 - ax) + at(x0 + 1, y0 + 1) * ax) * ay;
}

void BodyRelief::normal_at(double lat, double lon, float out[3]) const {
    const double fx = (lon + PI_) / (2 * PI_) * width - .5, fy = std::clamp((PI_ / 2 - lat) / PI_ * height - .5, 0.0, height - 1.0);
    const int x0 = int(std::floor(fx)), y0 = std::min(int(fy), height - 1), y1 = std::min(y0 + 1, height - 1);
    const float ax = float(fx - x0), ay = float(fy - y0);
    const int xa = ((x0 % width) + width) % width, xb = (xa + 1) % width;
    const float* n00 = &normals[(size_t(y0) * size_t(width) + size_t(xa)) * 3];
    const float* n01 = &normals[(size_t(y0) * size_t(width) + size_t(xb)) * 3];
    const float* n10 = &normals[(size_t(y1) * size_t(width) + size_t(xa)) * 3];
    const float* n11 = &normals[(size_t(y1) * size_t(width) + size_t(xb)) * 3];
    for (int k = 0; k < 3; ++k)
        out[k] = (n00[k] * (1 - ax) + n01[k] * ax) * (1 - ay) + (n10[k] * (1 - ax) + n11[k] * ax) * ay;
}

std::vector<uint32_t> relief_colour_map(const BodyRelief& r, int w, int h, double u0, double du, const uint8_t base[3]) {
    std::vector<uint32_t> out(size_t(std::max(w, 0)) * size_t(std::max(h, 0)), 0xff000000u);
    if (w <= 0 || h <= 0 || r.heights.empty() || std::fabs(du) < 1e-6) return out;
    struct Stop {
        double at;
        double rgb[3];
    };
    // Kerbin-like land: green lowlands, olive hills, brown and grey mountains, snow on the highest.
    static const Stop land[] = {{0, {72, 104, 48}},    {.18, {96, 118, 60}},  {.4, {120, 112, 78}},
                                {.65, {128, 120, 108}}, {.82, {170, 166, 160}}, {.95, {232, 234, 236}}};
    auto ramp = [](const Stop* s, size_t n, double t, double* rgb) {
        size_t i = 0;
        while (i + 1 < n && t > s[i + 1].at) ++i;
        const double f = i + 1 < n ? std::clamp((t - s[i].at) / (s[i + 1].at - s[i].at), 0.0, 1.0) : 0;
        const Stop& b = i + 1 < n ? s[i + 1] : s[i];
        for (int k = 0; k < 3; ++k) rgb[k] = s[i].rgb[k] * (1 - f) + b.rgb[k] * f;
    };
    const double top = std::max(r.highest, 1.0);
    double lowest = 0;
    for (int16_t v : r.heights) lowest = std::min(lowest, double(v));
    for (int y = 0; y < h; ++y) {
        const double lat = PI_ / 2 - (y + .5) / h * PI_;
        const double polar = std::clamp((std::fabs(lat) * 180 / PI_ - 74) / 6, 0.0, 1.0);  // ice caps past ~75 degrees
        for (int x = 0; x < w; ++x) {
            const double lon = std::remainder(((x + .5) / w - u0) / du * (PI_ / 2), 2 * PI_);
            // The cell's own height (not the sea surface height_at gives).
            const double fx = (lon + PI_) / (2 * PI_) * r.width - .5, fy = std::clamp((PI_ / 2 - lat) / PI_ * r.height - .5, 0.0, r.height - 1.0);
            const int x0 = int(std::floor(fx)), y0 = int(fy), y1 = std::min(y0 + 1, r.height - 1);
            const double ax = fx - x0, ay = fy - y0;
            auto at = [&](int cx, int cy) { return double(r.heights[size_t(cy) * size_t(r.width) + size_t(((cx % r.width) + r.width) % r.width)]); };
            const double v = (at(x0, y0) * (1 - ax) + at(x0 + 1, y0) * ax) * (1 - ay) + (at(x0, y1) * (1 - ax) + at(x0 + 1, y1) * ax) * ay;
            double rgb[3];
            if (r.ocean && v < 0) {
                const double d = std::clamp(-v / 2500.0, 0.0, 1.0), k = std::sqrt(d);
                rgb[0] = 38 - 24 * k, rgb[1] = 92 - 52 * k, rgb[2] = 138 - 50 * k;
            } else if (r.ocean) {
                ramp(land, sizeof land / sizeof land[0], std::clamp(v / top, 0.0, 1.0), rgb);
            } else {
                const double t = std::clamp((v - lowest) / std::max(top - lowest, 1.0), 0.0, 1.0);
                for (int k = 0; k < 3; ++k) rgb[k] = base[k] * (.62 + .55 * t);
            }
            if (polar > 0 && r.ocean)
                for (int k = 0; k < 3; ++k) rgb[k] = rgb[k] * (1 - polar) + 236 * polar;
            uint32_t p = 0xff000000u;
            for (int k = 0; k < 3; ++k) p |= uint32_t(std::clamp(rgb[k], 0.0, 255.0)) << (16 - 8 * k);
            out[size_t(y) * size_t(w) + size_t(x)] = p;
        }
    }
    return out;
}

void geographic_normal(uint32_t argb, double out[3]) {
    double len = 0;
    for (int k = 0; k < 3; ++k) {
        out[k] = (double((argb >> (16 - 8 * k)) & 255u) - 127.5) / 127.5;
        len += out[k] * out[k];
    }
    len = std::sqrt(len);
    if (len < 1e-6) {
        out[0] = out[1] = 0, out[2] = 1;
        return;
    }
    for (int k = 0; k < 3; ++k) out[k] /= len;
}

void want_body_detail(const std::string& name, double now) {
    std::lock_guard<std::mutex> lock(wanted_mutex());
    wanted_map()[name] = now;
}

std::vector<std::string> wanted_body_details(double now, double within) {
    std::vector<std::pair<double, std::string>> recent;
    {
        std::lock_guard<std::mutex> lock(wanted_mutex());
        auto& m = wanted_map();
        for (auto it = m.begin(); it != m.end();) {
            if (now - it->second > within) it = m.erase(it);
            else recent.emplace_back(it->second, it->first), ++it;
        }
    }
    std::sort(recent.begin(), recent.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<std::string> out;
    for (const auto& [at, name] : recent) out.push_back(name);
    return out;
}

std::string body_look_cache_dir() {
    if (const char* dir = std::getenv("KSPHMI_LOOK_CACHE")) return dir;
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg) return std::string(xdg) + "/ksphmi/looks";
    if (const char* home = std::getenv("HOME"); home && *home) return std::string(home) + "/.cache/ksphmi/looks";
    return "";
}

std::string body_detail_file(const std::string& dir, const std::string& name, const std::string& hash) {
    std::string safe;
    for (unsigned char ch : name) {
        if (std::isalnum(ch) || ch == '_' || ch == '.') safe += char(ch);
        else {
            char hex[4];
            std::snprintf(hex, sizeof hex, "%%%02X", ch);
            safe += hex;
        }
    }
    return dir + "/" + safe + "-" + hash + ".png";
}

std::vector<uint32_t> render_body_disc(const BodyLook& look, int size) {
    std::vector<uint32_t> out(size_t(size) * size, 0xff000000u);
    if (size <= 0 || look.rgb.size() != size_t(look.width) * look.height * 3) return out;
    const double R = .47 * size, c = size / 2.0;
    // Light from the upper left and a little in front.
    double lx = -.45, ly = -.35, lz = .82;
    const double ln = std::sqrt(lx * lx + ly * ly + lz * lz);
    lx /= ln, ly /= ln, lz /= ln;
    auto texel = [&](double u, double v, int k) {  // bilinear, wrapping in longitude
        const double fx = u * look.width - .5, fy = std::clamp(v * look.height - .5, 0.0, look.height - 1.0);
        const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
        const double ax = fx - x0, ay = fy - y0;
        auto at = [&](int x, int y) {
            x = ((x % look.width) + look.width) % look.width;
            y = std::clamp(y, 0, look.height - 1);
            return double(look.rgb[(size_t(y) * look.width + x) * 3 + k]);
        };
        return (at(x0, y0) * (1 - ax) + at(x0 + 1, y0) * ax) * (1 - ay) + (at(x0, y0 + 1) * (1 - ax) + at(x0 + 1, y0 + 1) * ax) * ay;
    };
    for (int py = 0; py < size; ++py)
        for (int px = 0; px < size; ++px) {
            const double nx = (px + .5 - c) / R, ny = (py + .5 - c) / R, rr = nx * nx + ny * ny;
            if (rr > 1) continue;
            const double nz = std::sqrt(1 - rr);
            const double lat = std::asin(-ny), lon = std::atan2(nx, nz);
            const double u = .5 + lon / (2 * PI_), v = .5 - lat / PI_;
            const double lambert = std::max(0.0, nx * lx + ny * ly + nz * lz);
            const double light = (.22 + .9 * lambert) * (.62 + .38 * nz);
            const double edge = std::clamp((1 - std::sqrt(rr)) * R, 0.0, 1.0);  // one-pixel antialiased rim
            uint32_t p = 0xff000000u;
            for (int k = 0; k < 3; ++k) {
                const double value = std::clamp(texel(u, v, k) * light * edge, 0.0, 255.0);
                p |= uint32_t(value) << (16 - 8 * k);
            }
            out[size_t(py) * size + px] = p;
        }
    return out;
}

std::string scoped_cache_dir(const std::string& dir, const std::string& scope) {
    return dir.empty() || scope.empty() ? dir : dir + "-" + scope;
}

bool HeldLooks::take(const std::string& source, std::shared_ptr<const BodyLooks> looks,
                     std::shared_ptr<const BodyDetails> details, std::shared_ptr<const BodyReliefs> reliefs,
                     std::shared_ptr<const GameArt> game_art) {
    const bool dropped = !first_ && source != source_;
    if (dropped) looks_.reset(), details_.reset(), reliefs_.reset(), game_art_.reset();
    first_ = false;
    source_ = source;
    if (looks) looks_ = std::move(looks);
    if (details) details_ = std::move(details);
    if (reliefs) reliefs_ = std::move(reliefs);
    if (game_art) game_art_ = std::move(game_art);
    return dropped;
}

}  // namespace ksphmi
