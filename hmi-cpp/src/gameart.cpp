#include "gameart.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include "bodylooks.hpp"

namespace ksphmi {
namespace {

constexpr long long MAX_ATLAS_BYTES = 64ll << 20;  // an atlas PNG: more is a malformed description

std::string unescape(const std::string& s) {
    if (s == "-") return "";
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

bool integer(const std::string& s, long long* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const long long v = std::strtoll(s.c_str(), &end, 10);
    if (!end || *end) return false;
    *out = v;
    return true;
}

bool hex_rgba(const std::string& s, uint8_t out[4]) {
    if (s.size() != 8 || !std::all_of(s.begin(), s.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)); }))
        return false;
    for (int i = 0; i < 4; ++i) out[i] = uint8_t(std::stoi(s.substr(size_t(2 * i), 2), nullptr, 16));
    return true;
}

}  // namespace

std::optional<GameArtList> parse_game_art(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line)) return std::nullopt;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line != "v1 gameart") return std::nullopt;
    GameArtList list;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream words(line);
        std::vector<std::string> w;
        for (std::string word; words >> word;) w.push_back(word);
        if (w.empty()) continue;
        long long n[7] = {};
        if (w[0] == "atlas" && w.size() >= 9) {
            GameAtlasInfo a;
            a.name = unescape(w[1]);
            a.hash = w[4];
            a.source = unescape(w[8]);
            if (!integer(w[2], &n[0]) || !integer(w[3], &n[1]) || !integer(w[5], &n[2]) || !integer(w[6], &n[3]) ||
                !integer(w[7], &n[4]) || n[0] <= 0 || n[1] <= 0 || n[0] > 8192 || n[1] > 8192 || n[2] <= 0 || n[2] > MAX_ATLAS_BYTES ||
                a.name.empty())
                return std::nullopt;
            a.width = int(n[0]), a.height = int(n[1]), a.bytes = size_t(n[2]), a.cell_w = int(n[3]), a.cell_h = int(n[4]);
            list.atlases[a.name] = a;
        } else if (w[0] == "sprite" && w.size() >= 10) {
            GameSprite s;
            s.key = unescape(w[1]);
            s.atlas = unescape(w[2]);
            s.source = unescape(w[9]);
            for (int i = 0; i < 5; ++i)
                if (!integer(w[size_t(3 + i)], &n[i])) return std::nullopt;
            if (!hex_rgba(w[8], s.tint) || n[2] <= 0 || n[3] <= 0 || s.key.empty()) return std::nullopt;
            for (int i = 0; i < 5; ++i)
                if (n[i] < -65536 || n[i] > 65536) return std::nullopt;  // atlases are at most 8192 px
            s.x = int(n[0]), s.y = int(n[1]), s.w = int(n[2]), s.h = int(n[3]), s.index = int(n[4]);
            list.sprites[s.key] = s;
        }
    }
    return list;
}

std::optional<GameArtPart> parse_game_art_part(const std::string& text) {
    std::istringstream in(text);
    std::string v, data;
    GameArtPart part;
    long long total = -1, offset = -1;
    if (!(in >> v >> part.hash >> total >> offset >> data) || v != "v1" || total <= 0 || offset < 0 || offset >= total)
        return std::nullopt;
    auto bytes = base64_decode(data);
    if (!bytes || bytes->empty() || size_t(offset) + bytes->size() > size_t(total)) return std::nullopt;
    part.total = size_t(total), part.offset = size_t(offset), part.bytes = std::move(*bytes);
    return part;
}

const GameSprite* GameArt::find(const std::string& key) const {
    const auto it = sprites.find(key);
    if (it == sprites.end() || !atlases.count(it->second.atlas)) return nullptr;
    return &it->second;
}

