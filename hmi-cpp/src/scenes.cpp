#include "scenes.hpp"

#include <cctype>

#include "model.hpp"
#include "net.hpp"

namespace ksphmi {

const std::vector<View>& views() {
    static const std::vector<View> v = {
        {"space_center", "Space Center", "MISSION OPERATIONS",
         {{{"BUILD", "VAB / Spaceplane Hangar", "Design the next mission vehicle"},
           {"PLAN", "Mission Control", "Review contracts and their requirements"},
           {"PREPARE", "Astronaut Complex", "Recruit and assign your crew"}}}},
        {"vab", "Vehicle Assembly Building", "ROCKET PREPARATION",
         {{{"01", "Payload & crew", "Check capacity, crew and mission equipment"},
           {"02", "Propulsion & staging", "Review delta-v, thrust and decouplers"},
           {"03", "Launch readiness", "Check parachutes, power and communications"}}}},
        {"sph", "Spaceplane Hangar", "AIRCRAFT PREPARATION",
         {{{"01", "Balance", "Compare centre of mass and centre of lift"},
           {"02", "Flight controls", "Check control surfaces and action groups"},
           {"03", "Runway readiness", "Review landing gear, brakes and fuel"}}}},
        {"mission_control", "Mission Control", "CONTRACT PLANNING",
         {{{"OBJECTIVE", "Mission requirements", "Review every parameter before accepting"},
           {"SCHEDULE", "Deadline & destination", "Allow time for transfer and completion"},
           {"BUDGET", "Rewards & penalties", "Compare advance, payout and launch cost"}}}},
        {"astronaut_complex", "Astronaut Complex", "CREW OPERATIONS",
         {{{"PILOT", "Flight control", "Review pilot availability and experience"},
           {"ENGINEER", "Vehicle support", "Plan repairs and surface operations"},
           {"SCIENTIST", "Science operations", "Choose crew for experiments and laboratories"}}}},
        {"research", "Research & Development", "TECHNOLOGY PLANNING",
         {{{"SCIENCE", "Research budget", "Review available science before unlocking nodes"},
           {"TECHNOLOGY", "Mission capabilities", "Prioritize parts needed for the next mission"},
           {"EXPERIMENTS", "Science archives", "Review results and unexplored destinations"}}}},
        {"administration", "Administration", "PROGRAM STRATEGY",
         {{{"STRATEGY", "Active policies", "Review commitments and resource conversion"},
           {"RESOURCES", "Program priorities", "Balance funds, science and reputation"},
           {"PLANNING", "Long-term goals", "Choose policies that support upcoming missions"}}}},
        {"tracking_station", "Tracking Station", "FLEET OPERATIONS",
         {{{"TRACK", "Active missions", "Select a vessel and inspect its trajectory"},
           {"PLAN", "Transfers & encounters", "Review destinations and sphere changes"},
           {"CONTROL", "Resume a mission", "Switch to a vessel for live flight telemetry"}}}},
    };
    return v;
}

const View* find_view(const std::string& scene) {
    for (const auto& v : views())
        if (scene == v.key) return &v;
    return nullptr;
}

Context parse_context_reply(const std::string& reply) {
    Context out;
    for (unsigned char c : reply)
        if (c >= 0x80) return out;  // Python decode('ascii') fails
    std::vector<std::string> fields;
    for (size_t at = 0; at <= reply.size();) {
        size_t space = reply.find(' ', at);
        if (space == std::string::npos) space = reply.size();
        fields.push_back(reply.substr(at, space - at));
        at = space + 1;
    }
    if (fields.size() < 2 || fields[0] != "KSPHMI/1") return out;
    if (find_view(fields[1])) out.scene = fields[1];
    for (size_t i = 2; i < fields.size(); ++i)
        if (fields[i].compare(0, 5, "skin=") == 0) {
            std::string name = fields[i].substr(5);
            bool plain = !name.empty() && name.size() <= 32;
            for (char c : name) plain = plain && (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-');
            if (plain) out.skin = name;
        }
    return out;
}

std::string parse_context(const std::string& reply) { return parse_context_reply(reply).scene; }

Context read_context_reply(const std::string& address, int port) {
    auto addr = net::resolve_ipv4(address, port);
    if (!addr) return {};
    net::Fd sock(net::open_socket(SOCK_DGRAM));
    if (!sock) return {};
    net::set_timeout(sock.get(), 0.15);
    if (net::connect_to(sock.get(), *addr) != 0) return {};
    static const char request[] = "KSPHMI/1";
    if (net::send_some(sock.get(), request, sizeof request - 1) < 0) return {};
    char buf[256];
    long n = net::recv_some(sock.get(), buf, sizeof buf);
    if (n <= 0) return {};
    Context out = parse_context_reply(std::string(buf, static_cast<size_t>(n)));
    out.answered = true;
    return out;
}

std::string read_context(const std::string& address, int port) { return read_context_reply(address, port).scene; }

std::string go_request(uint32_t nonce, const std::string& target, bool confirm) {
    return "KSPHMI/1 GO " + std::to_string(nonce) + " " + target + (confirm ? " confirm" : "");
}

std::optional<GoReply> parse_go_reply(const std::string& reply, uint32_t nonce) {
    const std::string head = "KSPHMI/1 GO " + std::to_string(nonce) + " ";
    if (reply.size() > 200 || reply.compare(0, head.size(), head) != 0) return std::nullopt;
    const std::string rest = reply.substr(head.size());
    const size_t space = rest.find(' ');
    GoReply r;
    r.status = rest.substr(0, space);
    if (space != std::string::npos) r.reason = rest.substr(space + 1);
    auto word = [](const std::string& s, bool allow_empty) {
        if (s.empty()) return allow_empty;
        for (char c : s)
            if (!((c >= 'a' && c <= 'z') || c == '_')) return false;
        return true;
    };
    if (!word(r.status, false) || !word(r.reason, space == std::string::npos)) return std::nullopt;
    return r;
}

std::optional<GoReply> send_go(const std::string& address, int port, uint32_t nonce, const std::string& target,
                               bool confirm, double timeout) {
    auto addr = net::resolve_ipv4(address, port);
    if (!addr) return std::nullopt;
    net::Fd sock(net::open_socket(SOCK_DGRAM));
    if (!sock) return std::nullopt;
    if (net::connect_to(sock.get(), *addr) != 0) return std::nullopt;
    const std::string request = go_request(nonce, target, confirm);
    if (net::send_some(sock.get(), request.data(), request.size()) < 0) return std::nullopt;
    const double deadline = monotonic() + timeout;
    for (;;) {
        const double left = deadline - monotonic();
        if (left <= 0) return std::nullopt;
        net::set_timeout(sock.get(), left);
        char buf[256];
        const long n = net::recv_some(sock.get(), buf, sizeof buf);
        if (n <= 0) return std::nullopt;
        if (auto r = parse_go_reply(std::string(buf, static_cast<size_t>(n)), nonce)) return r;
    }
}

}  // namespace ksphmi
