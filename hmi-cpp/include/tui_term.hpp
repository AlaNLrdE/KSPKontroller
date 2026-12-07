// ksptui terminal layer (docs/tui.rst "Screen engine"): raw mode, the alternate screen, a hidden cursor and SGR mouse
// reports while running, everything restored on exit, on SIGTERM / SIGHUP, on a crash signal and on std::terminate;
// SIGWINCH (Windows: console buffer events) for resizes; the capability guess and probe that pick a tier.
// POSIX (macOS, Linux, the Pi over SSH) and the Win32 console (Windows Terminal, conhost with VT processing).
#pragma once

#include <functional>
#include <string>

#include "tui_cells.hpp"

namespace ksphmi::tui {

struct TermSize {
    int w = 80, h = 24;
};

/// What the terminal can do. `sync`: it answered DECRQM for synchronized output (mode 2026) as known.
struct Caps {
    Tier tier = Tier::T2;
    bool sync = false;
    bool answered = false;       ///< it answered Device Attributes (DA1)
    bool linux_console = false;  ///< TERM=linux: our 16-colour palette is set (OSC P) and restored (OSC R)
    bool kitty_keys = false;     ///< it answered the kitty keyboard protocol query (CSI ? u): key releases exist
    std::string why;             ///< how the tier was chosen, for the log
};

/// The tier from the environment alone: TERM, COLORTERM, TERM_PROGRAM, WT_SESSION; `darwin_major` is the Darwin
/// kernel's major version (25 = macOS 26, whose Terminal.app takes 24-bit colour), 0 elsewhere.
Caps guess_caps(const std::function<std::string(const char*)>& env, int darwin_major);
/// The process environment for guess_caps.
std::string getenv_string(const char* name);
/// The running Darwin major version, 0 when not macOS.
int darwin_major();
/// Apply one terminal answer (an InputEvent::Reply text): DA1 ("ESC [ ? ... c"), DECRPM for mode 2026
/// ("ESC [ ? 2026 ; Ps $ y", Ps 1 or 2 = supported) and the kitty keyboard flags ("ESC [ ? flags u").
void apply_reply(Caps& caps, const std::string& reply);
/// The query the probe sends: the kitty keyboard flags, DECRQM 2026, then DA1 (every VT terminal answers DA1, so its
/// answer ends the wait).
const char* probe_query();
/// True when `bytes` hold a DA1 answer.
bool has_da1(const std::string& bytes);

class Terminal {
public:
    Terminal() = default;
    ~Terminal() { close(); }
    Terminal(const Terminal&) = delete;
    Terminal& operator=(const Terminal&) = delete;
    /// Raw input, alternate screen 1049, hidden cursor, mouse 1000 + SGR 1006; false (with `error`) when stdin or
    /// stdout is not a terminal. `linux_palette` sets our 16 colours on the Linux console.
    bool open(std::string* error, bool linux_palette = false);
    /// Restore everything open() changed (also done by the exit, signal and terminate hooks).
    void close();
    TermSize size() const;
    /// Bytes typed (or answered) within `timeout_ms`; "" on timeout or a signal.
    std::string read(int timeout_ms);
    /// All of `bytes`, in one write where the system allows it. False when the terminal is gone.
    bool write(const std::string& bytes);
    /// A resize happened since the last call.
    bool take_resized();
    /// SIGTERM / SIGHUP / console close asked us to stop.
    static bool quit_requested();
    /// Send the probe (after `extra` queries, such as the kitty graphics one) and collect what arrives until the DA1
    /// answer or `timeout_ms`.
    std::string probe(int timeout_ms, const std::string& extra = "");
    /// Ask for key release events (kitty keyboard protocol, flag 2: report event types), popped again on exit.
    void enable_key_releases();

private:
    bool open_ = false;
};

}  // namespace ksphmi::tui
