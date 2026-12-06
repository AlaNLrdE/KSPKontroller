#include "waitglobe.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>

#include "gputextures.hpp"
#include "log.hpp"
#include "model.hpp"
#include "orbitart.hpp"

namespace ksphmi {

namespace {
const char* LOG = "ksphmi.waitglobe";

/// "Kerbin%23normal" -> "Kerbin#normal" (body_detail_file's escaping undone).
std::string unescape(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            out += char(std::stoi(s.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

bool hex8(const std::string& s) {
    return s.size() == 8 && std::all_of(s.begin(), s.end(), [](char ch) { return std::isxdigit(static_cast<unsigned char>(ch)); });
}

std::optional<std::vector<uint8_t>> read_file(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return std::nullopt;
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

struct GlobeCache {
    std::string dir;
    std::filesystem::file_time_type stamp{};
    bool stamped = false;
    std::chrono::steady_clock::time_point checked{};
    std::shared_ptr<const GlobeLook> look;
};
}  // namespace

std::shared_ptr<const GlobeLook> load_globe_look(const std::string& dir, const std::string& body) {
    if (dir.empty() || !png_supported()) return nullptr;
    std::error_code ec;
    // name -> (newest write time, path, hash)
    struct Entry {
        std::filesystem::file_time_type at;
        std::filesystem::path path;
        std::string hash;
    };
    std::map<std::string, Entry> found;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        const std::string file = e.path().filename().string();
        if (file.size() < 14 || file.compare(file.size() - 4, 4, ".png") != 0 || file[file.size() - 13] != '-') continue;
        const std::string hash = file.substr(file.size() - 12, 8);
        if (!hex8(hash)) continue;
        const std::string name = unescape(file.substr(0, file.size() - 13));
        if (name != body && name != body + NORMAL_LOOK && name.rfind(body + CLOUD_LOOK, 0) != 0) continue;
        std::error_code tec;
        const auto at = e.last_write_time(tec);
        auto it = found.find(name);
        if (it == found.end() || at > it->second.at) found[name] = Entry{at, e.path(), hash};
    }
    auto detail = [&](const std::string& name, bool cloud) -> std::shared_ptr<const BodyDetail> {
        const auto it = found.find(name);
        if (it == found.end()) return nullptr;
        const auto png = read_file(it->second.path);
        if (!png || fnv1a_hex(*png) != it->second.hash) return nullptr;  // broken or half written
        auto d = cloud ? make_cloud_detail(*png, it->second.hash, 512) : make_body_detail(*png, it->second.hash);
        if (!d || d->width < 2 || d->height < 2 || d->argb.size() != size_t(d->width) * size_t(d->height)) return nullptr;
        return std::make_shared<const BodyDetail>(std::move(*d));
    };
    auto look = std::make_shared<GlobeLook>();
    look->body = body;
    look->color = detail(body, false);
    if (!look->color) return nullptr;
    look->normal = detail(body + NORMAL_LOOK, false);
    look->key = look->color->hash + (look->normal ? ":n" + look->normal->hash : "");
    for (const auto& [name, entry] : found)
        if (name.rfind(body + CLOUD_LOOK, 0) == 0)
            if (auto c = detail(name, true)) look->key += ":c" + c->hash, look->clouds.push_back(std::move(c));
    log::info(LOG, "waiting screens: " + body + " from the look cache (" + std::to_string(look->color->width) + "x" +
                       std::to_string(look->color->height) + (look->normal ? ", normal map" : "") + ", " +
                       std::to_string(look->clouds.size()) + " cloud layers)");
    return look;
}

std::shared_ptr<const GlobeLook> waiting_globe_look(const Snapshot& s) {
    if (!s.source_label.empty()) return nullptr;  // the simulator (or any other source): never its stand-in looks
    static GlobeCache cache;
    const std::string dir = scoped_cache_dir(body_look_cache_dir(), "");
    const auto now = std::chrono::steady_clock::now();
    const bool moved = dir != cache.dir;
    if (!moved && now - cache.checked < std::chrono::seconds(2)) return cache.look;
    cache.checked = now;
    std::error_code ec;
    const auto stamp = dir.empty() ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(dir, ec);
    const bool exists = !dir.empty() && !ec;
    if (!moved && exists == cache.stamped && (!exists || stamp == cache.stamp)) return cache.look;
    cache.dir = dir, cache.stamp = stamp, cache.stamped = exists;
    cache.look = exists ? load_globe_look(dir) : nullptr;
    return cache.look;
}

WaitingGlobe::~WaitingGlobe() { gpu::destroy(texture_); }

bool WaitingGlobe::draw(Canvas& c, const Snapshot& s, double x, double y, double radius, bool crt) {
    const auto look = waiting_globe_look(s);
    if (!look || !std::isfinite(x + y + radius) || radius < 1) return false;
    // The glow reaches 1.163 radii for Kerbin; a little margin round it.
    const int size = int(std::ceil(radius * 2.45)) + 2;
    const std::string key = look->key + (crt ? ":crt" : "") + ":" + std::to_string(size) + ":" + std::to_string(std::lround(radius * 8));
    if (renderer_ != c.renderer()) texture_ = nullptr, renderer_ = c.renderer(), key_.clear();
    if (key != key_ || !texture_) {
        // Twice the size, box-filtered: smooth limb and terminator.
        const int big = size * 2;
        Color air = OrbitArt::atmosphere_color(look->body);
        auto lift = [](uint8_t v) { return uint8_t(std::clamp(v * 2.6, 0.0, 255.0)); };
        air = Color{lift(air.r), lift(air.g), lift(air.b)};
        const std::vector<uint32_t> hi = render_globe(*look, big, radius * 2, air);
        std::vector<uint32_t> px(size_t(size) * size_t(size));
        for (int j = 0; j < size; ++j)
            for (int i = 0; i < size; ++i) {
                double acc[4] = {0, 0, 0, 0};
                for (int dy = 0; dy < 2; ++dy)
                    for (int dx = 0; dx < 2; ++dx) {
                        const uint32_t q = hi[size_t(2 * j + dy) * size_t(big) + size_t(2 * i + dx)];
                        const double a = (q >> 24) / 255.0;
                        acc[0] += a;
                        for (int k = 0; k < 3; ++k) acc[k + 1] += ((q >> (16 - 8 * k)) & 255u) * a;  // premultiplied
                    }
                const double a = acc[0] / 4;
                uint32_t out = uint32_t(std::lround(a * 255)) << 24;
                double rgb[3] = {0, 0, 0};
                if (acc[0] > 0)
                    for (int k = 0; k < 3; ++k) rgb[k] = acc[k + 1] / acc[0];
                if (crt) {  // Apollo's green phosphor, as OrbitArt converts its materials
                    const double luma = (.2126 * rgb[0] + .7152 * rgb[1] + .0722 * rgb[2]) / 255;
                    const double light = std::pow(std::clamp(luma, 0.0, 1.0), .72);
                    rgb[0] = 7 + 43 * light, rgb[1] = 19 + 218 * light, rgb[2] = 8 + 68 * light;
                }
                for (int k = 0; k < 3; ++k) out |= uint32_t(std::clamp(std::lround(rgb[k]), 0L, 255L)) << (16 - 8 * k);
                px[size_t(j) * size_t(size) + size_t(i)] = out;
            }
        c.flush();  // the old texture may still be referenced by queued draws
        gpu::destroy(texture_);
        texture_ = nullptr;
        if (SDL_Surface* view = SDL_CreateRGBSurfaceWithFormatFrom(px.data(), size, size, 32, size * 4, SDL_PIXELFORMAT_ARGB8888)) {
            texture_ = gpu::from_surface(c.renderer(), view);
            SDL_FreeSurface(view);
        }
        if (!texture_) return false;
        SDL_SetTextureBlendMode(texture_, SDL_BLENDMODE_BLEND);
        key_ = key, size_ = size;
    }
    c.image(texture_, float(x - size_ / 2.0), float(y - size_ / 2.0), float(size_), float(size_));
    return true;
}

}  // namespace ksphmi
