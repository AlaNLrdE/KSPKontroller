#include "vesselmodel.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <unordered_map>

#include "bodylooks.hpp"
#include "config.hpp"

namespace ksphmi {

namespace {

/// The text's lines, '\r' and trailing spaces removed, empty ones skipped.
std::vector<std::string_view> text_lines(std::string_view text) {
    std::vector<std::string_view> out;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view l = text.substr(start, end - start);
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.remove_suffix(1);
        if (!l.empty()) out.push_back(l);
        start = end + 1;
    }
    return out;
}

std::vector<std::string_view> split(std::string_view s, char sep) {
    std::vector<std::string_view> out;
    size_t start = 0;
    while (start <= s.size()) {
        size_t end = s.find(sep, start);
        if (end == std::string_view::npos) end = s.size();
        out.push_back(s.substr(start, end - start));
        start = end + 1;
    }
    return out;
}

/// Signed decimal integers separated by ':' or ','; false on anything else or more than 18 digits in one number.
bool integers(std::string_view s, std::vector<long long>& out) {
    out.clear();
    size_t i = 0;
    while (i < s.size()) {
        bool negative = false;
        if (s[i] == '-') negative = true, ++i;
        long long v = 0;
        int digits = 0;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            if (++digits > 18) return false;
            v = v * 10 + (s[i] - '0'), ++i;
        }
        if (!digits) return false;
        out.push_back(negative ? -v : v);
        if (i == s.size()) break;
        if (s[i] != ':' && s[i] != ',') return false;
        if (++i == s.size()) return false;  // a trailing separator
    }
    return true;
}

bool integer(std::string_view s, long long& v) {
    std::vector<long long> one;
    if (!integers(s, one) || one.size() != 1) return false;
    v = one[0];
    return true;
}

/// "k=v" fields of a header line.
std::map<std::string, std::string> fields(std::string_view line) {
    std::map<std::string, std::string> f;
    for (std::string_view item : split(line, ' ')) {
        const size_t eq = item.find('=');
        if (eq != std::string_view::npos) f[std::string(item.substr(0, eq))] = std::string(item.substr(eq + 1));
    }
    return f;
}

bool is_key(std::string_view k) {
    if (k.size() != 16) return false;
    for (char c : k)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

Vec3f normalized(Vec3f v) {
    const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (!(l > 1e-12f)) return {0, 1, 0};
    return {v[0] / l, v[1] / l, v[2] / l};
}

/// A polygon corner while a triangle is cut along whole-number UV lines (mesh space).
struct ClipVertex {
    Vec3f p, n;
    float u, v;
};

/// Sutherland-Hodgman: the part of `poly` with UV coordinate `axis` (0 = u, 1 = v) >= `at` (`keep_above`) or <= `at`.
std::vector<ClipVertex> clip_uv(const std::vector<ClipVertex>& poly, int axis, float at, bool keep_above) {
    std::vector<ClipVertex> out;
    auto coord = [&](const ClipVertex& q) { return axis == 0 ? q.u : q.v; };
    auto inside = [&](const ClipVertex& q) { return keep_above ? coord(q) >= at : coord(q) <= at; };
    for (size_t i = 0; i < poly.size(); ++i) {
        const ClipVertex &a = poly[i], &b = poly[(i + 1) % poly.size()];
        const bool ia = inside(a), ib = inside(b);
        if (ia) out.push_back(a);
        if (ia != ib) {
            const float k = (at - coord(a)) / (coord(b) - coord(a));
            ClipVertex c;
            for (int j = 0; j < 3; ++j) {
                c.p[size_t(j)] = a.p[size_t(j)] + k * (b.p[size_t(j)] - a.p[size_t(j)]);
                c.n[size_t(j)] = a.n[size_t(j)] + k * (b.n[size_t(j)] - a.n[size_t(j)]);
            }
            c.u = a.u + k * (b.u - a.u), c.v = a.v + k * (b.v - a.v);
            if (axis == 0) c.u = at;
            else c.v = at;
            out.push_back(c);
        }
    }
    return out;
}

std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

}  // namespace

