// The game's own icons (gameart.hpp) as SDL textures, for the KSP1 Stock skin: one texture per atlas, each icon drawn
// as a textured quad (batched with the Canvas's other shapes). Display thread only; textures go through gpu::.
#pragma once

#include <map>
#include <memory>
#include <string>

#include "canvas.hpp"
#include "gameart.hpp"

namespace ksphmi {

class GameIcons {
public:
    GameIcons() = default;
    ~GameIcons();
    GameIcons(const GameIcons&) = delete;
    GameIcons& operator=(const GameIcons&) = delete;

    /// Use `art` (null: keep none); rebuilds the textures only when the art or the renderer changes.
    void set(Canvas& c, const std::shared_ptr<const GameArt>& art);
    bool ready() const { return !textures_.empty(); }
    bool has(const std::string& key) const;
    /// Draw icon `key` centred at (x, y), its larger side `size` pixels. A grey / white icon is multiplied by `tint`
    /// (as KSP tints its map icons with the orbit colour); a coloured one keeps its colours and takes only tint's
    /// alpha. The game's own tint (material colour) applies to both. False (nothing drawn) without that icon.
    bool draw(Canvas& c, const std::string& key, float x, float y, float size, Color tint = {255, 255, 255, 255}) const;
    /// The art in use (tests).
    const std::shared_ptr<const GameArt>& art() const { return art_; }

private:
    void release();
    std::shared_ptr<const GameArt> art_;
    std::map<std::string, SDL_Texture*> textures_;
    SDL_Renderer* renderer_ = nullptr;
};

}  // namespace ksphmi
