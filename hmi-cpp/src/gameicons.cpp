#include "gameicons.hpp"

#include <algorithm>

#include "gputextures.hpp"
#include "log.hpp"

namespace ksphmi {

GameIcons::~GameIcons() { release(); }

void GameIcons::release() {
    for (auto& [name, t] : textures_) gpu::destroy(t);
    textures_.clear();
}

void GameIcons::set(Canvas& c, const std::shared_ptr<const GameArt>& art) {
    if (art == art_ && renderer_ == c.renderer()) return;
    if (art && art_ && art->id == art_->id && renderer_ == c.renderer()) return;
    c.flush();  // the batch may still use the old textures
    release();
    art_ = art;
    renderer_ = c.renderer();
    if (!art_) return;
    for (const auto& [name, atlas] : art_->atlases) {
        const GameAtlasInfo& info = atlas->info;
        SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormatFrom(const_cast<uint32_t*>(atlas->argb.data()), info.width, info.height,
                                                                  32, info.width * 4, SDL_PIXELFORMAT_ARGB8888);
        if (!surface) continue;
        SDL_Texture* t = gpu::from_surface(renderer_, surface);
        SDL_FreeSurface(surface);
        if (!t) {
            log::warning("ksphmi.display", "game art " + name + ": no texture: " + SDL_GetError());
            continue;
        }
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
#if SDL_VERSION_ATLEAST(2, 0, 12)
        SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
#endif
        textures_[name] = t;
    }
    log::info("ksphmi.display", "game art: " + std::to_string(textures_.size()) + " atlases ready (" + std::to_string(art_->sprites.size()) +
                                    " icons)");
}

bool GameIcons::has(const std::string& key) const {
    if (!art_) return false;
    const GameSprite* s = art_->find(key);
    return s && textures_.count(s->atlas);
}

bool GameIcons::draw(Canvas& c, const std::string& key, float x, float y, float size, Color tint) const {
    if (!art_) return false;
    const GameSprite* s = art_->find(key);
    if (!s) return false;
    const auto t = textures_.find(s->atlas);
    const auto a = art_->atlases.find(s->atlas);
    if (t == textures_.end() || a == art_->atlases.end()) return false;
    const float k = size / float(std::max(s->w, s->h)), hw = s->w * k / 2, hh = s->h * k / 2;
    const float W = float(a->second->info.width), H = float(a->second->info.height);
    const float u0 = s->x / W, v0 = s->y / H, u1 = (s->x + s->w) / W, v1 = (s->y + s->h) / H;
    auto mul = [](int a, int b) { return Uint8((a * b + 127) / 255); };
    const Color base = s->coloured ? Color{255, 255, 255, tint.a} : tint;
    const SDL_Color col{mul(base.r, s->tint[0]), mul(base.g, s->tint[1]), mul(base.b, s->tint[2]), mul(base.a, s->tint[3])};
    const SDL_Vertex v[4] = {{{x - hw, y - hh}, col, {u0, v0}},
                             {{x + hw, y - hh}, col, {u1, v0}},
                             {{x + hw, y + hh}, col, {u1, v1}},
                             {{x - hw, y + hh}, col, {u0, v1}}};
    const int idx[6] = {0, 1, 2, 0, 2, 3};
    c.triangles(t->second, v, 4, idx, 6);
    return true;
}

}  // namespace ksphmi
