#include "bodylooks.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace ksphmi {
namespace {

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

}  // namespace ksphmi
