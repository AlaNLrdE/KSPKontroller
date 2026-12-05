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

/// A body's relief (KSPHMIBodies.Relief, format v1, KSPSerialIO.Hmi 0.19.21.0): a global height map from the game's
/// own terrain (PQS), for MAP VIEW's spheres with real relief. Cell (x, y): latitude 90 - (y + .5) * 180 / height,
/// longitude -180 + (x + .5) * 360 / width (KSP's, eastwards). Normals in the body's frame: x towards longitude 0,
/// y towards longitude 90, z north (the map report's lon0 / lon90 / north).
struct BodyRelief {
    std::string name, sig;
    int width = 0, height = 0;
    bool ocean = false;             ///< heights below 0 are under a sea surface at 0
    std::vector<int16_t> heights;   ///< metres above the radius, rows north first
    std::vector<float> normals;     ///< 3 per cell, unit, true vertical scale (sea level flat over oceans)
    double highest = 0;             ///< the largest height drawn (metres; 0 for a smooth body)
    /// Height at a latitude / longitude (radians), bilinear; the sea surface over oceans.
    double height_at(double lat, double lon) const;
    /// Normal (body frame) at a latitude / longitude (radians), bilinear between the cells' (not renormalised: the
    /// difference is far below a grey level).
    void normal_at(double lat, double lon, float out[3]) const;
};
using BodyReliefs = std::map<std::string, std::shared_ptr<const BodyRelief>>;
/// "v1 relief name W H sig ocean base64(int16 LE)"; empty for "v1 pending", "v1 none" or anything malformed.
/// `radius` (metres) turns the heights into normals.
std::optional<BodyRelief> parse_body_relief(const std::string& text, double radius);

/// A body's map drawn from its relief when the game sent no colour map (Parallax kept Kerbin's for ever, 2026-12-04):
/// the real coastlines and heights instead of the stock illustration, whose invented continents put the KSC pad over
/// open sea. `w` x `h` opaque ARGB, top row north, laid out in texture u as the colour map would be (u at longitude
/// 0 `u0`, `du` per 90 degrees east; KSP's 0.25 / -0.25). Seas (`ocean`, below 0) blue by depth, land by height
/// from green lowlands to grey peaks and snow, polar ice; bodies without a sea tint `base` by height.
std::vector<uint32_t> relief_colour_map(const BodyRelief& relief, int w, int h, double u0, double du, const uint8_t base[3]);

/// The suffix of a body's normal look in KSPHMIBodies.Details (plugin 0.19.22.0): "Kerbin#normal" is Kerbin's scaled
/// normal map as geographic normals, R east, G north, B up (127.5 + 127.5 x component), same u / v as its colour map.
inline constexpr const char* NORMAL_LOOK = "#normal";
/// The normal of a normal look texel (east, north, up), unit length.
void geographic_normal(uint32_t argb, double out[3]);

/// The suffix of a cloud layer's texture in KSPHMIBodies.Details (plugin 0.19.24.0): "Kerbin#clouds:Kerbin-base-layer"
/// is that EVE layer's main texture, RGBA (alpha the cloud cover), rows from EVE's texture v = 0 (the layer's north).
inline constexpr const char* CLOUD_LOOK = "#clouds:";

