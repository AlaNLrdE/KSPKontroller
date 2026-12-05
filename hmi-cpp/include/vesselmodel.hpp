// The VESSEL 3D model: the real vessel's meshes as they are in flight (KSPSerialIO.Hmi.dll 0.19.13.0,
// KSPHMIFlight.VesselModel / VesselModelMesh / VesselModelTexture, text format v1, docs/hmi.rst "VESSEL 3D model"),
// drawn by the HMI with SDL_RenderGeometry: projected, lit, back-face culled and painter-sorted on the CPU, every
// texture in one atlas so the whole vessel is one textured draw call. No SDL here: parsing, the disk cache, the atlas
// and the projection are unit tested in ksphmi_core; Display uploads the atlas and submits the triangles.
#pragma once

#include <array>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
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
/// One projected frame: vertices and the triangles' indices. Painter's frames (`depth_buffered` false) hold only the
/// front faces, farthest first. Depth-buffered frames hold every triangle in model order, each vertex's view depth in
/// pixels (`z`, larger is farther) and its colour lit from the other side (`back`, for triangles seen from behind).
struct ModelFrame {
    std::vector<ModelVertex> verts;
    std::vector<int> indices;
    size_t culled = 0;
    bool depth_buffered = false;
    std::vector<float> z;
    std::vector<std::array<uint8_t, 3>> back;
};
/// Projects `g` with `proj` (the wireframe's spin, tilt and fit), lights each vertex (a fixed light from the upper
/// left front plus ambient), tints it by its part's Vessel Viewer colour in `mode` (from `wire`'s live state; REAL keeps
/// the textures' and materials' own colours). Painter's frame (`depth_buffered` false): drops back faces and sorts the
/// rest farthest first (wrong for shells around other parts: interstages, fairings, engine mounts). Depth-buffered:
/// keeps every triangle for rasterize_model, back faces lit as seen from inside (two-sided lighting).
void project_model(const ModelGeometry& g, const VesselWire& wire, VesselMode mode, const WireProjection& proj,
                   ModelFrame& out, bool depth_buffered = false);
/// The same with the per-part tints already chosen (model_part_tints): what the render thread uses, so it never reads
/// the wireframe.
void project_model(const ModelGeometry& g, const std::vector<Rgb>& tint, const WireProjection& proj, ModelFrame& out,
                   bool depth_buffered);
/// Each wireframe part's tint in `mode` (white in REAL and WIRE: the model's own colours).
std::vector<Rgb> model_part_tints(const VesselWire& wire, VesselMode mode);

/// A depth-buffered software rendering of the model (docs/hmi.rst "VESSEL 3D model"): ARGB8888 colour (opaque black
/// background) and float depth, `w` x `h`. Only the rectangle drawn last time is cleared, and `dirty` is what changed
/// (last and this drawing's bounds), so the caller uploads only that part.
struct ModelRaster {
    int w = 0, h = 0;
    std::vector<uint32_t> color;
    std::vector<float> depth;
    std::vector<uint32_t> id;  ///< the nearest triangle's `shade` index per pixel (0xFFFFFFFF: none)
    /// A covering triangle's texel and colour planes over the pixel centres (value = k[0] + k[1] * x + k[2] * y).
    struct Shade {
        float u[3], v[3], r[3], g[3], b[3];
    };
    std::vector<Shade> shade;
    struct Box {
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;  ///< half-open; empty when x0 >= x1 or y0 >= y1
        bool empty() const { return x0 >= x1 || y0 >= y1; }
    };
    Box drawn, dirty;
    size_t triangles = 0, pixels = 0;  ///< last rasterization: triangles that won a pixel at some point, pixels shaded
    void resize(int width, int height);
};
/// Rasterizes a depth-buffered `frame` into `r` with a z-buffer in two passes (visibility: depth and the nearest
/// triangle per pixel; then each covered pixel shaded once) (nearest wins, a triangle seen from behind loses a pixel's
/// depth to a front face at the same place, so a two-sided panel never z-fights), affine (orthographic) interpolation,
/// bilinear texels from the ARGB8888 `atlas` (`atlas_size` squared) modulated by the vertex colours. A frame that is not
/// depth buffered draws nothing.
void rasterize_model(const ModelFrame& frame, const uint32_t* atlas, int atlas_size, ModelRaster& r);
/// The tint over the real look: 30 % white plus 70 % of the mode colour.
Rgb model_tint(Rgb mode_color);

/// Depth-buffered renders (project_model + rasterize_model) on a thread of their own, so the UI thread never waits for
/// one (a 53 000 triangle vessel takes about 8 ms on the PC, several times that on the Pi 4). One job at a time: start()
/// when idle, ready() when it is done, read raster() / frame() / job() / ms() and upload, then take(). render_now() is
/// the same on the caller's thread (the first image, a new size or mode). `threaded` false: start() renders at once.
class ModelRenderer {
public:
    struct Job {
        std::shared_ptr<const ModelGeometry> geometry;  ///< with its CPU atlas
        std::vector<Rgb> tint;                          ///< model_part_tints
        WireProjection proj;
        int w = 0, h = 0;                               ///< the raster
    };
    explicit ModelRenderer(bool threaded = true);
    ~ModelRenderer();
    ModelRenderer(const ModelRenderer&) = delete;
    ModelRenderer& operator=(const ModelRenderer&) = delete;
    /// Queues `job`; false (nothing done) unless idle.
    bool start(Job job);
    /// Renders `job` on this thread, after any job still running; a result not taken yet is replaced.
    void render_now(Job job);
    bool ready();
    bool idle();
    void take();
    /// Between ready() and take() only (the thread does not touch them then).
    ModelRaster& raster() { return raster_; }
    const ModelFrame& frame() const { return frame_; }
    const Job& job() const { return job_; }
    double ms() const { return ms_; }

private:
    enum class State { Idle, Queued, Running, Done };
    void run();
    void render(const Job& job);
    bool threaded_;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable wake_, done_;
    State state_ = State::Idle;
    bool quit_ = false;
    Job job_;
    ModelFrame frame_;
    ModelRaster raster_;
    double ms_ = 0;
};

}  // namespace ksphmi