std::string fnv64_hex(std::string_view data) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : data) h = (h ^ c) * 1099511628211ULL;
    static const char* const hex = "0123456789abcdef";
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i) out[size_t(i)] = hex[h & 15], h >>= 4;
    return out;
}

size_t ModelMesh::triangles() const {
    size_t n = 0;
    for (const auto& s : subs) n += s.size() / 3;
    return n;
}

std::optional<ModelMesh> parse_model_mesh(std::string_view text) {
    const size_t nl = text.find('\n');
    if (nl == std::string_view::npos) return std::nullopt;
    auto head = fields(text.substr(0, nl));
    if (head["v"] != "1" || !is_key(head["mesh"])) return std::nullopt;
    if (fnv64_hex(text.substr(nl + 1)) != head["mesh"]) return std::nullopt;
    long long verts = 0, subs = 0;
    if (!integer(head["verts"], verts) || !integer(head["subs"], subs) || verts < 0 || subs < 0 || verts > 4000000)
        return std::nullopt;
    ModelMesh m;
    m.key = head["mesh"];
    std::vector<long long> b, p, n, u, t;
    bool have_b = false, have_p = false;
    for (std::string_view l : text_lines(text.substr(nl + 1))) {
        if (l.size() < 2 || l[1] != '=') continue;
        const std::string_view body = l.substr(2);
        std::vector<long long>* into = nullptr;
        switch (l[0]) {
            case 'b': into = &b, have_b = true; break;
            case 'p': into = &p, have_p = true; break;
            case 'n': into = &n; break;
            case 'u': into = &u; break;
            case 't': into = &t; break;
            default: continue;  // unknown line kinds are ignored
        }
        if (!integers(body, *into)) return std::nullopt;
        if (l[0] == 't') {
            if (t.size() % 3) return std::nullopt;
            std::vector<uint32_t> tri(t.size());
            for (size_t i = 0; i < t.size(); ++i) {
                if (t[i] < 0 || t[i] >= verts) return std::nullopt;
                tri[i] = uint32_t(t[i]);
            }
            m.subs.push_back(std::move(tri));
        }
    }
    if (!have_b || !have_p || b.size() != 6 || p.size() != size_t(verts) * 3 || long(m.subs.size()) != subs ||
        (!n.empty() && n.size() != size_t(verts) * 3) || (!u.empty() && u.size() != size_t(verts) * 2))
        return std::nullopt;
    m.pos.resize(size_t(verts));
    for (size_t i = 0; i < size_t(verts); ++i)
        for (int a = 0; a < 3; ++a) {
            const double lo = double(b[size_t(a)]), hi = double(b[size_t(a) + 3]);
            m.pos[i][size_t(a)] = float((lo + double(p[3 * i + size_t(a)]) / 65535.0 * (hi - lo)) * 1e-6);
        }
    if (!u.empty()) {
        m.uv.resize(size_t(verts));
        for (size_t i = 0; i < size_t(verts); ++i) m.uv[i] = {float(u[2 * i] / 4096.0), float(u[2 * i + 1] / 4096.0)};
    }
    m.nrm.assign(size_t(verts), Vec3f{0, 0, 0});
    if (!n.empty()) {
        for (size_t i = 0; i < size_t(verts); ++i)
            m.nrm[i] = normalized({float(n[3 * i]), float(n[3 * i + 1]), float(n[3 * i + 2])});
    } else {  // smooth normals from the triangles (area weighted), Unity's winding: Cross(b - a, c - a) is outward
        for (const auto& s : m.subs)
            for (size_t i = 0; i + 2 < s.size(); i += 3) {
                const Vec3f &a = m.pos[s[i]], &bb = m.pos[s[i + 1]], &c = m.pos[s[i + 2]];
                const Vec3f e1{bb[0] - a[0], bb[1] - a[1], bb[2] - a[2]}, e2{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                const Vec3f f{e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
                for (uint32_t v : {s[i], s[i + 1], s[i + 2]})
                    for (int k = 0; k < 3; ++k) m.nrm[v][size_t(k)] += f[size_t(k)];
            }
        for (auto& v : m.nrm) v = normalized(v);
    }
    return m;
}

std::optional<ModelTexture> decode_bmp(std::string_view bytes) {
    auto le = [&](size_t at, int n) {
        uint32_t v = 0;
        for (int i = n - 1; i >= 0; --i) v = v << 8 | uint8_t(bytes[at + size_t(i)]);
        return v;
    };
    if (bytes.size() < 54 || bytes[0] != 'B' || bytes[1] != 'M') return std::nullopt;
    const uint32_t offset = le(10, 4), header = le(14, 4);
    const int32_t w = int32_t(le(18, 4)), h_raw = int32_t(le(22, 4));
    const uint32_t bpp = le(28, 2), compression = le(30, 4);
    if (header < 40 || (bpp != 24 && bpp != 32) || (compression != 0 && !(bpp == 32 && compression == 3))) return std::nullopt;
    const int h = h_raw < 0 ? -h_raw : h_raw;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return std::nullopt;
    const size_t px = bpp / 8, row = (size_t(w) * px + 3) & ~size_t(3);
    if (offset > bytes.size() || bytes.size() - offset < row * size_t(h)) return std::nullopt;
    ModelTexture t;
    t.w = w, t.h = h;
    t.argb.resize(size_t(w) * size_t(h));
    for (int y = 0; y < h; ++y) {
        const size_t src_row = h_raw > 0 ? size_t(h - 1 - y) : size_t(y);  // bottom-up files store the top row last
        const unsigned char* s = reinterpret_cast<const unsigned char*>(bytes.data()) + offset + src_row * row;
        for (int x = 0; x < w; ++x, s += px)
            t.argb[size_t(y) * size_t(w) + size_t(x)] = 0xFF000000u | uint32_t(s[2]) << 16 | uint32_t(s[1]) << 8 | s[0];
    }
    return t;
}

std::optional<ModelTexture> parse_model_texture(std::string_view text) {
    const auto ls = text_lines(text);
    if (ls.size() < 2) return std::nullopt;
    auto head = fields(ls[0]);
    long long w = 0, h = 0;
    if (head["v"] != "1" || !is_key(head["texture"]) || !integer(head["w"], w) || !integer(head["h"], h)) return std::nullopt;
    for (size_t i = 1; i < ls.size(); ++i) {
        if (ls[i].substr(0, 2) != "d=") continue;
        const auto raw = base64_decode(std::string(ls[i].substr(2)));
        if (!raw) return std::nullopt;
        const std::string_view bytes(reinterpret_cast<const char*>(raw->data()), raw->size());
        if (fnv64_hex(bytes) != head["texture"]) return std::nullopt;
        auto t = decode_bmp(bytes);
        if (!t || t->w != w || t->h != h) return std::nullopt;
        t->key = head["texture"];
        return t;
    }
    return std::nullopt;
}

std::vector<std::string> ModelManifest::keys() const {
    std::vector<std::string> out;
    std::set<std::string> seen;
    for (const auto& i : instances)
        if (seen.insert(i.mesh).second) out.push_back(i.mesh);
    for (const auto& i : instances)
        for (const auto& m : i.materials)
            if (m.texture != "-" && seen.insert(m.texture).second) out.push_back(m.texture);
    return out;
}

std::optional<ModelManifest> parse_model_manifest(std::string_view text) {
    const auto ls = text_lines(text);
    if (ls.empty()) return std::nullopt;
    auto head = fields(ls[0]);
    long long rev = 0, parts = 0, count = 0, tris = 0;
    if (head["v"] != "1" || !integer(head["rev"], rev) || !integer(head["parts"], parts) ||
        !integer(head["instances"], count) || rev < 0 || rev > 0xFFFFFFFFLL || parts < 0)
        return std::nullopt;
    integer(head["tris"], tris);
    ModelManifest m;
    m.revision = uint32_t(rev), m.parts = int(parts), m.triangles = tris;
    std::vector<long long> nums;
    for (size_t i = 1; i < ls.size(); ++i) {
        if (ls[i].substr(0, 2) != "i=") continue;
        const auto f = split(ls[i].substr(2), ',');
        long long part = 0;
        if (f.size() != 5 || !integer(f[0], part) || part < 0 || part >= parts || !is_key(f[1])) return std::nullopt;
        ModelInstance inst;
        inst.part = int(part), inst.mesh = std::string(f[1]);
        if (!integers(f[2], nums) || nums.size() != 9) return std::nullopt;
        for (size_t k = 0; k < 9; ++k) inst.m[k] = float(nums[k] / 10000.0);
        if (!integers(f[3], nums) || nums.size() != 3) return std::nullopt;
        for (size_t k = 0; k < 3; ++k) inst.m[9 + k] = float(nums[k] / 1000.0);
        for (std::string_view mat : split(f[4], ';')) {
            const size_t slash = mat.find('/');
            if (slash == std::string_view::npos || mat.size() - slash != 7) return std::nullopt;
            ModelMaterial mm;
            mm.texture = std::string(mat.substr(0, slash));
            if (mm.texture != "-" && !is_key(mm.texture)) return std::nullopt;
            const std::string hex(mat.substr(slash + 1));
            char* end = nullptr;
            const unsigned long c = std::strtoul(hex.c_str(), &end, 16);
            if (!end || *end) return std::nullopt;
            mm.color = Rgb{uint8_t(c >> 16), uint8_t(c >> 8), uint8_t(c)};
            inst.materials.push_back(mm);
        }
        m.instances.push_back(std::move(inst));
    }
    if (long(m.instances.size()) != count) return std::nullopt;
    return m;
}

std::optional<VesselModel> parse_model_bundle(std::string_view text) {
    std::vector<std::string_view> blocks;
    size_t start = 0;
    while (start < text.size()) {
        size_t next = text.find("\nv=1 ", start);
        const size_t end = next == std::string_view::npos ? text.size() : next + 1;
        blocks.push_back(text.substr(start, end - start));
        start = end;
    }
    if (blocks.empty()) return std::nullopt;
    auto manifest = parse_model_manifest(blocks[0]);
    if (!manifest) return std::nullopt;
    VesselModel model;
    model.manifest = std::move(*manifest);
    for (size_t i = 1; i < blocks.size(); ++i) {
        if (blocks[i].substr(0, 9) == "v=1 mesh=") {
            auto m = parse_model_mesh(blocks[i]);
            if (!m) return std::nullopt;
            const std::string key = m->key;  // C++17: the right side is evaluated (and moved) first
            model.meshes[key] = std::make_shared<const ModelMesh>(std::move(*m));
        } else if (blocks[i].substr(0, 12) == "v=1 texture=") {
            auto t = parse_model_texture(blocks[i]);
            if (!t) return std::nullopt;
            const std::string key = t->key;
            model.textures[key] = std::make_shared<const ModelTexture>(std::move(*t));
        }
    }
    for (const auto& k : model.manifest.keys())
        if (!model.meshes.count(k) && !model.textures.count(k)) return std::nullopt;
    return model;
}

std::shared_ptr<const VesselModel> demo_vessel_model() {
    static const std::shared_ptr<const VesselModel> demo = []() -> std::shared_ptr<const VesselModel> {
        const char* live = std::getenv("KSPHMI_DEMO_VESSEL");  // a dumped live vessel (demo_vessel_wire())
        auto m = parse_model_bundle(read_file(live && *live ? std::string(live) + "/vessel_model.txt"
                                                            : find_app_dir() + "/tests/data/vessel_model_kerbal_x_v1.txt"));
        if (!m) return nullptr;
        return std::make_shared<const VesselModel>(std::move(*m));
    }();
    return demo;
}

// ------------------------------------------------------------------------------------------------- disk cache
std::string ModelDiskCache::default_dir() {
    auto env = [](const char* name) -> std::string {
        const char* v = std::getenv(name);
        return v && *v ? v : "";
    };
    if (const auto d = env("KSPHMI_MODEL_CACHE"); !d.empty()) return d;
    if (const auto d = env("XDG_CACHE_HOME"); !d.empty()) return d + "/ksphmi/models";
#ifdef _WIN32
    if (const auto d = env("LOCALAPPDATA"); !d.empty()) return d + "/ksphmi/models";
#endif
    if (const auto d = env("HOME"); !d.empty()) return d + "/.cache/ksphmi/models";
    return "";
}

std::string ModelDiskCache::path(const std::string& key, bool texture) const {
    return dir_ + "/" + key + (texture ? ".tex" : ".mesh");
}

std::optional<std::string> ModelDiskCache::get(const std::string& key, bool texture) const {
    if (dir_.empty() || !is_key(key)) return std::nullopt;
    std::ifstream in(path(key, texture), std::ios::binary);
    if (!in) return std::nullopt;
    std::stringstream ss;
    ss << in.rdbuf();
    std::string text = ss.str();
    // The key is the content hash: a truncated or foreign file is dropped and fetched again.
    const bool ok = texture ? parse_model_texture(text).has_value()
                            : text.find('\n') != std::string::npos && fnv64_hex(std::string_view(text).substr(text.find('\n') + 1)) == key &&
                                  text.compare(0, 9 + key.size(), "v=1 mesh=" + key) == 0;
    if (!ok || (texture && text.compare(0, 12 + key.size(), "v=1 texture=" + key) != 0)) {
        std::error_code ec;
        std::filesystem::remove(path(key, texture), ec);
        return std::nullopt;
    }
    return text;
}

bool ModelDiskCache::put(const std::string& key, bool texture, const std::string& text) const {
    if (dir_.empty() || !is_key(key)) return false;
    std::error_code ec;
    std::filesystem::create_directories(dir_, ec);
    const std::string final_path = path(key, texture), tmp = final_path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << text;
        if (!out) return false;
    }
    std::filesystem::rename(tmp, final_path, ec);
    return !ec;
}

// --------------------------------------------------------------------------------------------------- geometry
ModelGeometry build_model_geometry(const VesselModel& model, int max_atlas) {
    ModelGeometry g;
    // The atlas: cell 0 white, then each texture scaled into its own square cell.
    std::vector<std::string> tex_keys;
    for (const auto& k : model.manifest.keys())
        if (model.textures.count(k)) tex_keys.push_back(k);
    g.textures = tex_keys.size();
    const int cells = int(tex_keys.size()) + 1;
    int cell = 128, cols = 1, size = 1;
    for (;;) {
        cols = int(std::ceil(std::sqrt(double(cells))));
        size = 1;
        while (size < cols * cell) size *= 2;
        if (size <= std::max(64, max_atlas) || cell <= 16) break;
        cell /= 2;
    }
    g.atlas_size = size, g.atlas_cell = cell;
    g.atlas.assign(size_t(size) * size_t(size), 0xFF808080u);
    std::map<std::string, int> cell_of;
    auto fill_cell = [&](int index, const ModelTexture* t) {
        const int cx = (index % cols) * cell, cy = (index / cols) * cell;
        for (int y = 0; y < cell; ++y)
            for (int x = 0; x < cell; ++x) {
                uint32_t c = 0xFFFFFFFFu;
                if (t && t->w > 0 && t->h > 0) {  // nearest texel of the cell's pixel centre
                    const int tx = std::min(t->w - 1, int((x + .5) * t->w / cell)), ty = std::min(t->h - 1, int((y + .5) * t->h / cell));
                    c = t->argb[size_t(ty) * size_t(t->w) + size_t(tx)];
                }
                g.atlas[size_t(cy + y) * size_t(size) + size_t(cx + x)] = c;
            }
    };
    fill_cell(0, nullptr);
    for (size_t i = 0; i < tex_keys.size(); ++i) {
        cell_of[tex_keys[i]] = int(i) + 1;
        fill_cell(int(i) + 1, model.textures.at(tex_keys[i]).get());
    }
    auto atlas_uv = [&](int index, float u, float v) -> std::array<float, 2> {
        // Inset half a texel so linear filtering never reads the neighbouring cell; the texture's v = 1 is its top row.
        const float cx = float((index % cols) * cell), cy = float((index / cols) * cell), span = float(cell - 1);
        return {(cx + .5f + std::clamp(u, 0.f, 1.f) * span) / float(size), (cy + .5f + (1.f - std::clamp(v, 0.f, 1.f)) * span) / float(size)};
    };

    for (const ModelInstance& inst : model.manifest.instances) {
        const auto found = model.meshes.find(inst.mesh);
        if (found == model.meshes.end()) continue;
        const ModelMesh& mesh = *found->second;
        const auto& M = inst.m;
        const float det = M[0] * (M[4] * M[8] - M[5] * M[7]) - M[1] * (M[3] * M[8] - M[5] * M[6]) + M[2] * (M[3] * M[7] - M[4] * M[6]);
        if (!std::isfinite(det) || std::fabs(det) < 1e-12f) continue;
        // Normals go through the cofactor matrix (inverse transpose times det), flipped with a mirroring transform.
        const float cof[9] = {M[4] * M[8] - M[5] * M[7], M[5] * M[6] - M[3] * M[8], M[3] * M[7] - M[4] * M[6],
                              M[2] * M[7] - M[1] * M[8], M[0] * M[8] - M[2] * M[6], M[1] * M[6] - M[0] * M[7],
                              M[1] * M[5] - M[2] * M[4], M[2] * M[3] - M[0] * M[5], M[0] * M[4] - M[1] * M[3]};
        const float sign = det < 0 ? -1.f : 1.f;
        const uint16_t part = uint16_t(std::clamp(inst.part, 0, 65535));
        for (size_t s = 0; s < mesh.subs.size(); ++s) {
            const ModelMaterial mat = s < inst.materials.size() ? inst.materials[s] : ModelMaterial{"-", {255, 255, 255}};
            const auto c = cell_of.find(mat.texture);
            const int index = c == cell_of.end() || mesh.uv.empty() ? 0 : c->second;
            // A vertex per (mesh vertex, UV wrap shift): the usual shift (0, 0) is shared by its triangles.
            std::vector<int32_t> shared(mesh.pos.size(), -1);
            std::unordered_map<uint64_t, uint32_t> shifted;
            auto place = [&](const Vec3f& p, const Vec3f& n, float u, float v) -> uint32_t {
                g.pos.push_back({M[0] * p[0] + M[1] * p[1] + M[2] * p[2] + M[9], M[3] * p[0] + M[4] * p[1] + M[5] * p[2] + M[10],
                                 M[6] * p[0] + M[7] * p[1] + M[8] * p[2] + M[11]});
                g.nrm.push_back(normalized({sign * (cof[0] * n[0] + cof[1] * n[1] + cof[2] * n[2]),
                                            sign * (cof[3] * n[0] + cof[4] * n[1] + cof[5] * n[2]),
                                            sign * (cof[6] * n[0] + cof[7] * n[1] + cof[8] * n[2])}));
                g.uv.push_back(atlas_uv(index, u, v));
                g.base.push_back(mat.color);
                g.part.push_back(part);
                return uint32_t(g.pos.size() - 1);
            };
            auto emit = [&](uint32_t v, int su, int sv) -> uint32_t {
                const bool plain = su == 0 && sv == 0;
                const uint64_t id = uint64_t(v) << 24 ^ uint64_t(uint32_t(su + 2048) & 0xFFF) << 12 ^ uint64_t(uint32_t(sv + 2048) & 0xFFF);
                if (plain && shared[v] >= 0) return uint32_t(shared[v]);
                if (!plain) {
                    const auto it = shifted.find(id);
                    if (it != shifted.end()) return it->second;
                }
                const uint32_t out = index == 0 ? place(mesh.pos[v], mesh.nrm[v], .5f, .5f)
                                                : place(mesh.pos[v], mesh.nrm[v], mesh.uv[v][0] - float(su), mesh.uv[v][1] - float(sv));
                if (plain) shared[v] = int32_t(out);
                else shifted[id] = out;
                return out;
            };
            auto triangle = [&](uint32_t a, uint32_t b, uint32_t c) {
                g.tris.push_back(a);
                if (det < 0) g.tris.push_back(c), g.tris.push_back(b);  // a mirror turns the winding round
                else g.tris.push_back(b), g.tris.push_back(c);
            };
            const auto& t = mesh.subs[s];
            for (size_t i = 0; i + 2 < t.size(); i += 3) {
                int su = 0, sv = 0;
                if (index != 0) {
                    float mu = 1e30f, mv = 1e30f, xu = -1e30f, xv = -1e30f;
                    for (int k = 0; k < 3; ++k) {
                        const auto& q = mesh.uv[t[i + size_t(k)]];
                        mu = std::min(mu, q[0]), mv = std::min(mv, q[1]), xu = std::max(xu, q[0]), xv = std::max(xv, q[1]);
                    }
                    su = int(std::clamp(std::floor(mu + 1e-4f), -2000.f, 2000.f)), sv = int(std::clamp(std::floor(mv + 1e-4f), -2000.f, 2000.f));
                    const int tiles_u = int(std::ceil(xu - 1e-4f)) - su, tiles_v = int(std::ceil(xv - 1e-4f)) - sv;
                    if ((tiles_u > 1 || tiles_v > 1) && tiles_u <= 8 && tiles_v <= 8) {
                        // The triangle crosses a texture repeat (KSP tiles textures; one atlas cell cannot): cut it
                        // along the whole-number UV lines, each piece in its own repeat of the cell.
                        std::vector<ClipVertex> poly;
                        for (int k = 0; k < 3; ++k) {
                            const uint32_t v = t[i + size_t(k)];
                            poly.push_back({mesh.pos[v], mesh.nrm[v], mesh.uv[v][0], mesh.uv[v][1]});
                        }
                        for (int tu = su; tu < su + tiles_u; ++tu) {
                            const auto column = clip_uv(clip_uv(poly, 0, float(tu), true), 0, float(tu + 1), false);
                            for (int tv = sv; tv < sv + tiles_v && column.size() >= 3; ++tv) {
                                const auto piece = clip_uv(clip_uv(column, 1, float(tv), true), 1, float(tv + 1), false);
                                if (piece.size() < 3) continue;
                                std::vector<uint32_t> ids;
                                for (const ClipVertex& q : piece) {
                                    // Inside its repeat: a cut vertex on the far edge is u = 1 there, not 0 of the next.
                                    ids.push_back(place(q.p, normalized(q.n), std::clamp(q.u - float(tu), 0.f, 1.f),
                                                        std::clamp(q.v - float(tv), 0.f, 1.f)));
                                }
                                for (size_t k = 1; k + 1 < ids.size(); ++k) triangle(ids[0], ids[k], ids[k + 1]);
                                ++g.cut_triangles;
                            }
                        }
                        continue;
                    }
                }
                triangle(emit(t[i], su, sv), emit(t[i + 1], su, sv), emit(t[i + 2], su, sv));
            }
        }
    }
    return g;
}

Rgb model_tint(Rgb c) {
    auto ch = [](uint8_t v) { return uint8_t(std::lround(255 * .3 + v * .7)); };
    return {ch(c.r), ch(c.g), ch(c.b)};
}

void project_model(const ModelGeometry& g, const VesselWire& wire, VesselMode mode, const WireProjection& proj,
                   ModelFrame& out) {
    const size_t n = g.pos.size();
    out.verts.resize(n);
    out.indices.clear();
    out.culled = 0;
    // Per part: the tint of its mode colour (parts the wireframe does not know stay untinted).
    std::vector<Rgb> tint(wire.parts.size());
    for (size_t i = 0; i < wire.parts.size(); ++i)  // REAL: the model's own colours
        tint[i] = vessel_mode_plain(mode) ? Rgb{255, 255, 255} : model_tint(vv_part_color(wire.parts[i], mode));
    // View space: x right, y up, z away from the viewer (the camera looks from the vessel's -z side, from above).
    const float cs = float(proj.cs), sn = float(proj.sn), ct = float(proj.ct), st = float(proj.st), scale = float(proj.scale);
    const float ox = float(proj.ox), oy = float(proj.oy), cx = float(proj.cx), cy = float(proj.cy), cz = float(proj.cz);
    const Vec3f light = normalized({-.45f, .6f, -.66f});
    std::vector<float> depth(n);
    for (size_t i = 0; i < n; ++i) {
        const Vec3f& p = g.pos[i];
        const float dx = p[0] - cx, dy = p[1] - cy, dz = p[2] - cz;
        const float x1 = dx * cs + dz * sn, z1 = -dx * sn + dz * cs;
        const float up = dy * ct - z1 * st;
        depth[i] = dy * st + z1 * ct;
        const Vec3f& q = g.nrm[i];
        const float nx = q[0] * cs + q[2] * sn, nz1 = -q[0] * sn + q[2] * cs;
        const float ny = q[1] * ct - nz1 * st, nz = q[1] * st + nz1 * ct;
        const float diffuse = std::max(0.f, nx * light[0] + ny * light[1] + nz * light[2]);
        const float facing = std::max(0.f, -nz);  // a little light along the view, so faces edge-on stay readable
        const float k = .28f + .72f * diffuse + .12f * facing;
        const Rgb t = g.part[i] < tint.size() ? tint[g.part[i]] : Rgb{255, 255, 255};
        const Rgb b = g.base[i];
        auto ch = [&](uint8_t base, uint8_t tt) { return uint8_t(std::min(255.f, base * (tt / 255.f) * k)); };
        ModelVertex& v = out.verts[i];
        v.x = ox + scale * x1, v.y = oy - scale * up;
        v.r = ch(b.r, t.r), v.g = ch(b.g, t.g), v.b = ch(b.b, t.b), v.a = 255;
        v.u = g.uv[i][0], v.v = g.uv[i][1];
    }
    // Back faces go (Unity's front face is clockwise on screen: a positive cross product with y down), the rest is
    // drawn farthest first by its NEAREST corner (then its centre). Sorted by the centre, a tank's 3 m wall triangle
    // (centre halfway down) was drawn under the tank's own interior seen through its open top (well floor, dome:
    // higher, so their centres were nearer from above), a dark band with orange triangles below a live decoupler
    // (2026-12-04); by the nearest corner the wall's top edge wins, and what lies proud of a hull (pipes, skirts,
    // panels, whose near corners are nearer than the hull's at the same height) still draws over it. Splitting big
    // triangles instead fixed the band but interleaved coplanar details (ribs, pipes) into zigzags.
    struct Order {
        float nearest, sum;
        uint32_t t;
    };
    std::vector<Order> order;
    order.reserve(g.tris.size() / 3);
    for (size_t t = 0; t + 2 < g.tris.size(); t += 3) {
        const ModelVertex &a = out.verts[g.tris[t]], &b = out.verts[g.tris[t + 1]], &c = out.verts[g.tris[t + 2]];
        const float cross = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (!(cross > 0)) {
            ++out.culled;
            continue;
        }
        const float da = depth[g.tris[t]], db = depth[g.tris[t + 1]], dc = depth[g.tris[t + 2]];
        order.push_back({std::min({da, db, dc}), da + db + dc, uint32_t(t)});
    }
    std::sort(order.begin(), order.end(), [](const Order& l, const Order& r) {
        if (l.nearest != r.nearest) return l.nearest > r.nearest;
        if (l.sum != r.sum) return l.sum > r.sum;
        return l.t < r.t;
    });
    out.indices.reserve(order.size() * 3);
    for (const auto& o : order) {
        out.indices.push_back(int(g.tris[o.t]));
        out.indices.push_back(int(g.tris[o.t + 1]));
        out.indices.push_back(int(g.tris[o.t + 2]));
    }
}

}  // namespace ksphmi
