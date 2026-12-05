#include "dualscreen.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>
#include <tuple>

#if defined(__linux__)
#include <dirent.h>
#endif

namespace ksphmi {

RotatedRect panel_dest(const Box& r, int pw, int ph, int rotation) {
    const Point2 c = canvas_to_panel(r.x + r.w / 2.0, r.y + r.h / 2.0, pw, ph, rotation);
    return {c.first - r.w / 2.0, c.second - r.h / 2.0, double(r.w), double(r.h)};
}

int strip_height(int w, int h) {
    (void)w;
    return std::min(std::max(150, h / 12), std::max(1, h / 4));
}

int status_bar_height(int w, int h) {
    (void)w;
    return std::max(48, h / 32);
}

ScreenLayout screen_layout(int pw, int ph, int rotation, double scale, bool strip, bool portrait_scene) {
    ScreenLayout l;
    std::tie(l.w, l.h) = rotated_size(pw, ph, rotation);
    if (l.w <= 0 || l.h <= 0) return l;
    const int strip_h = strip ? strip_height(l.w, l.h) : 0;
    if (strip) l.strip = {0, l.h - strip_h, l.w, strip_h};
    const int avail = l.h - strip_h;
    // The landscape scene keeps the panel's own aspect (long side / short side).
    const double aspect = double(std::max(pw, ph)) / std::max(1, std::min(pw, ph));
    int sw = l.w, sh = int(std::lround(l.w / aspect));
    if (sh > avail) sh = avail, sw = std::min(l.w, int(std::lround(avail * aspect)));
    l.scene = {(l.w - sw) / 2, (avail - sh) / 2, sw, sh};
    if (portrait_scene && l.h > l.w) {
        // A portrait layout fills everything above the strip; on the touch screen (with a strip) below the status
        // bar (D-002: the caution and the link lamp the header carried).
        const int bar = strip ? std::min(status_bar_height(l.w, l.h), avail / 4) : 0;
        if (bar > 0) l.status = {0, 0, l.w, bar};
        l.scene = {0, bar, l.w, avail - bar};
        sw = l.w, sh = avail - bar;
    }
    l.picker = {0, 0, l.w, avail};
    const double s = std::clamp(scale, 0.05, 1.0);
    l.scene_px_w = std::max(1, int(std::lround(sw * s)));
    l.scene_px_h = std::max(1, int(std::lround(sh * s)));
    return l;
}

std::vector<FlightScene> parse_scene_list(const std::string& list, std::vector<std::string>* unknown) {
    bool want[FLIGHT_SCENES] = {};
    std::stringstream in(list);
    std::string item;
    while (std::getline(in, item, ',')) {
        std::string name;
        for (char ch : item)
            if (!std::isspace(static_cast<unsigned char>(ch))) name += char(std::tolower(static_cast<unsigned char>(ch)));
        if (name.empty()) continue;
        if (const auto s = parse_flight_scene(name)) want[static_cast<int>(*s)] = true;
        else if (unknown) unknown->push_back(name);
    }
    std::vector<FlightScene> out;
    for (int i = 0; i < FLIGHT_SCENES; ++i)
        if (want[i]) out.push_back(static_cast<FlightScene>(i));
    return out;
}

std::vector<FlightScene> scenes_except(const std::vector<FlightScene>& other) {
    std::vector<FlightScene> out;
    for (int i = 0; i < FLIGHT_SCENES; ++i)
        if (!has_scene(other, static_cast<FlightScene>(i))) out.push_back(static_cast<FlightScene>(i));
    return out;
}

bool has_scene(const std::vector<FlightScene>& list, FlightScene s) {
    return std::find(list.begin(), list.end(), s) != list.end();
}

FlightScene step_in(const std::vector<FlightScene>& list, FlightScene s, int step) {
    if (list.empty()) return s;
    const auto it = std::find(list.begin(), list.end(), s);
    if (it == list.end()) return list.front();
    const int n = int(list.size());
    const int i = int(it - list.begin());
    return list[size_t(((i + step) % n + n) % n)];
}

FlightScene first_scene(const std::vector<FlightScene>& list, FlightScene want) {
    if (list.empty()) return FlightScene::Instruments;
    return has_scene(list, want) ? want : list.front();
}

void ControlStrip::layout(const Box& strip, const Box& picker, const std::vector<FlightScene>& main_scenes) {
    strip_ = strip, picker_ = picker, scenes_ = main_scenes;
    const int m = std::max(4, strip.h / 10), gap = std::max(4, strip.h / 13);
    const int bh = std::max(1, strip.h - 2 * m);
    // Five buttons and five gaps (the wider one between the two groups counts twice) across the strip's width.
    const int room = std::max(5, strip.w - 2 * m - 5 * gap);
    int arrow = bh;
    int tab = std::max(bh, strip.w / 5);
    int name = std::max(bh, room - 2 * arrow - 2 * tab);
    if (2 * arrow + 2 * tab + name > room) arrow = tab = name = room / 5;  // a narrow canvas: equal shares, all on it
    int x = strip.x + m;
    const int y = strip.y + m;
    auto place = [&](Button b, int w) {
        buttons_[static_cast<int>(b)] = {x, y, w, bh};
        x += w + gap;
    };
    place(Button::Prev, arrow);
    place(Button::Name, name);
    place(Button::Next, arrow);
    x += gap;  // a wider gap between the main screen's controls and the touch screen's tabs
    place(Button::Cockpit, tab);
    place(Button::MechJeb, tab);
    rows_.clear();
    const int n = int(scenes_.size());
    if (n > 0 && picker.h > 0) {
        const int row = std::max(1, std::min(picker.h / n, std::max(bh, 120)));
        const int pm = std::max(m, picker.w / 12);
        int top = picker.y + picker.h - n * row;  // the list sits just above the strip, under the finger
        for (int i = 0; i < n; ++i) rows_.push_back({picker.x + pm, top + i * row, picker.w - 2 * pm, row});
    }
}

std::optional<ControlStrip::Action> ControlStrip::hit(int x, int y) const {
    if (picker_open_) {
        for (size_t i = 0; i < rows_.size(); ++i)
            if (rows_[i].contains(x, y)) return Action{Action::Pick, scenes_[i]};
        return Action{Action::ClosePicker};
    }
    if (!strip_.contains(x, y)) return std::nullopt;
    if (button(Button::Prev).contains(x, y)) return Action{Action::Prev};
    if (button(Button::Next).contains(x, y)) return Action{Action::Next};
    if (button(Button::Name).contains(x, y)) return Action{Action::OpenPicker};
    if (button(Button::Cockpit).contains(x, y)) return Action{Action::Touch, FlightScene::Cockpit};
    if (button(Button::MechJeb).contains(x, y)) return Action{Action::Touch, FlightScene::MechJeb};
    return Action{Action::None};
}

std::optional<std::pair<int, int>> parse_size(const std::string& text) {
    const size_t x = text.find_first_of("xX");
    if (x == std::string::npos || x == 0 || x + 1 >= text.size()) return std::nullopt;
    auto number = [](const std::string& s) -> int {
        if (s.empty() || s.size() > 5) return -1;
        for (char ch : s)
            if (!std::isdigit(static_cast<unsigned char>(ch))) return -1;
        return std::stoi(s);
    };
    const int w = number(text.substr(0, x)), h = number(text.substr(x + 1));
    if (w <= 0 || h <= 0) return std::nullopt;
    return std::pair<int, int>{w, h};
}

std::vector<DrmConnector> read_drm_connectors(const std::string& root) {
    std::vector<DrmConnector> out;
#if defined(__linux__)
    DIR* dir = opendir(root.c_str());
    if (!dir) return out;
    while (const dirent* e = readdir(dir)) {
        const std::string entry = e->d_name;
        // card0-HDMI-A-1: a card name, a dash, the connector name
        if (entry.compare(0, 4, "card") != 0) continue;
        const size_t dash = entry.find('-');
        if (dash == std::string::npos) continue;
        DrmConnector c;
        c.card = entry.substr(0, dash), c.name = entry.substr(dash + 1);
        const std::string base = root + "/" + entry + "/";
        std::ifstream status(base + "status");
        std::string word;
        if (!(status >> word)) continue;
        c.connected = word == "connected";
        std::ifstream id(base + "connector_id");
        if (!(id >> c.id)) c.id = -1;
        std::ifstream modes(base + "modes");
        std::string line;
        while (std::getline(modes, line))
            if (const auto m = parse_size(line)) c.modes.push_back(*m);
        out.push_back(c);
    }
    closedir(dir);
    std::sort(out.begin(), out.end(), [](const DrmConnector& a, const DrmConnector& b) {
        return a.card != b.card ? a.card < b.card : a.name < b.name;
    });
#else
    (void)root;
#endif
    return out;
}

std::vector<DrmConnector> connected_in_sdl_order(const std::vector<DrmConnector>& all) {
    // SDL KMSDRM opens the first card that has a connected connector (cardN in index order).
    std::map<int, std::vector<DrmConnector>> cards;
    for (const DrmConnector& c : all) {
        if (!c.connected || c.modes.empty() || c.card.size() <= 4) continue;
        int index = -1;
        try {
            index = std::stoi(c.card.substr(4));
        } catch (...) {
            continue;
        }
        cards[index].push_back(c);
    }
    if (cards.empty()) return {};
    std::vector<DrmConnector> out = cards.begin()->second;
    const bool ids = std::all_of(out.begin(), out.end(), [](const DrmConnector& c) { return c.id >= 0; });
    std::stable_sort(out.begin(), out.end(), [ids](const DrmConnector& a, const DrmConnector& b) {
        return ids ? a.id < b.id : a.name < b.name;
    });
    return out;
}

int pick_display(const std::string& want, const std::vector<DrmConnector>& connected,
                 const std::vector<std::pair<int, int>>& sizes, std::string* why) {
    auto say = [why](const std::string& s) {
        if (why) *why = s;
    };
    const int n = int(sizes.size());
    if (!want.empty() && want.size() <= 2 && std::all_of(want.begin(), want.end(), [](char ch) {
            return std::isdigit(static_cast<unsigned char>(ch));
        })) {
        const int i = std::stoi(want);
        if (i < n) return say("display index"), i;
        return say("display index " + want + " beyond the " + std::to_string(n) + " displays"), -1;
    }
    int at = -1;
    for (size_t i = 0; i < connected.size(); ++i)
        if (connected[i].name == want) at = int(i);
    if (at < 0) return say(want + " not connected"), -1;
    const auto& modes = connected[size_t(at)].modes;
    auto has_mode = [&](const std::pair<int, int>& size) { return std::find(modes.begin(), modes.end(), size) != modes.end(); };
    if (at < n && has_mode(sizes[size_t(at)])) return say("connector order, size matches"), at;
    if (!modes.empty()) {
        int found = -1, count = 0;
        for (int j = 0; j < n; ++j)
            if (sizes[size_t(j)] == modes.front()) found = j, ++count;
        if (count == 1) return say("preferred mode size"), found;
    }
    if (at < n) return say("connector order (size not checked)"), at;
    return say(want + " has no SDL display"), -1;
}

}  // namespace ksphmi
