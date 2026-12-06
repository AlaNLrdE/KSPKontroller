#include "netinfo.hpp"

#include "net.hpp"

#if defined(_WIN32)
#include <iphlpapi.h>
#else
#include <ifaddrs.h>
#include <net/if.h>
#endif

#include <cctype>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace ksphmi {

std::string route_address(const std::string& target) {
#if defined(__EMSCRIPTEN__)
    return "";  // a browser has no local address to show (and no UDP: webnet.cpp would open a WebSocket)
#endif
    auto addr = net::resolve_ipv4(target, 9);
    if (!addr) return "";
    net::Fd s(net::open_socket(SOCK_DGRAM));
    if (!s || net::connect_to(s.get(), *addr) != 0) return "";
    sockaddr_in local{};
    if (!net::local_address(s.get(), local)) return "";
    return net::to_string(local.sin_addr);
}

#if defined(_WIN32)

namespace {
// One network adapter as the waiting and boot screens need it (Windows: GetAdaptersAddresses).
struct Adapter {
    std::string name;
    bool up = false;
    std::vector<std::string> addresses;  // IPv4, loopback excluded
};

std::string utf8(const wchar_t* w) {
    if (!w || !*w) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return "";
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &out[0], n, nullptr, nullptr);
    out.resize(static_cast<size_t>(n - 1));
    return out;
}

std::vector<Adapter> adapters() {
    std::vector<Adapter> found;
    ULONG size = 16 * 1024;
    std::vector<unsigned char> buf;
    ULONG r = ERROR_BUFFER_OVERFLOW;
    for (int tries = 0; tries < 3 && r == ERROR_BUFFER_OVERFLOW; ++tries) {
        buf.resize(size);
        r = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                 nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &size);
    }
    if (r != NO_ERROR) return found;
    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); a; a = a->Next) {
        if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        Adapter one;
        one.name = utf8(a->FriendlyName);
        one.up = a->OperStatus == IfOperStatusUp;
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            if (!u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET) continue;
            std::string s = net::to_string(reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr)->sin_addr);
            if (!s.empty() && s.rfind("127.", 0) != 0) one.addresses.push_back(s);
        }
        found.push_back(std::move(one));
    }
    return found;
}
}  // namespace

std::vector<std::string> all_addresses() {
    std::vector<std::string> found;
    for (const auto& a : adapters())
        if (a.up) found.insert(found.end(), a.addresses.begin(), a.addresses.end());
    return found;
}

NetInterface primary_interface() {
    NetInterface up;
    for (const auto& a : adapters()) {
        if (!a.up) continue;
        if (!a.addresses.empty()) return {a.name, a.addresses.front()};
        if (up.name.empty()) up.name = a.name;
    }
    return up;
}

#else

std::vector<std::string> all_addresses() {
    std::vector<std::string> found;
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return found;
    for (ifaddrs* i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
        std::string a = net::to_string(reinterpret_cast<sockaddr_in*>(i->ifa_addr)->sin_addr);
        if (!a.empty() && a.rfind("127.", 0) != 0) found.push_back(a);
    }
    freeifaddrs(list);
    return found;
}

NetInterface primary_interface() {
    NetInterface found, up;
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return found;
    for (ifaddrs* i = list; i; i = i->ifa_next) {
        if (!i->ifa_name || (i->ifa_flags & IFF_LOOPBACK)) continue;
        if (up.name.empty() && (i->ifa_flags & IFF_UP)) up.name = i->ifa_name;
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
        std::string a = net::to_string(reinterpret_cast<sockaddr_in*>(i->ifa_addr)->sin_addr);
        if (!a.empty() && a.rfind("127.", 0) != 0) {
            found = {i->ifa_name, a};
            break;
        }
    }
    freeifaddrs(list);
    return found.name.empty() ? up : found;
}

#endif