std::shared_ptr<const GameArt> make_game_art(const std::string& description, const std::map<std::string, std::vector<uint8_t>>& pngs,
                                             std::string* why) {
    auto fail = [&](const std::string& reason) -> std::shared_ptr<const GameArt> {
        if (why) *why = reason;
        return nullptr;
    };
    const auto list = parse_game_art(description);
    if (!list) return fail("not a v1 game art description");
    auto art = std::make_shared<GameArt>();
    art->id = fnv1a_hex(std::vector<uint8_t>(description.begin(), description.end()));
    for (const auto& [name, info] : list->atlases) {
        const auto png = pngs.find(name);
        if (png == pngs.end() || png->second.size() != info.bytes || fnv1a_hex(png->second) != info.hash) continue;
        const auto image = decode_png(png->second);
        if (!image || image->width != info.width || image->height != info.height || image->channels < 3) continue;
        auto atlas = std::make_shared<GameAtlas>();
        atlas->info = info;
        atlas->argb.resize(size_t(info.width) * size_t(info.height));
        for (size_t i = 0; i < atlas->argb.size(); ++i) {
            const uint8_t* p = &image->pixels[i * size_t(image->channels)];
            const uint32_t a = image->channels == 4 ? p[3] : 255;
            atlas->argb[i] = a << 24 | uint32_t(p[0]) << 16 | uint32_t(p[1]) << 8 | p[2];
        }
        art->atlases[name] = std::move(atlas);
    }
    if (art->atlases.empty()) return fail("no atlas decoded");
    for (const auto& [key, s] : list->sprites) {
        const auto atlas = art->atlases.find(s.atlas);
        if (atlas == art->atlases.end()) continue;
        const GameAtlasInfo& info = atlas->second->info;
        if (s.x < 0 || s.y < 0 || s.w > info.width - s.x || s.h > info.height - s.y) continue;
        GameSprite sprite = s;
        // Coloured when a tenth of its visible pixels are clearly not grey (a NavBall marker; map icons are white).
        size_t visible = 0, tinted = 0;
        for (int y = s.y; y < s.y + s.h; ++y)
            for (int x = s.x; x < s.x + s.w; ++x) {
                const uint32_t p = atlas->second->argb[size_t(y) * size_t(info.width) + size_t(x)];
                if ((p >> 24) < 128) continue;
                ++visible;
                const int r = int(p >> 16 & 255), g = int(p >> 8 & 255), b = int(p & 255);
                if (std::max({r, g, b}) - std::min({r, g, b}) > 40) ++tinted;
            }
        sprite.coloured = visible > 0 && tinted * 10 > visible;
        art->sprites[key] = sprite;
    }
    return art;
}

std::shared_ptr<const GameArt> load_game_art_file(const std::string& path, std::string* why) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (why) *why = "cannot read " + path;
        return nullptr;
    }
    std::string description, line;
    std::vector<std::string> parts;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("v1 ", 0) == 0 && line != "v1 gameart") parts.push_back(line);
        else if (!line.empty()) description += line + "\n";
    }
    const auto list = parse_game_art(description);
    if (!list) {
        if (why) *why = "not a v1 game art file";
        return nullptr;
    }
    std::map<std::string, std::vector<uint8_t>> pngs;
    for (const std::string& text : parts) {
        auto part = parse_game_art_part(text);
        if (!part) continue;
        for (const auto& [name, info] : list->atlases)
            if (info.hash == part->hash) {
                auto& bytes = pngs[name];
                if (bytes.size() == part->offset) bytes.insert(bytes.end(), part->bytes.begin(), part->bytes.end());
            }
    }
    return make_game_art(description, pngs, why);
}

std::string game_art_vessel_key(const std::string& type) { return "map.vessel." + (type.empty() ? std::string("unknown") : type); }

std::string game_art_cache_dir() {
    if (const char* dir = std::getenv("KSPHMI_GAME_ART_CACHE")) return dir;
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg) return std::string(xdg) + "/ksphmi/gameart";
    if (const char* home = std::getenv("HOME"); home && *home) return std::string(home) + "/.cache/ksphmi/gameart";
    return "";
}

std::string game_art_file(const std::string& dir, const std::string& name, const std::string& hash) {
    return body_detail_file(dir, name, hash);
}

}  // namespace ksphmi
