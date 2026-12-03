#include "contracts.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>

#include "mechjeb.hpp"  // percent_decode

namespace ksphmi {
namespace {

std::optional<double> finite(const std::string& text) {
    if (text.empty()) return std::nullopt;
    char* end = nullptr;
    const double v = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size() || !std::isfinite(v)) return std::nullopt;
    return v;
}

/// "k=v" words after the first (the record type); later duplicates win.
std::vector<std::pair<std::string, std::string>> words(const std::string& line) {
    std::vector<std::pair<std::string, std::string>> out;
    std::istringstream in(line);
    std::string w;
    while (in >> w) {
        const auto eq = w.find('=');
        if (eq != std::string::npos) out.emplace_back(w.substr(0, eq), w.substr(eq + 1));
    }
    return out;
}

}  // namespace

int Contract::done() const {
    int n = 0;
    for (const auto& p : params) n += p.depth == 0 && !p.optional && p.state == ContractParam::State::Complete;
    return n;
}

int Contract::required() const {
    int n = 0;
    for (const auto& p : params) n += p.depth == 0 && !p.optional;
    return n;
}

bool Contract::failing() const {
    for (const auto& p : params)
        if (p.state == ContractParam::State::Failed) return true;
    return false;
}

std::optional<ContractsReport> parse_contracts(const std::string& text, std::string* error) {
    auto fail = [&](const std::string& why) -> std::optional<ContractsReport> {
        if (error) *error = why;
        return std::nullopt;
    };
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line)) return fail("empty report");
    if (!line.empty() && line.back() == '\r') line.pop_back();
    ContractsReport r;
    bool v1 = false;
    for (const auto& [k, v] : words(line)) {
        if (k == "v") v1 = v == "1";
        else if (k == "mode") r.mode = percent_decode(v);
    }
    if (!v1) return fail("not a v=1 contracts report: " + line.substr(0, 40));
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        const std::string type = line.substr(0, line.find(' '));
        if (type == "contract" || type == "param") {
            if (type == "param" && r.contracts.empty()) return fail("param before any contract");
            Contract c;
            ContractParam p;
            for (const auto& [k, v] : words(line)) {
                bool ok = true;
                std::optional<double> n;
                auto num = [&](double& into) {
                    n = finite(v);
                    if (n) into = *n;
                    else ok = false;
                };
                if (k == "title") (type == "param" ? p.title : c.title) = percent_decode(v, &ok);
                else if (type == "param") {
                    if (k == "depth") {
                        double d = 0;
                        num(d);
                        ok = ok && d >= 0 && d < 32 && d == std::floor(d);
                        if (ok) p.depth = int(d);
                    } else if (k == "state") {
                        if (v == "complete") p.state = ContractParam::State::Complete;
                        else if (v == "failed") p.state = ContractParam::State::Failed;
                        else p.state = ContractParam::State::Incomplete;
                    } else if (k == "optional") p.optional = v == "1";
                } else if (k == "agent") c.agent = percent_decode(v, &ok);
                else if (k == "prestige") {
                    double d = 0;
                    num(d);
                    if (ok) c.prestige = int(std::clamp(d, 0.0, 2.0));
                } else if (k == "accepted") num(c.accepted);
                else if (k == "deadline") {
                    double d = 0;
                    num(d);
                    if (ok) c.deadline = d;
                } else if (k == "advance") num(c.advance);
                else if (k == "completion") num(c.completion);
                else if (k == "failure") num(c.failure);
                else if (k == "science") num(c.science);
                else if (k == "reputation") num(c.reputation);
                else if (k == "reputation_failure") num(c.reputation_failure);
                if (!ok) return fail("bad " + k + " in: " + line.substr(0, 60));
            }
            if (type == "param") r.contracts.back().params.push_back(std::move(p));
            else r.contracts.push_back(std::move(c));
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string::npos || line.find(' ') != std::string::npos) continue;  // a later record type
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        std::optional<double>* slot = k == "funds" ? &r.funds : k == "reputation" ? &r.reputation
                                      : k == "science" ? &r.science : nullptr;
        if (k == "ut") {
            const auto n = finite(v);
            if (!n) return fail("bad ut");
            r.ut = *n;
        } else if (slot) {
            *slot = finite(v);  // "nan": unknown
        }
    }
    return r;
}