std::string redact_addresses(const std::string& text, const std::vector<std::string>& names) {
    auto lower = [](std::string s) {
        for (auto& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return s;
    };
    std::string out = text;
    for (const auto& name : names) {
        if (name.empty()) continue;
        const std::string key = lower(name);
        for (size_t at = lower(out).find(key); at != std::string::npos; at = lower(out).find(key, at)) {
            out.replace(at, name.size(), hidden_address());
            at += std::string(hidden_address()).size();
        }
    }
    // Dotted quads: four groups of 1-3 digits, not part of a longer number or dotted run.
    std::string result;
    const auto digit = [&](size_t i) { return i < out.size() && std::isdigit(static_cast<unsigned char>(out[i])); };
    size_t i = 0;
    while (i < out.size()) {
        bool boundary = i == 0 || !(digit(i - 1) || out[i - 1] == '.');
        size_t j = i;
        int groups = 0;
        if (boundary) {
            while (groups < 4) {
                size_t k = j;
                while (k < out.size() && k - j < 3 && digit(k)) ++k;
                if (k == j) break;
                ++groups, j = k;
                if (groups < 4) {
                    if (j < out.size() && out[j] == '.' && digit(j + 1)) ++j;
                    else break;
                }
            }
        }
        if (groups == 4 && !digit(j) && !(j < out.size() && out[j] == '.' && digit(j + 1))) {
            result += hidden_address();
            i = j;
        } else {
            result += out[i++];
        }
    }
    return result;
}

namespace {
std::string network_line(const std::string& server, const std::string& hostname) {
    std::string primary = route_address(server);
    auto everything = all_addresses();
    if (primary.empty() || primary.rfind("127.", 0) == 0)
        primary = everything.empty() ? "" : everything.front();
    std::string text = "This display: " + (primary.empty() ? std::string("no network address") : primary) +
                       " (" + hostname + ")";
    bool first = true;
    for (const auto& address : everything) {
        if (address == primary) continue;
        text += (first ? ", also " : ", ") + address;
        first = false;
    }
    return text;
}
}  // namespace

struct NetInfo::State {
    std::mutex mutex;
    std::condition_variable wake;
    bool stopping = false;
    std::string text;
};

NetInfo::NetInfo(std::string server, double every, Query query) : state_(std::make_shared<State>()) {
    const std::string hostname = net::host_name();
    state_->text = "This display: looking up network address (" + hostname + ")";
    if (!query) query = [hostname](const std::string& target) { return network_line(target, hostname); };
    // A system DNS call cannot be cancelled portably. The worker owns only shared state, so destruction
    // signals it without waiting for DNS or leaving references to the display behind.
    auto state = state_;
    std::thread([state, server = std::move(server), every, query = std::move(query)] {
        for (;;) {
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                if (state->stopping) return;
            }
            std::string text;
            try {
                text = query(server);  // never hold the cache lock during DNS or interface enumeration
            } catch (const std::exception&) {
                // Keep the last known identity and retry after the normal refresh interval.
            }
            std::unique_lock<std::mutex> lock(state->mutex);
            if (state->stopping) return;
            if (!text.empty()) state->text = std::move(text);
            if (state->wake.wait_for(lock, std::chrono::duration<double>(every), [&] { return state->stopping; }))
                return;
        }
    }).detach();
}

NetInfo::~NetInfo() {
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->stopping = true;
    state_->wake.notify_all();
}

namespace {
std::mutex hidden_mutex;
std::vector<std::string>& hidden_list() {
    static std::vector<std::string> list;
    return list;
}
}  // namespace

void add_hidden_name(const std::string& name) {
    if (name.empty()) return;
    std::lock_guard<std::mutex> lock(hidden_mutex);
    auto& list = hidden_list();
    for (const auto& n : list)
        if (n == name) return;
    list.push_back(name);
}

std::vector<std::string> hidden_names() {
    std::lock_guard<std::mutex> lock(hidden_mutex);
    return hidden_list();
}

std::string shown_address(const std::string& text, const std::vector<std::string>& names, bool hide) {
    if (!hide) return text;
    std::vector<std::string> all = names;
    for (const auto& n : hidden_names()) all.push_back(n);
    return redact_addresses(text, all);
}

std::string NetInfo::line() const {
    if (addresses_hidden()) return std::string("This display: network address hidden (build option)");
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->text;
}

}  // namespace ksphmi
