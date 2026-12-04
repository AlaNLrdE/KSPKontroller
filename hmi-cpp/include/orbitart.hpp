// Cached planet materials and green phosphor glass, shared by the Steampunk and Apollo ORBIT panels.
#pragma once
#include <SDL.h>

#include <string>
#include <vector>

#include <memory>

#include "bodylooks.hpp"
#include "canvas.hpp"
namespace ksphmi {
class OrbitArt {
   public:
    ~OrbitArt();
    OrbitArt() = default;
    OrbitArt(const OrbitArt&) = delete;
    OrbitArt& operator=(const OrbitArt&) = delete;
    static const std::vector<std::string>& stock_bodies();
    static std::string material_key(const std::string& name);
    static Color atmosphere_color(const std::string& name);
    /// The game's own looks (KSPHMIBodies), shared by every OrbitArt: a body with one is drawn from it as a lit
    /// sphere instead of its assets/bodies illustration. Display thread only; null keeps the illustrations.
    static void set_looks(std::shared_ptr<const BodyLooks> looks);
    static std::shared_ptr<const BodyLooks> looks();
    /// The game's look of `name` (game body name, or Kerbol / The Mun spellings), if any.
    static std::shared_ptr<const BodyLook> look(const std::string& name);
    /// The detail looks (KSPHMIBodies.DetailPart) of the bodies MAP VIEW draws large; display thread only.
    static void set_details(std::shared_ptr<const BodyDetails> details);
    static std::shared_ptr<const BodyDetail> detail(const std::string& name);
    /// The reliefs (KSPHMIBodies.Relief) of the bodies MAP VIEW draws large; display thread only.
    static void set_reliefs(std::shared_ptr<const BodyReliefs> reliefs);
    static std::shared_ptr<const BodyRelief> relief(const std::string& name);
    void body(Canvas& c, const std::string& name, double x, double y, double radius, bool crt);
    /// The scanline/vignette mask is baked once per viewport size, never per telemetry sample.
    void glass(Canvas& c, const Rect& viewport);

   private:
    SDL_Texture* planet(Canvas& c, const std::string& name, bool crt);
    std::string color_name_, phosphor_name_;
    SDL_Texture *color_ = nullptr, *phosphor_ = nullptr, *glass_ = nullptr;
    int glass_w_ = 0, glass_h_ = 0;
};
}  // namespace ksphmi