std::vector<const Contract*> contracts_by_deadline(const ContractsReport& r) {
    std::vector<const Contract*> out;
    for (const auto& c : r.contracts) out.push_back(&c);
    std::stable_sort(out.begin(), out.end(), [](const Contract* a, const Contract* b) {
        if (a->deadline && b->deadline) return *a->deadline < *b->deadline;
        return a->deadline.has_value() && !b->deadline.has_value();
    });
    return out;
}

const std::string& demo_contracts_text() {
    static const std::string text =
        "v=1 mode=career count=4\n"
        "ut=5012345.67\n"
        "funds=152340.5\n"
        "reputation=245.3\n"
        "science=512.4\n"
        "contract title=Rescue%20Jebdorf%20Kerman%20from%20orbit%20of%20Kerbin. agent=Kerlington%20Model%20Rockets%20and%20Paper%20Products%20Inc prestige=0 accepted=4950000 deadline=5480000 advance=0 completion=42300 failure=0 science=0 reputation=7.5 reputation_failure=0\n"
        "param depth=0 state=complete optional=0 title=Rendezvous%20with%20Jebdorf%20Kerman\n"
        "param depth=0 state=incomplete optional=0 title=Recover%20Jebdorf%20Kerman%20on%20Kerbin\n"
        "contract title=Position%20satellite%20in%20a%20specific%20orbit%20of%20the%20Mun. agent=Zaltonic%20Electronics prestige=1 accepted=4700000 deadline=6200000 advance=18250.5 completion=73002 failure=36501 science=0 reputation=18 reputation_failure=36\n"
        "param depth=0 state=incomplete optional=0 title=Reach%20the%20designated%20orbit%20with%20a%20new%20vessel\n"
        "param depth=1 state=complete optional=0 title=Inclination%3A%2023.5%C2%B0\n"
        "param depth=1 state=incomplete optional=0 title=Apoapsis%3A%20320%2C000%20m\n"
        "param depth=1 state=incomplete optional=0 title=Periapsis%3A%20280%2C000%20m\n"
        "param depth=0 state=complete optional=0 title=Have%20an%20antenna\n"
        "param depth=0 state=complete optional=0 title=Generate%20power\n"
        "contract title=Test%20RT-10%20%22Hammer%22%20Solid%20Fuel%20Booster%20in%20flight%20over%20Kerbin. agent=Rockomax%20Conglomerate prestige=0 accepted=4990000 deadline=5200000 advance=3300 completion=13200 failure=6600 science=0 reputation=4 reputation_failure=8\n"
        "param depth=0 state=incomplete optional=0 title=Test%20RT-10%20%22Hammer%22%20Solid%20Fuel%20Booster\n"
        "param depth=1 state=complete optional=0 title=Altitude%3A%2018%2C000%20m%20-%2022%2C000%20m\n"
        "param depth=1 state=failed optional=0 title=Speed%3A%20450%20m%2Fs%20-%20950%20m%2Fs\n"
        "param depth=1 state=complete optional=0 title=Situation%3A%20Flying\n"
        "contract title=Explore%20Duna. agent=Kerbin%20World-Firsts%20Record-Keeping%20Society prestige=2 accepted=4100000 advance=0 completion=180000 failure=0 science=30 reputation=45 reputation_failure=0\n"
        "param depth=0 state=complete optional=0 title=Fly%20by%20Duna\n"
        "param depth=0 state=complete optional=0 title=Orbit%20Duna\n"
        "param depth=0 state=incomplete optional=0 title=Land%20on%20Duna\n"
        "param depth=0 state=incomplete optional=1 title=Return%20a%20crew%20member%20from%20the%20surface%20of%20Duna\n";
    return text;
}

std::shared_ptr<const ContractsReport> demo_contracts_report(double ut) {
    auto r = parse_contracts(demo_contracts_text());
    if (!r) return nullptr;
    const double shift = std::isfinite(ut) ? ut - r->ut : 0;
    r->ut += shift;
    for (auto& c : r->contracts) {
        c.accepted += shift;
        if (c.deadline) *c.deadline += shift;
    }
    return std::make_shared<const ContractsReport>(std::move(*r));
}

}  // namespace ksphmi
