// The single flight caution every skin shows (owner, 2026-12-05): one priority order for Apollo's fourth lamp,
// Steampunk's CAUTION lamp, the KSP1/KSP2 status button and Classic's header word. Pure logic, no SDL.
#pragma once

#include <array>
#include <optional>
#include <string>

#include "model.hpp"

namespace ksphmi {

/// In priority order: the first active one is the caution shown.
enum class Caution { NoLink, NoData, PeSurf, PeAtmo, LowPower, LowFuel, Escape, None };

/// NO LINK > NO DATA > PE SURF > PE ATMO > LOW PWR > LOW FUEL > ESCAPE.
constexpr std::array<Caution, 7> CAUTION_ORDER = {Caution::NoLink, Caution::NoData,   Caution::PeSurf, Caution::PeAtmo,
                                                  Caution::LowPower, Caution::LowFuel, Caution::Escape};

/// Which cautions are active. Each skin keeps its own inputs (its fuel measure); the order is shared.
struct CautionFlags {
    bool no_link = false;    ///< still searching for the game (State::Connecting)
    bool no_data = false;    ///< a flight snapshot not refreshed for 3 s
    bool pe_surf = false;    ///< in flight, off the ground, periapsis below the surface (red)
    bool pe_atmo = false;    ///< in flight, off the ground, periapsis in the atmosphere
    bool low_power = false;  ///< in flight, ElectricCharge at or below gauges::WARN_BELOW
    bool low_fuel = false;   ///< in flight, the skin's fuel fraction at or below gauges::WARN_BELOW
    bool escape = false;     ///< in flight, a hyperbolic orbit
    bool active(Caution c) const;
};

/// The fraction of the first resource with this name, if the vessel has it and both amounts are known.
std::optional<double> resource_fraction(const Snapshot& s, const char* name);

/// The shared inputs; `fuel` is the skin's fuel fraction (LiquidFuel, or KSP's lowest native resource).
/// Periapsis cautions are off on the ground: a ballistic arc there means nothing.
CautionFlags caution_flags(const Snapshot& s, double now, std::optional<double> fuel);

/// The first active caution in CAUTION_ORDER, or Caution::None.
Caution top_caution(const CautionFlags& flags);

/// How many active cautions the shown one hides (the "+N" after its legend): all active ones but the first.
int other_cautions(const CautionFlags& flags);

/// The legend with the hidden count: "NO DATA +3", or the legend alone when nothing else is active.
std::string caution_text(const std::string& legend, int others);

/// How a value is coloured where it is shown, apart from the caution window (R-001c, R-020).
enum class Level { Normal, Warn, Bad };

/// PERIAPSIS: Bad below the surface, Warn inside the atmosphere; Normal on the ground, like the cautions.
Level periapsis_level(const Snapshot& s);

/// A resource fraction: Bad at or below gauges::BAD_BELOW, Warn at or below WARN_BELOW, Normal otherwise or unknown.
Level resource_level(std::optional<double> fraction);

/// R-005: the word that repeats a resource's colour for readers who cannot tell amber from green: "CRIT" (Bad),
/// "LOW" (Warn), "" otherwise. Drawn next to the readout in every skin, never instead of the colour.
const char* resource_tag(std::optional<double> fraction);

/// Red (warning) rather than amber (caution): NO LINK and PE SURF.
bool caution_red(Caution c);

/// The short annunciator legend: "NO LINK", "NO DATA", "PE SURF", "PE ATMO", "LOW PWR", "LOW FUEL", "ESCAPE", "".
const char* caution_legend(Caution c);

}  // namespace ksphmi
