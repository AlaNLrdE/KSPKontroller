#include "contractpopup.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include "contractscene.hpp"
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

const ContractEvent* ContractPopups::current(double now) {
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

Rect contract_popup_rect(const Canvas& c, const ContractEvent& e) {
    const double u = c.u, w = std::min(c.w - 6.0 * u, 104.0 * u);
    return Rect::f((c.w - w) / 2, 17.5 * u, w, (e.contract_event() ? 18.0 : 14.5) * u);
}

Rect paint_contract_popup(Canvas& c, CockpitPainter& p, const ContractEvent& e, double age, size_t waiting) {
    const double u = c.u;
    const Rect r = contract_popup_rect(c, e);
    // Opaque: a dark well under light lettering, a light card under a painted panel's dark lettering.
    const Color ink = p.ink(), dim = p.dim_ink();
    const bool light = luma(ink) < 110;
    const Color back = light ? Color{238, 232, 214} : p.well();
    const Color good = light ? Color{20, 112, 50} : theme::GOOD, red = light ? Color{176, 30, 30} : theme::BAD,
                amber = light ? Color{168, 86, 0} : theme::WARN;
    const Color accent = bad(e.kind) ? red : e.kind == Kind::Withdrawn || e.kind == Kind::Finished ? amber : good;
    c.rounded_rect(Rect::f(r.x - .5 * u, r.y - .5 * u, r.w + u, r.h + u), float(.8 * u), Color{0, 0, 0, 150});
    c.rounded_rect(r, float(.6 * u), back);
    p.frame(c, r, "");
    c.fill_rect(float(r.x + .6 * u), float(r.y + .6 * u), float(1.0 * u), float(r.h - 1.2 * u), accent);
    const double x = r.x + 3.0 * u, room = r.right() - 2.0 * u - x;
    double y = r.y + 3.4 * u;
    std::string more = waiting ? "+" + std::to_string(waiting) + " MORE" : "";
    const int more_w = more.empty() ? 0 : p.measure(c, more, 1.6f);
    if (!more.empty()) p.text(c, more, 1.6f, dim, r.right() - 2.0 * u, y, Anchor::MidRight);
    p.text(c, headline(e.kind), e.contract_event() ? 3.4f : 3.0f, accent, x, y, Anchor::MidLeft,
           room - (more_w ? more_w + 2.0 * u : 0));
    if (e.contract_event()) {
        y += 4.6 * u;
        p.text(c, e.contract, 2.8f, ink, x, y, Anchor::MidLeft, room);
        // Rewards on completion, penalties on failure.
        std::string money;
        const bool loss = bad(e.kind);
        auto add = [&](const char* label, double v) {
            if (std::fabs(v) < 1e-9) return;
            money += (money.empty() ? "" : "    ") + std::string(label) + (loss ? " -" : " +") + contract_amount(v);
        };
        add("FUNDS", e.funds);
        add("SCIENCE", e.science);
        add("REPUTATION", e.reputation);
        if (money.empty()) money = loss ? "NO PENALTY" : e.kind == Kind::Completed ? "NO REWARD" : "";
        y += 4.4 * u;
        if (!money.empty()) p.text(c, money, 2.4f, loss ? red : good, x, y, Anchor::MidLeft, room);
    } else {
        y += 4.4 * u;
        p.text(c, e.param, 2.6f, ink, x, y, Anchor::MidLeft, room);
        y += 3.8 * u;
        p.text(c, e.contract, 2.0f, dim, x, y, Anchor::MidLeft, room);
    }
    // Time left: a thin bar along the bottom that empties.
    const double left = std::clamp(1.0 - age / ContractPopups::seconds(e), 0.0, 1.0);
    const Rect bar = Rect::f(x, r.bottom() - 1.6 * u, room, .45 * u);
    c.fill_rect(float(bar.x), float(bar.y), float(bar.w), float(bar.h), Color{dim.r, dim.g, dim.b, 90});
    c.fill_rect(float(bar.x), float(bar.y), float(bar.w * left), float(bar.h), accent);
    return r;
}

}  // namespace ksphmi
