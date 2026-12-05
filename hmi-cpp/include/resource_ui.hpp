#pragma once
#include "model.hpp"
#include <cctype>

namespace ksphmi {
/// True when `name` is one of KSP 1's six fixed slots (RESOURCE_NAMES).
inline bool hmi_fixed_resource(const std::string& name) {
    for (const char* fixed : RESOURCE_NAMES) if (name == fixed) return true;
    return false;
}
/// A game resource name as a label: "LqdMethane" -> "LQD METHANE" (a space before each capital after a lower-case
/// letter, then upper case).
inline std::string hmi_resource_label(const std::string& name) {
    if (name == "ElectricCharge") return "ELECTRICITY";
    if (name == "MonoPropellant") return "MONOPROPELLANT";
    std::string label;
    for (size_t i = 0; i < name.size(); ++i) {
        const auto ch = static_cast<unsigned char>(name[i]);
        if (i && std::isupper(ch) && std::islower(static_cast<unsigned char>(name[i - 1]))) label += ' ';
        label += char(std::toupper(ch));
    }
    return label;
}
/// KSP 1 (kRPC): the six fixed slots, then every other resource the vessel holds (user, 2026-12-04: LqdMethane and
/// other mod propellants were missing). Sources with their own names (KSP 2 Redux, EVA): only those.
inline std::vector<std::string> hmi_resource_names(const Snapshot& s) {
    if (!s.systems || !s.systems->native_resources) {
        std::vector<std::string> names(RESOURCE_NAMES.begin(), RESOURCE_NAMES.end());
        if (s.systems)
            for (const auto& r : s.systems->resources)
                if (!hmi_fixed_resource(r.name) && r.capacity.value_or(0) > 0) names.push_back(r.name);
        return names;
    }
    std::vector<std::string> names;
    for (const auto& r : s.systems->resources) if (r.capacity.value_or(0) > 0) names.push_back(r.name);
    return names;
}
inline std::vector<std::string> hmi_resource_labels(const Snapshot& s, const char* const* legacy) {
    auto labels = hmi_resource_names(s);
    const bool native = s.systems && s.systems->native_resources;
    for (size_t i = 0; i < labels.size(); ++i)
        labels[i] = !native && i < RESOURCE_NAMES.size() ? std::string(legacy[i]) : hmi_resource_label(labels[i]);
    return labels;
}
}
