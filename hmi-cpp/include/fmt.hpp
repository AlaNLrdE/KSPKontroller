// Number formatting for the screens: short strings that do not jump around.
#pragma once

#include <string>

namespace ksphmi::fmt {

// MinGW's plain "printf" checks Microsoft's format dialect (no %zu); its C++ runtime formats the C99 one.
#if defined(__MINGW32__)
std::string str(const char* format, ...) __attribute__((format(gnu_printf, 1, 2)));
#else
std::string str(const char* format, ...) __attribute__((format(printf, 1, 2)));
#endif

/// Metres as m / km / Mm / Gm: "950 m", "80.0 km", "12.40 Mm". "--" when not finite.
std::string distance(double m);
/// A fixed-width odometer reading: `digits` zero-padded digits and the unit that makes the value fit
/// (m below 10^digits m, then km, Mm, Gm; saturates only past the Gm range). Negative values read 0;
/// a value that is not finite gives dashes and "m".
struct Odometer {
    std::string digits;
    std::string unit;
};
Odometer odometer(double m, int digits = 7);
std::string speed(double ms);
/// Seconds as "45s", "12m 03s", "2h 05m", "3d 4h" (KSP days are 6 h unless day_hours says 24).
std::string duration(double s, int day_hours = 6);
/// A countdown as a clock: "1:05", "12:00", "1:02:03" past an hour (rounded to the second, negative reads 0:00);
/// "--" when not finite. The DESCENT title-row chips and the DESCENT plot's labels use it.
std::string mmss(double s);
/// A countdown in a data column ("T-1:05", "T-1:02:03", mmss) or "--" when unknown or already past (negative): the
/// ORBIT scene's data column and the NEXT EVENTS lists (owner, 2026-12-05: the same clocks as the DESCENT chips).
std::string countdown(double s);
/// Universal time as the KSP calendar date "Y1 D001 00:00:00".
std::string clock(double ut, int day_hours = 6, int year_days = 426);
std::string degrees(double v);
/// kRPC VesselSituation name to a label: "sub_orbital" -> "Sub-orbital".
std::string situation(const std::string& name);
/// A celestial body as players know it: KSP 1 names its star "Sun" internally (kRPC, bodyName); the game calls it
/// Kerbol. Every other name is returned unchanged.
std::string body(const std::string& name);
/// Python's round(): halves to even.
long long round_half_even(double v);

}  // namespace ksphmi::fmt
