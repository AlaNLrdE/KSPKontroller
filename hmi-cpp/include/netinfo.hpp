// This display's network identity for the waiting screen (port of netinfo.py).
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ksphmi {

/// True in builds configured with -DKSPHMI_HIDE_ADDRESSES=ON: no screen shows an IP address or a host name
/// (screenshots, streams and photos of the display stay shareable). Logs keep them.
constexpr bool addresses_hidden() {
#if defined(KSPHMI_HIDE_ADDRESSES)
    return true;
#else
    return false;
#endif
}

/// What screens show in place of an address or a host name when addresses_hidden().
inline const char* hidden_address() { return "(address hidden)"; }

/// `text` with every dotted IPv4 address and every non-empty `names` entry (case-insensitive) replaced by
/// hidden_address(); ports and the rest of the text stay.
std::string redact_addresses(const std::string& text, const std::vector<std::string>& names = {});

/// Host names that every shown_address() call hides besides its own `names`: the configured kRPC address, which
/// Display registers, so screens drawn without the config (the touch panel of every skin) hide it too.
void add_hidden_name(const std::string& name);
std::vector<std::string> hidden_names();

/// redact_addresses() (with `names` and hidden_names()) when `hide`, else `text` unchanged.
std::string shown_address(const std::string& text, const std::vector<std::string>& names, bool hide);

/// redact_addresses() in builds with hidden addresses, else `text` unchanged. Use it for every address or
/// host name a screen draws, on every display (main and touch).
inline std::string shown_address(const std::string& text, const std::vector<std::string>& names = {}) {
    return shown_address(text, names, addresses_hidden());
}

/// Local IPv4 address used to reach `target` (a UDP connect sends nothing). Empty when unknown.
std::string route_address(const std::string& target);

/// Every IPv4 address of this machine's interfaces, loopback excluded.
std::vector<std::string> all_addresses();

/// An interface for the boot screen: the first one with an IPv4 address (loopback excluded), else the first
/// interface that is up without one (address empty), else both empty.
struct NetInterface {
    std::string name, address;
};
NetInterface primary_interface();

/// Network identity refreshed on a worker; drawing only reads the cached line.
class NetInfo {
public:
    /// Optional lookup callback runs on the worker and may outlive this instance.
    using Query = std::function<std::string(const std::string&)>;
    explicit NetInfo(std::string server, double every = 15.0, Query query = {});
    ~NetInfo();
    NetInfo(const NetInfo&) = delete;
    NetInfo& operator=(const NetInfo&) = delete;
    /// "This display: 192.168.1.20 (hostname), also 10.0.0.3"; provisional while the first query runs.
    std::string line() const;

private:
    struct State;
    std::shared_ptr<State> state_;
};

}  // namespace ksphmi
