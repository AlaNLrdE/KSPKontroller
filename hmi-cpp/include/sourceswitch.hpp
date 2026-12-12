// The Pi screen's telemetry target, switched live between the game and the simulator (docs/hmi.rst "Pi screen
// source: GAME / SIMULATOR"; user, 2026-12-04).
//
// kspsim's control page (http://<pi>:8090/, kspsim-web.service) writes the choice into a small file in the Pi's private
// state, ~/dev/run/ksphmi/source.toml:
//
//     source = "sim"   # game | sim
//
// SwitchSource reads it twice a second. GAME is the usual source (the game PC's kRPC 50000/50001, context UDP 50002,
// discovery, KSP 2 Redux with source = "auto"); SIMULATOR is a KrpcSource at 127.0.0.1, kRPC 50010/50011, context
// 50012, no discovery, labelled "SIMULATOR" (a badge in every skin and on the waiting screen). A switch starts the new
// target, makes it the one that receives keyboard commands and hands out snapshots, then stops the old one: its queued
// commands are dropped with it, so a command never reaches the target it was not meant for. The applied choice is
// written back to source.applied next to it (the page shows it). A missing file means GAME; an unreadable or invalid
// one keeps the current target (logged once).
#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "telemetry.hpp"

namespace ksphmi {

enum class ScreenTarget { Game, Sim };

/// "game" / "sim" (the file's words).
const char* screen_target_name(ScreenTarget t);

/// The `source` key of a source.toml text: nullopt when it is missing or not "game" / "sim" (`why` says which).
std::optional<ScreenTarget> parse_screen_target(const std::string& text, std::string* why = nullptr);

/// The control file: KSPHMI_SOURCE_FILE (empty = no switch), else source.toml next to a KSPHMI_LOCAL_CONFIG named
/// config.local.toml (the Pi's ~/dev/run/ksphmi), else "" (no switch: desktops, tests).
std::string screen_source_file();

/// Where the applied choice is written: "source.applied" in the control file's directory.
std::string screen_applied_file(const std::string& control_file);

/// The simulator target of the Pi's kspsim-web.service: `game`'s rates and client name, 127.0.0.1, kRPC 50010/50011,
/// context 50012, no discovery, no preferred MAC, label "SIMULATOR".
KrpcSource::Options simulator_options(const KrpcSource::Options& game);

struct Config;

/// The game source of the settings, shared by ksphmi and ksptui: kRPC ([krpc], discovery unless the address was given
/// on the command line), KSP 2 Redux (source = "redux" / "auto", or KSPHMI_SOURCE), and on the Pi the live GAME /
/// SIMULATOR switch when a control file exists (screen_source_file()). Not started. The demo is the caller's.
std::unique_ptr<Source> make_game_source(const Config& cfg, bool explicit_address);

/// The simulator of the Pi's kspsim-web.service (kRPC 50010/50011, context 50012, label "SIMULATOR") reached at
/// `host` from another computer: `cfg`'s rates, no discovery. ksptui --sim-host (docs/tui.rst). Not started.
std::unique_ptr<Source> make_simulator_source(const Config& cfg, const std::string& host);

class SwitchSource final : public Source {
public:
    using Factory = std::function<std::unique_ptr<Source>(ScreenTarget)>;
    /// `factory` builds a stopped source for a target; `control_file` is read every `poll_seconds`;
    /// `applied_file` ("" = none) receives the applied choice.
    SwitchSource(Factory factory, std::string control_file, std::string applied_file, double poll_seconds = 0.5);
    ~SwitchSource() override;
    std::shared_ptr<const Snapshot> latest() const override;
    void command(const Command& c) override;
    void hold(const Held& h) override;
    void set_cockpit(bool shown) override;
    void set_mechjeb(bool shown) override;
    void set_contracts(bool shown) override;
    void set_map(bool shown) override;
    void set_docking(bool shown) override;
    void set_scansat(const ScansatWants& wants) override;
    std::string game_address() override;
    /// The target now in use (any thread).
    ScreenTarget target() const;
    /// Switches made so far (tests).
    int switches() const;

protected:
    void run() override;

private:
    /// Read the control file: the wanted target, or the current one when the file cannot be used.
    ScreenTarget wanted();
    /// Start `t`, make it current, then stop the previous source (telemetry thread).
    void switch_to(ScreenTarget t, const char* why);
    void write_applied() const;

    Factory factory_;
    std::string control_file_, applied_file_;
    double poll_;
    std::string problem_;  ///< last control file problem logged (run thread)
    mutable std::mutex mutex_;
    std::shared_ptr<Source> inner_;  ///< mutex_; shared so a display-thread call never races its stop
    ScreenTarget target_ = ScreenTarget::Game;  ///< mutex_
    int switches_ = 0;                          ///< mutex_
    bool cockpit_ = false, mechjeb_ = false, contracts_ = false, map_ = false, docking_ = false;  ///< mutex_
    Held held_;                                                                                  ///< mutex_
    ScansatWants scansat_;                                                                       ///< mutex_
};

}  // namespace ksphmi
