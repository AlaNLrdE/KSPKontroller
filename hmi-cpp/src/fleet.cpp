#include "fleet.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace ksphmi {
namespace {

std::string upper(std::string text) {
    for (char& ch : text) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return text;
}

}  // namespace

bool dimmed(const FleetVessel& v) {
    return v.type == "debris" || v.name.find("(derelict)") != std::string::npos;
}

std::string program_value(double v) {
    if (!std::isfinite(v)) return "--";
    const bool negative = v < 0;
    long long n = std::llround(std::fabs(v));
    std::string digits = std::to_string(n), out;
    for (size_t i = 0; i < digits.size(); ++i) {
        if (i && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return negative ? "-" + out : out;
}

std::vector<FleetRow> fleet_rows(const Fleet& f) {
    std::vector<FleetRow> rows;
    std::vector<const FleetVessel*> coming_down;
    for (const FleetVessel& v : f.vessels)
        if (v.decaying() && v.type != "debris") coming_down.push_back(&v);
    // Debris coming down is still worth a line: it can hit something on the way.
    for (const FleetVessel& v : f.vessels)
        if (v.decaying() && v.type == "debris") coming_down.push_back(&v);
    if (!coming_down.empty()) {
        rows.push_back({FleetRow::Heading, "COMING DOWN", nullptr, int(coming_down.size())});
        for (const FleetVessel* v : coming_down) rows.push_back({FleetRow::Alert, v->name, v, 0});
    }
    // Body order: each planet nearest first, then its moons; anything else (Kerbol, unknown bodies) after.
    std::vector<std::string> order;
    for (const FleetBody& b : f.bodies)
        if (b.parent.empty()) {
            order.push_back(b.name);
            for (const FleetBody& m : f.bodies)
                if (m.parent == b.name) order.push_back(m.name);
        }
    for (const FleetVessel& v : f.vessels)
        if (std::find(order.begin(), order.end(), v.body) == order.end()) order.push_back(v.body);
    for (const std::string& body : order) {
        std::vector<const FleetVessel*> here;
        for (const FleetVessel& v : f.vessels)
            if (v.body == body) here.push_back(&v);
        if (here.empty()) continue;
        std::stable_sort(here.begin(), here.end(), [](const FleetVessel* a, const FleetVessel* b) {
            // crewed first, debris and derelicts last
            const int ka = a->crew > 0 ? 0 : dimmed(*a) ? 2 : 1, kb = b->crew > 0 ? 0 : dimmed(*b) ? 2 : 1;
            return ka < kb;
        });
        rows.push_back({FleetRow::Heading, upper(body), nullptr, int(here.size())});
        for (const FleetVessel* v : here) rows.push_back({FleetRow::Vessel, v->name, v, 0});
    }
    return rows;
}

std::vector<std::vector<FleetRow>> fleet_pages(const std::vector<FleetRow>& rows, size_t per_page) {
    per_page = std::max<size_t>(2, per_page);
    std::vector<std::vector<FleetRow>> pages;
    std::vector<FleetRow> page;
    const FleetRow* heading = nullptr;
    for (const FleetRow& r : rows) {
        const bool head = r.kind == FleetRow::Heading;
        // a heading never ends a page (visual QA AP-07, K2-36): it starts the next one with its first row
        if (page.size() == per_page || (head && page.size() + 1 == per_page)) pages.push_back(std::move(page)), page.clear();
        // a page that starts inside a group repeats the group's heading (K1-27)
        if (page.empty() && !head && heading) page.push_back(*heading);
        page.push_back(r);
        if (head) heading = &r;
    }
    if (!page.empty() || pages.empty()) pages.push_back(std::move(page));
    return pages;
}

}  // namespace ksphmi
