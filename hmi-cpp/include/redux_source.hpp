// KSP 2 Redux as a flight data source: the KSP2 Redux workbench's KSPKontroller plugin answers UDP requests on port
// 50003 (docs/hmi.rst "KSP 2 Redux source"). One request, one nonce-matched reply; no kRPC involved. With
// source = "auto" the kRPC source runs too and is published whenever Redux has not answered for a second, so one
// HMI serves KSP 1 and KSP 2.
//
// Requests and replies (ASCII; labels hex-encoded in snapshots):
//   KSP2HMI1|KSP2HMI2 <nonce>        -> scalar snapshot (v2 adds navigation and native resources)
//   KSP2SHIP <nonce>                 -> "\n" + VAB ship report v1, or "-"
//   KSP2VSHP|KSP2VSTA <nonce>        -> "\n" + VESSEL shape / state v1, or "-"
//   KSP2KEY <nonce> <name> <value>   -> "queued" | "disabled" | "invalid" | "busy"  (remote keyboard, one-shot)
//   KSP2HOLD <nonce> p y r x y z t   -> "queued" | "disabled" | "invalid"          (held keys, repeated per tick)
//   KSP2ORB1 <nonce>                 -> " " + orbit report v1, or " -"           (ORBIT state vectors, about 1 Hz)
#pragma once

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "net.hpp"
#include "shipreport.hpp"
#include "telemetry.hpp"
#include "vesselview.hpp"

