// The game's own icons for the KSP1 Stock skin (plugin 0.19.23.0, KSPHMIBodies.GameArt / GameArtPart; user,
// 2026-12-04: "the HMI must use the same icons as the game"): KSP's map view icons (vessel types, Ap / Pe / AN / DN,
// maneuver node, encounter / escape / impact, closest approach, bodies, launch sites, runway, KSC), the contract
// waypoint icons and the NavBall markers, copied by the plugin from the user's own running game into PNG atlases.
// Pure logic: parsing the description, decoding the atlases, the disk cache's paths. The pixels never leave the
// user's machines (the game PC, the Pi / Mac HMI and its cache ~/.cache/ksphmi/gameart); the repository only holds a
// synthetic atlas (tests/data/game_art_v1.txt, drawn by tools/gameart/synthetic_atlas.py).
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ksphmi {

/// One icon: where it sits in its atlas and how the game colours it.
struct GameSprite {
    std::string key, atlas, source;
    int x = 0, y = 0, w = 0, h = 0;  ///< pixels in the atlas, top-left origin
    int index = -1;                   ///< KSP's own index (MapNode.iconSprites) or -1
    uint8_t tint[4] = {255, 255, 255, 255};  ///< the colour the game multiplies it with (RGBA)
    /// The icon carries its own colours (NavBall markers): draw it untinted. Grey / white icons (map icons) take the
    /// colour KSP gives them at runtime (orbit colour, marker colour). Set when the atlas is decoded.
    bool coloured = false;
};

/// One atlas as GameArt() lists it.
struct GameAtlasInfo {
    std::string name, hash, source;
    int width = 0, height = 0, cell_w = 0, cell_h = 0;  ///< cell: KSP's grid (0 when the icons differ in size)
    size_t bytes = 0;
};

/// KSPHMIBodies.GameArt, format v1 ("v1 gameart", "atlas ...", "sprite ..." lines).
struct GameArtList {
    std::map<std::string, GameAtlasInfo> atlases;
    std::map<std::string, GameSprite> sprites;
};
std::optional<GameArtList> parse_game_art(const std::string& text);

/// KSPHMIBodies.GameArtPart, format v1 "v1 hash total offset base64"; empty for "" or anything malformed.
struct GameArtPart {
    std::string hash;
    size_t total = 0, offset = 0;
    std::vector<uint8_t> bytes;
};
std::optional<GameArtPart> parse_game_art_part(const std::string& text);

/// A decoded atlas: straight-alpha ARGB8888, top row first.
struct GameAtlas {
    GameAtlasInfo info;
    std::vector<uint32_t> argb;
};

/// The art the HMI draws with: atlases by name, sprites by key.
struct GameArt {
    std::string id;  ///< FNV-1a of the description: a new id means new art (textures rebuilt)
    std::map<std::string, std::shared_ptr<const GameAtlas>> atlases;
    std::map<std::string, GameSprite> sprites;
    /// The sprite of `key` whose atlas is present, or null.
    const GameSprite* find(const std::string& key) const;
};

/// The art from a description and its atlases' PNG files (by atlas name): each PNG must match its listed hash and
/// size; sprites of missing atlases are dropped. Null (with `why`) when no atlas decodes.
std::shared_ptr<const GameArt> make_game_art(const std::string& description, const std::map<std::string, std::vector<uint8_t>>& pngs,
                                             std::string* why = nullptr);
/// The shared fixture's format (the description followed by one GameArtPart reply per atlas): tests and --demo
/// (KSPHMI_GAME_ART=FILE). Null when the file is missing or broken.
std::shared_ptr<const GameArt> load_game_art_file(const std::string& path, std::string* why = nullptr);

/// The map key of a vessel type (the map report's snake case): "map.vessel.TYPE".
std::string game_art_vessel_key(const std::string& type);
/// Where the atlases are cached: $KSPHMI_GAME_ART_CACHE, else $XDG_CACHE_HOME/ksphmi/gameart, else ~/.cache/ksphmi/gameart.
std::string game_art_cache_dir();
/// <dir>/<name, %-escaped>-<hash>.png
std::string game_art_file(const std::string& dir, const std::string& name, const std::string& hash);

}  // namespace ksphmi