/// One EVE cloud layer KSP's map view draws (KSPHMIBodies.Clouds, format v1, plugin 0.19.24.0).
struct CloudLayer {
    std::string name, body;
    std::string detail;            ///< the detail look with its texture ("BODY#clouds:LAYER")
    double altitude = 0;           ///< metres above the body's radius
    double tint[4] = {1, 1, 1, 1}; ///< EVE's _Color (may exceed 1: the shader multiplies and saturates)
    double c[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};  ///< geographic (lon0, lon90, north) to texture frame at `ut`, row-major
    double axis[3] = {0, 0, 1};    ///< the layer's turn over the body, geographic, unit
    double rate = 0;               ///< radians per second of game time
};
struct CloudReport {
    double ut = 0;
    std::vector<CloudLayer> layers;
    /// The layers of one body, in the report's order.
    std::vector<const CloudLayer*> of(const std::string& body) const;
};
/// "v1 clouds UT" + one line per layer; empty for anything malformed (a bad line drops only that layer).
std::optional<CloudReport> parse_cloud_report(const std::string& text);
/// The layer's frame at game time `t` (geographic to texture frame, row-major): C(ut) x Rot(axis, rate x (t - ut)).
void cloud_frame(const CloudLayer& l, double ut, double t, double out[9]);
/// EVE's texture coordinates (SphereCloud.shader through GetEquirectangularUV) of the geographic direction `p` in frame
/// `m`: u = 0.5 + atan2(c.x, c.z) / 2 pi, v = acos(c.y) / pi (the texture's rows from v = 0).
void cloud_uv(const double m[9], const double p[3], double* u, double* v);
/// A cloud layer's texture from the plugin's PNG: ARGB with the cover as alpha (RGB PNG: opaque), halved (2 x 2 box)
/// until at most `max_width` wide: two 2048 x 1024 layers blended over a large sphere took the Pi from about 8 to 27 ms
/// a frame (2026-12-04); soft clouds lose nothing at 1024 x 512.
std::optional<BodyDetail> make_cloud_detail(const std::vector<uint8_t>& png, const std::string& hash, int max_width = 1024);
/// Layers of one body in the same frame (same C, axis and rate: EVE's layers of one body turn together) as one
/// texture: each tinted (_Color, saturated) and laid over the ones below, lowest first. Same size textures only;
/// empty when they cannot be merged.
std::optional<BodyDetail> merge_cloud_textures(const std::vector<const CloudLayer*>& layers,
                                               const std::vector<const BodyDetail*>& textures);
/// True when two layers' frames, axes and rates agree (they can share one shell).
bool same_cloud_frame(const CloudLayer& a, const CloudLayer& b);

/// The renderer asks for detail looks of the bodies it draws large (display thread); the telemetry thread fetches
/// the ones asked for within `within` seconds, most recent first.
void want_body_detail(const std::string& name, double now);
std::vector<std::string> wanted_body_details(double now, double within = 20);
/// Where detail looks are cached: $KSPHMI_LOOK_CACHE, else $XDG_CACHE_HOME/ksphmi/looks, else ~/.cache/ksphmi/looks.
std::string body_look_cache_dir();
/// <dir>/<name, %-escaped>-<hash>.png
std::string body_detail_file(const std::string& dir, const std::string& name, const std::string& hash);

/// A disk cache dir for one telemetry source: `dir` itself for the game (`scope` ""), else "<dir>-<scope>"
/// (~/.cache/ksphmi/looks-sim for the Pi's simulator target); "" stays "" (no cache).
std::string scoped_cache_dir(const std::string& dir, const std::string& scope);

struct GameArt;  // gameart.hpp

/// The art a display holds from its telemetry source's snapshots, kept per source (user, 2026-12-04: after a visit to
/// the simulator, its stand-in Kerbin stayed on the game's LINK SEARCH screen). A snapshot's null field keeps what is
/// held (a sample without looks), but a snapshot from another source (Snapshot::source_label: "" = the game,
/// "SIMULATOR") first drops everything held, so the screens fall back to the bundled illustrations until the new
/// source sends its own. Within one source, looks are keyed by their content hashes (another game install sends other
/// hashes and replaces them).
class HeldLooks {
public:
    /// Take a snapshot's art; true when the source changed and the held art was dropped.
    bool take(const std::string& source, std::shared_ptr<const BodyLooks> looks, std::shared_ptr<const BodyDetails> details,
              std::shared_ptr<const BodyReliefs> reliefs, std::shared_ptr<const GameArt> game_art);
    const std::shared_ptr<const BodyLooks>& looks() const { return looks_; }
    const std::shared_ptr<const BodyDetails>& details() const { return details_; }
    const std::shared_ptr<const BodyReliefs>& reliefs() const { return reliefs_; }
    const std::shared_ptr<const GameArt>& game_art() const { return game_art_; }
    const std::string& source() const { return source_; }

private:
    bool first_ = true;
    std::string source_;
    std::shared_ptr<const BodyLooks> looks_;
    std::shared_ptr<const BodyDetails> details_;
    std::shared_ptr<const BodyReliefs> reliefs_;
    std::shared_ptr<const GameArt> game_art_;
};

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