namespace ksphmi {

/// Decode one nonce-matched snapshot reply. Unsupported optional panels stay empty. Throws on anything invalid.
Snapshot decode_redux(const std::string& packet, const std::string& nonce, double received);
Quat redux_rotation(Vec3 forward, Vec3 up);
/// Redux GameState name -> the HMI's facility view key; unknown states are returned unchanged.
std::string redux_scene(const std::string& state, bool flight);

/// "<prefix> <nonce>\n<text>": the text, or nullopt for "-" (the game answers without one). Throws on a foreign
/// nonce, another prefix or an oversized reply.
std::optional<std::string> decode_redux_text(const std::string& packet, const std::string& prefix, const std::string& nonce);
/// "KSP2SHIP <nonce>\n" + ship report v1 text, or "-" when the game has no editor report (null result).
std::shared_ptr<const ShipReport> decode_redux_ship(const std::string& packet, const std::string& nonce);
/// "<prefix> <nonce> <status>": the status word. Throws on a foreign nonce or malformed reply.
std::string decode_redux_ack(const std::string& packet, const std::string& prefix, const std::string& nonce);

/// The remote keyboard on the wire: a command's request ("KSP2KEY 7 group 10"), the held keys ("KSP2HOLD 8 -1 0 0 0
/// 0 0 1": pitch yaw roll x y z, then the throttle ramp direction -1/0/1).
std::string redux_key_request(const Command& c, const std::string& nonce);
std::string redux_hold_request(const Held& h, const std::string& nonce);

/// KSP2ORB1 v1 orbit report (docs/hmi.rst "KSP 2 Redux source"): state vectors in Redux's Zup body-inertial
/// frame, sent unconverted; ORBIT projects them on view axes from r x v, so a reflected frame draws the same picture.
struct ReduxOrbit {
    double ut = 0;  ///< game UT the states were sampled at
    std::string body;
    double mu = 0;
    Vec3 position, velocity;  ///< the vessel relative to the current body
    std::optional<ManeuverOrbit> maneuver;
    std::optional<TargetOrbit> target;
    std::optional<ClosestApproach> approach;
    std::vector<Encounter> encounters;  ///< at most 4
};
/// Parse the report body (the text after "KSP2ORB1 <nonce> "): nullopt for "-" (no orbit data). Throws on anything
/// malformed: token counts, hex, flags, mask or encounter count out of range, non-finite numbers, over 4096 bytes.
std::optional<ReduxOrbit> parse_redux_orbit(const std::string& body);
/// A whole "KSP2ORB1 <nonce> <body>" reply. Throws on a foreign nonce or a malformed reply.
std::optional<ReduxOrbit> decode_redux_orbit(const std::string& packet, const std::string& nonce);
/// Fill the snapshot's ORBIT fields (orbit_state, maneuver_orbit, target_orbit, approach, encounters) from a report.
void apply_redux_orbit(Snapshot& s, const ReduxOrbit& report, const Axes& axes);

/// The ReduxSource's orbit report state, without sockets: the request cadence, the last good report and when it
/// arrived, and the fixed view axes per vessel/body.
class ReduxOrbitTracker {
public:
    static constexpr double PERIOD = 1.0;  ///< seconds between requests (the game samples at 2 Hz)
    static constexpr double STALE = 3.0;   ///< a report older than this is dropped
    bool due(double now) const { return now >= next_; }
    void sent(double now) { next_ = now + PERIOD; }
    /// A nonce-matched reply for the vessel the last snapshot named; nullopt ("-") drops the report at once.
    void received(std::optional<ReduxOrbit> report, const std::string& vessel, double now);
    /// Fill the snapshot from the last report when it is fresh and for the snapshot's vessel and body; otherwise
    /// drop it and leave the orbit fields empty.
    void apply(Snapshot& s, double now);
    void reset();
    bool holding() const { return report_.has_value(); }

private:
    std::optional<ReduxOrbit> report_;
    std::string vessel_;  ///< the snapshot's vessel when the report arrived
    double at_ = 0, next_ = 0;
    std::optional<Axes> axes_;
    std::string axes_vessel_, axes_body_;
};

struct ReduxReply {
    Snapshot snapshot;
    bool version2 = false;
};
/// One request/reply on a connected UDP socket. Late replies to earlier nonces are discarded, before sending and
/// while waiting, so one delay cannot desynchronize later polls.
std::optional<ReduxReply> redux_exchange(net::socket_t fd, const std::string& request, const std::string& nonce, double timeout);
/// nullopt: no valid reply. A reply holding null: the game answered without an editor report.
std::optional<std::shared_ptr<const ShipReport>> redux_ship_exchange(net::socket_t fd, const std::string& nonce, double timeout);
/// A text reply (KSP2VSHP / KSP2VSTA): nullopt = no valid reply; an empty optional inside = "-".
std::optional<std::optional<std::string>> redux_text_exchange(net::socket_t fd, const std::string& prefix, const std::string& nonce,
                                                              double timeout);
/// A KSP2ORB1 reply: nullopt = no valid reply (an older plugin or stale game data); an empty optional inside = "-".
std::optional<std::optional<ReduxOrbit>> redux_orbit_exchange(net::socket_t fd, const std::string& nonce, double timeout);
/// A keyboard request's status word, nullopt without a valid reply.
std::optional<std::string> redux_ack_exchange(net::socket_t fd, const std::string& request, const std::string& prefix,
                                              const std::string& nonce, double timeout);

class ReduxSource final : public Source {
public:
    /// `fallback`: also run the kRPC source and publish it whenever Redux has not answered for a second.
    ReduxSource(KrpcSource::Options options, bool fallback);
    ~ReduxSource() override { stop(); }
    void command(const Command& c) override;
    void hold(const Held& h) override;
    void set_cockpit(bool shown) override;
    void set_mechjeb(bool shown) override;
    void set_contracts(bool shown) override;
    void set_map(bool shown) override;
    void set_docking(bool shown) override;
    void set_scansat(const ScansatWants& wants) override;
    /// The kRPC fallback's address (KSP 1): the CAMERAS channel's host; "" without the fallback.
    std::string game_address() override;

protected:
    void run() override;

private:
    void send_inputs(net::socket_t fd, uint64_t& sequence);
    KrpcSource::Options options_;
    bool fallback_;
    std::mutex input_mutex_;
    bool linked_ = false;                 ///< Redux answering (input_mutex_)
    KrpcSource* krpc_ = nullptr;          ///< the fallback while it runs (input_mutex_)
    bool cockpit_ = false;                ///< the cockpit panel is shown; passed to a fallback (input_mutex_)
    bool mechjeb_ = false;                ///< the MechJeb scene is shown; passed to a fallback (input_mutex_)
    bool map_ = false;                    ///< the MAP VIEW scene is shown; passed to a fallback (input_mutex_)
    bool contracts_ = false;              ///< the CONTRACTS scene is shown; passed to a fallback (input_mutex_)
    bool docking_ = false;                ///< the DOCKING scene is shown; passed to a fallback (input_mutex_)
    ScansatWants scansat_;                ///< what the SCANSAT scene wants; passed to a fallback (input_mutex_)
    std::vector<Command> commands_;       ///< keyboard commands for the Redux thread (input_mutex_)
    Held held_;                           ///< held keys as the display thread last saw them (input_mutex_)
    Held sent_;                           ///< held keys last sent (Redux thread)
    std::string held_problem_;            ///< last held-key problem logged (Redux thread)
};

}  // namespace ksphmi
