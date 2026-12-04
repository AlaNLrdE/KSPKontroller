// The VESSEL 3D model: the real vessel's meshes as they are in flight (KSPSerialIO.Hmi.dll 0.19.13.0,
// KSPHMIFlight.VesselModel / VesselModelMesh / VesselModelTexture, text format v1, docs/hmi.rst "VESSEL 3D model"),
// drawn by the HMI with SDL_RenderGeometry: projected, lit, back-face culled and painter-sorted on the CPU, every
// texture in one atlas so the whole vessel is one textured draw call. No SDL here: parsing, the disk cache, the atlas
// and the projection are unit tested in ksphmi_core; Display uploads the atlas and submits the triangles.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "vesselwire.hpp"

namespace ksphmi {

/// FNV-1a 64 of the bytes, 16 lowercase hex digits (the format's content keys).
std::string fnv64_hex(std::string_view data);

/// One distinct mesh in its own space: positions, normals (one per vertex, from the text or smoothed from the
/// triangles), UVs (empty when the mesh has none) and one triangle list per submesh.
struct ModelMesh {
    std::string key;
    std::vector<Vec3f> pos, nrm;
    std::vector<std::array<float, 2>> uv;
    std::vector<std::vector<uint32_t>> subs;
    size_t triangles() const;
};
/// Format v1 mesh text; nullopt when it does not parse, an index is out of range or the key is not the FNV-1a 64 of
/// everything after the header line.
std::optional<ModelMesh> parse_model_mesh(std::string_view text);

/// A texture, ARGB8888 with the top row first (the texture's v = 1 edge).
struct ModelTexture {
    std::string key;
    int w = 0, h = 0;
    std::vector<uint32_t> argb;
};
/// A 24-bit BMP (BITMAPINFOHEADER, bottom-up or top-down).
std::optional<ModelTexture> decode_bmp(std::string_view bytes);
/// Format v1 texture text ("v=1 texture=KEY w=W h=H", "d=" base64 BMP); the key must be the BMP's FNV-1a 64.
std::optional<ModelTexture> parse_model_texture(std::string_view text);

struct ModelMaterial {
    std::string texture;  ///< key, "-" for none
    Rgb color{255, 255, 255};
};
/// A placed mesh: its wireframe part (same revision's part order), mesh key, the 3x4 transform into the root part's
/// frame (row-major 3x3, then the translation in metres) and one material per submesh.
struct ModelInstance {
    int part = 0;
    std::string mesh;
    std::array<float, 12> m{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    std::vector<ModelMaterial> materials;
};
struct ModelManifest {
    uint32_t revision = 0;
    int parts = 0;
    long long triangles = 0;
    std::vector<ModelInstance> instances;
    /// Every key it names, meshes first then textures, each once.
    std::vector<std::string> keys() const;
};
std::optional<ModelManifest> parse_model_manifest(std::string_view text);

/// A complete model: its manifest and every mesh and texture it names.
struct VesselModel {
    ModelManifest manifest;
    std::map<std::string, std::shared_ptr<const ModelMesh>> meshes;
    std::map<std::string, std::shared_ptr<const ModelTexture>> textures;
    uint32_t revision() const { return manifest.revision; }
};
/// A bundle (the fixtures): the manifest text followed by every mesh and texture text. nullopt unless complete.
std::optional<VesselModel> parse_model_bundle(std::string_view text);
/// The --demo model: the synthetic Kerbal X (tests/data/vessel_model_kerbal_x_v1.txt, tools/vessel_model_fixture.py)
/// matching demo_vessel_wire(); null when the file is missing or does not parse. Parsed once and shared.
std::shared_ptr<const VesselModel> demo_vessel_model();

/// Mesh and texture texts kept on disk by key (`<dir>/<key>.mesh`, `.tex`), so a vessel's parts are fetched from the
/// game once per machine. Reads check the content hash; a bad file is removed. Writes go through a temporary file.
class ModelDiskCache {
public:
    explicit ModelDiskCache(std::string dir) : dir_(std::move(dir)) {}
    /// $KSPHMI_MODEL_CACHE, else $XDG_CACHE_HOME/ksphmi/models, else ~/.cache/ksphmi/models (%LOCALAPPDATA% on
    /// Windows); "" when none is known (no disk cache).
    static std::string default_dir();
    std::optional<std::string> get(const std::string& key, bool texture) const;
    bool put(const std::string& key, bool texture, const std::string& text) const;
    const std::string& dir() const { return dir_; }

private:
    std::string path(const std::string& key, bool texture) const;
    std::string dir_;
};

/// The model flattened for drawing: every placed vertex in the root part's frame with its normal, atlas UV, base
/// colour and part, triangles front-face wound (Unity's clockwise), and the texture atlas (cell 0 is white for
/// untextured submeshes; a UV outside 0..1 is wrapped per triangle into its cell, and a triangle that crosses a
/// texture repeat is cut along the whole-number UV lines so each piece wraps into the cell on its own).
struct ModelGeometry {
    std::vector<Vec3f> pos, nrm;
    std::vector<std::array<float, 2>> uv;
    std::vector<Rgb> base;
    std::vector<uint16_t> part;
    std::vector<uint32_t> tris;
    int atlas_size = 0, atlas_cell = 0;
    std::vector<uint32_t> atlas;  ///< ARGB8888, atlas_size squared
    size_t textures = 0;
    size_t cut_triangles = 0;  ///< pieces of triangles cut where they cross a texture repeat (UV past a whole number)
};
/// `max_atlas`: the renderer's largest texture side.
ModelGeometry build_model_geometry(const VesselModel& model, int max_atlas = 2048);

/// Same layout as SDL_Vertex (position, colour, texture coordinate): Display passes the array straight to
/// SDL_RenderGeometry.
struct ModelVertex {
    float x, y;
    uint8_t r, g, b, a;
    float u, v;
};
/// One projected frame: vertices and the visible triangles' indices, farthest first.
struct ModelFrame {
    std::vector<ModelVertex> verts;
    std::vector<int> indices;
    size_t culled = 0;
};
/// Projects `g` with `proj` (the wireframe's spin, tilt and fit), lights each vertex (a fixed light from the upper
/// left front plus ambient), tints it by its part's Vessel Viewer colour in `mode` (from `wire`'s live state; REAL keeps
/// the textures' and materials' own colours), drops
/// back faces and sorts the rest farthest first.
void project_model(const ModelGeometry& g, const VesselWire& wire, VesselMode mode, const WireProjection& proj,
                   ModelFrame& out);
/// The tint over the real look: 30 % white plus 70 % of the mode colour.
Rgb model_tint(Rgb mode_color);

}  // namespace ksphmi
