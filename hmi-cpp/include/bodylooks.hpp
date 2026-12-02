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
