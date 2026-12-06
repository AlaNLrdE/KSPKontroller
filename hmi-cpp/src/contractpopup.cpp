#include "contractpopup.hpp"

#include "cockpit.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include "contractscene.hpp"
#include "display.hpp"
#include "theme.hpp"

namespace ksphmi {
namespace {

using Kind = ContractEvent::Kind;

const char* headline(Kind k) {
    switch (k) {
        case Kind::Completed: return "CONTRACT COMPLETED";
        case Kind::Failed: return "CONTRACT FAILED";
        case Kind::Cancelled: return "CONTRACT CANCELLED";
        case Kind::Expired: return "CONTRACT EXPIRED";
        case Kind::Withdrawn: return "CONTRACT WITHDRAWN";
        case Kind::Finished: return "CONTRACT FINISHED";
        case Kind::ParamComplete: return "REQUIREMENT MET";
        case Kind::ParamFailed: return "REQUIREMENT FAILED";
    }
    return "CONTRACT";
}

bool bad(Kind k) { return k == Kind::Failed || k == Kind::Cancelled || k == Kind::Expired || k == Kind::ParamFailed; }

double luma(Color c) { return c.r * .3 + c.g * .59 + c.b * .11; }

}  // namespace

const char* contract_popup_headline(ContractEvent::Kind k) { return headline(k); }
bool contract_popup_bad(ContractEvent::Kind k) { return bad(k); }

void ContractPopups::feed(const std::vector<ContractEvent>* events, double now) {
    if (!events) return;
    for (const ContractEvent& e : *events) {
        if (e.seq <= last_seq_) continue;
        last_seq_ = e.seq;
        if (queue_.empty()) since_ = now;
        queue_.push_back(e);
    }
    while (queue_.size() > MAX_QUEUE) {  // a burst: drop the oldest waiting notice, a parameter one first
        auto drop = std::find_if(queue_.begin() + 1, queue_.end(), [](const ContractEvent& e) { return !e.contract_event(); });
        queue_.erase(drop != queue_.end() ? drop : queue_.begin() + 1);
    }
}

const ContractEvent* ContractPopups::current(double now, bool hold) {
    if (hold) {
        held_ = true;
        return nullptr;
    }
    if (held_) {  // the burn is over: the popup that waited starts now, with its full time
        held_ = false;
        since_ = now;
    }
    while (!queue_.empty() && now - since_ >= seconds(queue_.front())) {
        queue_.pop_front();
        since_ = now;
    }
    return queue_.empty() ? nullptr : &queue_.front();
}

void ContractPopups::dismiss(double now) {
    if (queue_.empty()) return;
    queue_.pop_front();
    since_ = now;
}

bool contract_popups_held(const Snapshot& s) {
    if (!s.nav || s.nav->eva) return false;
    const Navigation& n = *s.nav;
    if (std::isfinite(n.throttle) && n.throttle > 0) return true;
    return n.node_time && std::isfinite(*n.node_time) && *n.node_time >= 0 && *n.node_time < CONTRACT_POPUP_NODE_SECONDS;
}

Rect contract_popup_rect(const Canvas& c, bool flight_deck) {
    const Rect v = flight_layout(c, flight_deck).vessel;
    if (!main_portrait(c)) return v;
    // The main screen's portrait VESSEL is wide and short: the popup keeps the landscape panel's height (34u), over
    // VESSEL and the foot of ORBIT above it.
    const int h = std::max(v.h, int(34 * c.u));
    return Rect(v.x, v.bottom() - h, v.w, h);
}

std::vector<std::string> contract_popup_lines(Canvas& c, CockpitPainter& p, const std::string& text, float units,
                                              double room, size_t max_lines) {
    std::vector<std::string> words, lines;
    for (size_t i = 0; i < text.size();) {
        const size_t sp = text.find(' ', i);
        const std::string w = text.substr(i, sp == std::string::npos ? std::string::npos : sp - i);
        if (!w.empty()) words.push_back(w);
        if (sp == std::string::npos) break;
        i = sp + 1;
    }
    std::string line;
    for (size_t i = 0; i < words.size(); ++i) {
        const std::string wider = line.empty() ? words[i] : line + " " + words[i];
        if (line.empty() || p.measure(c, wider, units) <= room) {
            line = wider;
            continue;
        }
        lines.push_back(line);
        line = words[i];
        if (lines.size() + 1 == max_lines) {  // the last line: the words that fit, then "..." when some are left
            size_t j = i + 1;
            for (; j < words.size() && p.measure(c, line + " " + words[j], units) <= room; ++j) line += " " + words[j];
            if (j < words.size()) {
                while (line.find(' ') != std::string::npos && p.measure(c, line + "...", units) > room)
                    line.erase(line.rfind(' '));
                line += "...";
            }
            break;
        }
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}

Rect paint_contract_popup(Canvas& c, CockpitPainter& p, const ContractEvent& e, double age, size_t waiting,
                          bool flight_deck) {
    const double u = c.u;
    const Rect r = contract_popup_rect(c, flight_deck);
    // Opaque: a dark well under light lettering, a light card under a painted panel's dark lettering.
    const Color ink = p.ink(), dim = p.dim_ink();
    const bool light = luma(ink) < 110;
    const Color back = light ? Color{238, 232, 214} : p.well();
    const Color good = light ? theme::PLATE_GOOD : theme::GOOD, red = light ? theme::PLATE_WARNING : theme::BAD,
                amber = light ? theme::PLATE_CAUTION : theme::WARN;
    const Color accent = bad(e.kind) ? red : e.kind == Kind::Withdrawn || e.kind == Kind::Finished ? amber : good;
    c.rounded_rect(Rect::f(r.x - .5 * u, r.y - .5 * u, r.w + u, r.h + u), float(.8 * u), Color{0, 0, 0, 150});
    c.rounded_rect(r, float(.6 * u), back);
    c.layout_box({Canvas::LayoutBox::Cover, r.inflate(u, u), {}, {}, ""});
    p.frame(c, r, "");
    c.fill_rect(float(r.x + .6 * u), float(r.y + .6 * u), float(1.0 * u), float(r.h - 1.2 * u), accent);
    // A panel about 30u wide: the headline on two lines ("CONTRACT" / "COMPLETED"), the texts wrapped, one reward
    // per line at the bottom, above the time bar.
    const double x = r.x + 2.8 * u, room = r.right() - 1.6 * u - x;
    double y = r.y + 3.2 * u;
    const std::string head = headline(e.kind);
    const size_t sp = head.find(' ');
    const float head_units = e.contract_event() ? 3.4f : 3.0f;
    std::string more = waiting ? "+" + std::to_string(waiting) + " MORE" : "";
    const int more_w = more.empty() ? 0 : p.measure(c, more, 2.2f);
    if (!more.empty()) p.text(c, more, 2.2f, dim, r.right() - 1.6 * u, y, Anchor::MidRight, room * .45);
    p.text(c, head.substr(0, sp), head_units, accent, x, y, Anchor::MidLeft, room - (more_w ? more_w + 1.5 * u : 0));
    y += 4.2 * u;
    if (sp != std::string::npos) p.text(c, head.substr(sp + 1), head_units, accent, x, y, Anchor::MidLeft, room);
    y += 4.6 * u;
    const double bar_y = r.bottom() - 1.8 * u;
    if (e.contract_event()) {
        // Rewards on completion, penalties on failure: one per line, from the bottom up.
        std::vector<std::string> money;
        const bool loss = bad(e.kind);
        auto add = [&](const char* label, double v) {
            if (std::fabs(v) < 1e-9) return;
            money.push_back(std::string(label) + (loss ? " -" : " +") + contract_amount(v));
        };
        add("FUNDS", e.funds);
        add("SCIENCE", e.science);
        add("REPUTATION", e.reputation);
        if (money.empty() && (loss || e.kind == Kind::Completed)) money.push_back(loss ? "NO PENALTY" : "NO REWARD");
        const double money_row = 3.4 * u, first_money = bar_y - 2.4 * u - (double(money.size()) - 1) * money_row;
        const double row = 3.5 * u;
        const size_t fit = size_t(std::max(1.0, std::floor((first_money - 3.4 * u - y) / row) + 1));
        for (const std::string& line : contract_popup_lines(c, p, e.contract, 2.8f, room, fit)) {
            p.text(c, line, 2.8f, ink, x, y, Anchor::MidLeft, room);
            y += row;
        }
        for (size_t i = 0; i < money.size(); ++i)
            p.text(c, money[i], 2.6f, loss ? red : good, x, first_money + double(i) * money_row, Anchor::MidLeft, room);
    } else {
        const double row = 3.3 * u;
        auto param = contract_popup_lines(c, p, e.param, 2.6f, room, 3);
        for (const std::string& line : param) {
            p.text(c, line, 2.6f, ink, x, y, Anchor::MidLeft, room);
            y += row;
        }
        y += .8 * u;
        const size_t fit = size_t(std::max(1.0, std::floor((bar_y - 2.6 * u - y) / (3.3 * u)) + 1));
        for (const std::string& line : contract_popup_lines(c, p, e.contract, 2.2f, room, fit)) {
            p.text(c, line, 2.2f, dim, x, y, Anchor::MidLeft, room);
            y += 3.3 * u;
        }
    }
    // Time left: a thin bar along the bottom that empties.
    const double left = std::clamp(1.0 - age / ContractPopups::seconds(e), 0.0, 1.0);
    const Rect bar = Rect::f(x, bar_y, room, .45 * u);
    c.fill_rect(float(bar.x), float(bar.y), float(bar.w), float(bar.h), Color{dim.r, dim.g, dim.b, 90});
    c.fill_rect(float(bar.x), float(bar.y), float(bar.w * left), float(bar.h), accent);
    return r;
}

}  // namespace ksphmi
