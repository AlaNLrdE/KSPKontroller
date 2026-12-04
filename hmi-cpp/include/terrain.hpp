// The DESCENT ground map's terrain (user, 2026-12-04: "a real landing map", as realistic as the game's own world):
// tiles of heights, ground colours and biomes that KSPSerialIO.Hmi samples from the body's live PQS
// (KSPHMIFlight.TerrainTile, format v1, docs/hmi.rst "DESCENT view"), the window the map shows, which tiles cover
// it, a disk cache on the Pi and the synthetic terrain of --demo-descent. Pure logic (no SDL): descentview.cpp
// turns a TerrainSet into the map texture once per change.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "descent.hpp"

namespace ksphmi {

constexpr int TERRAIN_MAX_LEVEL = 11;

/// One tile (TerrainFormat v1): level L spans 180 / 2^L degrees; 2^(L+1) columns from longitude -180, 2^L rows from
/// the north pole; size x size cells, rows north first.
struct TerrainTile {
    std::string body;
    int level = 0, x = 0, y = 0, size = 0;
    uint32_t sig = 0;
    bool ocean = false;
    std::vector<int16_t> heights;      ///< metres above sea level (the sea bed below 0)
    std::vector<uint8_t> rgb;          ///< ground colour per cell (all zero: none)
    bool has_color = false;
    std::vector<std::string> biomes;   ///< names
    std::vector<uint8_t> biome;        ///< index into biomes per cell, 255 none
};
/// "v1 tile ..." -> the tile; nothing for pending, none, another version or a malformed text.
std::optional<TerrainTile> parse_terrain_tile(const std::string& text);
/// "v1 pending" (the plugin is still sampling it).
bool terrain_tile_pending(const std::string& text);

double tile_span(int level);

struct TileId {
    int level = 0, x = 0, y = 0;
    bool operator<(const TileId& o) const {
        return level != o.level ? level < o.level : x != o.x ? x < o.x : y < o.y;
    }
    bool operator==(const TileId& o) const { return level == o.level && x == o.x && y == o.y; }
};

/// What the map shows: centre and spans in degrees (longitudes unwrapped around `clon`).
struct GeoWindow {
    double clat = 0, clon = 0, lat_span = 1, lon_span = 1;
    bool operator==(const GeoWindow& o) const {
        return clat == o.clat && clon == o.clon && lat_span == o.lat_span && lon_span == o.lon_span;
    }
};

/// The ground map's window for a descent: the path from the vessel to the impact (and MechJeb's site) with a margin,
/// at least `min_km` across, `aspect` = width / height on screen, equal distances across and up on a body of
/// `radius` m; the span moves in 25 % steps and the centre in 1/40 of it, so it changes only now and then.
GeoWindow descent_window(const std::vector<DescentSample>& path, std::optional<double> mj_lat,
                         std::optional<double> mj_lon, double aspect, double radius, double min_km = 24);

/// The tile level whose tiles span about half the window across (so about 128 cells across), and the tiles of
/// `level` that cover the window, nearest the centre first.
int terrain_level(const GeoWindow& w);
std::vector<TileId> tiles_covering(const GeoWindow& w, int level);

/// The tiles held for one body and terrain signature (immutable once published in a Snapshot).
struct TerrainSet {
    std::string body;
    uint32_t sig = 0;
    uint64_t revision = 0;   ///< grows with every tile added (the map texture's cache key)
    std::map<TileId, std::shared_ptr<const TerrainTile>> tiles;

    struct Sample {
        double height = 0;
        uint8_t r = 0, g = 0, b = 0;
        bool color = false;
        const std::string* biome = nullptr;   ///< nearest cell's biome, or null
        int level = 0;
    };
    /// The ground at (lat, lon), bilinear between cells, from the finest level up to `max_level` that has all four
    /// cells around it; nothing where no tile covers it.
    std::optional<Sample> at(double lat, double lon, int max_level = TERRAIN_MAX_LEVEL) const;
    /// Ocean flag of the tiles (the body has a sea).
    bool ocean() const;
};

/// The Pi's terrain cache folder: $KSPHMI_TERRAIN_CACHE, else $XDG_CACHE_HOME/ksphmi/terrain, else
/// ~/.cache/ksphmi/terrain; empty when there is no home (memory only).
std::string terrain_cache_dir();
/// The file of one tile in the cache folder (BODY-SIG/L_X_Y.txt, the plugin's own layout).
std::string terrain_cache_file(const std::string& dir, const std::string& body, uint32_t sig, const TileId& id);

/// Read / write one cached tile text (folders created as needed); false / nothing on any failure.
std::optional<std::string> terrain_load(const std::string& file);
bool terrain_save(const std::string& file, const std::string& text);

/// --demo-descent and the render tests: a synthetic Mun-like ground (rolling maria, craters with rims, three biomes)
/// in the tile format; `demo_terrain_height` is the same ground at one point. Never game data.
double demo_terrain_height(double lat, double lon);
TerrainTile demo_terrain_tile(const std::string& body, int level, int x, int y, int size = 64);
/// The demo's tile set covering `w` at the coarse and fine levels.
std::shared_ptr<const TerrainSet> demo_terrain(const std::string& body, const GeoWindow& w);

}  // namespace ksphmi
