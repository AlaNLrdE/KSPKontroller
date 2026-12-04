// What each celestial body really looks like in the game (themes and visual mods included), from KSPSerialIO.Hmi's
// KSPHMIBodies service: a small equirectangular colour map per body, drawn as a lit sphere in place of the stock
// illustration from assets/bodies. Pure logic: parsing, the sphere projection and the average colour.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ksphmi {

struct BodyLook {
    int width = 0, height = 0;
    std::string hash;           ///< the plugin's FNV-1a of the bytes, 8 hex digits
    std::vector<uint8_t> rgb;   ///< width x height RGB, top row north
    uint8_t average[3] = {0, 0, 0};
};
/// Looks by the game's body name (kRPC CelestialBody.Name).
using BodyLooks = std::map<std::string, std::shared_ptr<const BodyLook>>;

/// A detail look (KSPHMIBodies.Details / DetailPart, format v2, KSPSerialIO.Hmi 0.19.20.0): the body's colour map as
/// large as the game has it (up to 2048 x 1024), for the spheres MAP VIEW draws large. Cached on the Pi's disk.
struct BodyDetail {
    int width = 0, height = 0;
    std::string hash;               ///< the plugin's FNV-1a of the PNG file, 8 hex digits
    std::vector<uint32_t> argb;     ///< width x height opaque ARGB, top row north
    std::vector<uint8_t> gloss;     ///< width x height, 255 = water (the map's alpha mask); empty: no oceans
};
using BodyDetails = std::map<std::string, std::shared_ptr<const BodyDetail>>;

/// One entry of KSPHMIBodies.Details, format v2 "v2 name=WxH:hash:bytes ...".
struct BodyDetailInfo {
    int width = 0, height = 0;
    std::string hash;
    size_t bytes = 0;
};
std::optional<std::map<std::string, BodyDetailInfo>> parse_body_detail_list(const std::string& text);
/// KSPHMIBodies.DetailPart, format v2 "v2 hash total offset base64"; empty for "" or anything malformed.
struct BodyDetailPart {
    std::string hash;
    size_t total = 0, offset = 0;
    std::vector<uint8_t> bytes;
};
std::optional<BodyDetailPart> parse_body_detail_part(const std::string& text);

/// An 8-bit, non-interlaced RGB or RGBA PNG (what the plugin writes): rows top first, `channels` bytes per pixel.
struct PngImage {
    int width = 0, height = 0, channels = 0;
    std::vector<uint8_t> pixels;
};
/// False when this build has no zlib (KSPHMI_HAVE_ZLIB): then no PNG decodes and the small looks stay.
bool png_supported();
std::optional<PngImage> decode_png(const std::vector<uint8_t>& bytes);
/// The detail look from the plugin's PNG: opaque ARGB and, from an alpha mask, the water (the side of the mask
/// whose colours are bluer: KSP's maps keep gloss there, whichever way round a mod stores it).
std::optional<BodyDetail> make_body_detail(const std::vector<uint8_t>& png, const std::string& hash);
/// FNV-1a over the bytes, as 8 hex digits (the plugin's hashes).
std::string fnv1a_hex(const std::vector<uint8_t>& bytes);

/// The renderer asks for detail looks of the bodies it draws large (display thread); the telemetry thread fetches
/// the ones asked for within `within` seconds, most recent first.
void want_body_detail(const std::string& name, double now);
std::vector<std::string> wanted_body_details(double now, double within = 20);
/// Where detail looks are cached: $KSPHMI_LOOK_CACHE, else $XDG_CACHE_HOME/ksphmi/looks, else ~/.cache/ksphmi/looks.
std::string body_look_cache_dir();
/// <dir>/<name, %-escaped>-<hash>.png
std::string body_detail_file(const std::string& dir, const std::string& name, const std::string& hash);

/// KSPHMIBodies.List, format v1 "v1 W H name=hash ...": the hashes by body name; empty when not v1.
std::optional<std::map<std::string, std::string>> parse_body_look_list(const std::string& text);
/// KSPHMIBodies.Look, format v1 "v1 W H hash base64": empty for "" or anything malformed (wrong size, bad base64).
std::optional<BodyLook> parse_body_look(const std::string& text);
/// Standard base64 (padding optional); empty on a character outside the alphabet.
std::optional<std::vector<uint8_t>> base64_decode(const std::string& text);

/// The look as a lit sphere seen from the equator, `size` x `size` ARGB pixels: the disc fills 0.47 of the size
/// from the centre (OrbitArt samples 0.466), lit from the upper left with darkened limbs, black outside.
std::vector<uint32_t> render_body_disc(const BodyLook& look, int size);

}  // namespace ksphmi
