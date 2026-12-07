// ksptui terminal layer (tui_term.hpp): POSIX termios / select / SIGWINCH, or the Win32 console with VT processing.
#include "tui_term.hpp"

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cerrno>
#include <cstring>
#include <exception>

#include "tui_gfx.hpp"

#if defined(_WIN32)
#include <windows.h>
// The build targets Windows 7 headers (_WIN32_WINNT 0x0601); the VT console modes are Windows 10 1809 values.
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#ifndef DISABLE_NEWLINE_AUTO_RETURN
#define DISABLE_NEWLINE_AUTO_RETURN 0x0008
#endif
#ifndef ENABLE_VIRTUAL_TERMINAL_INPUT
#define ENABLE_VIRTUAL_TERMINAL_INPUT 0x0200
#endif
#else
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/utsname.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace ksphmi::tui {

// ------------------------------------------------------------------------------------------------- capabilities

std::string getenv_string(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
}

int darwin_major() {
#if defined(__APPLE__)
    struct utsname u {};
    if (uname(&u) == 0) return std::atoi(u.release);
#endif
    return 0;
}

Caps guess_caps(const std::function<std::string(const char*)>& env, int darwin) {
    Caps c;
    const std::string term = env("TERM"), colorterm = env("COLORTERM"), program = env("TERM_PROGRAM");
    auto has = [](const std::string& s, const char* part) { return s.find(part) != std::string::npos; };
    if (term == "vt100" || term == "vt102" || term == "vt220" || term == "vt52" || term == "dumb") {
        c.tier = Tier::T0, c.why = "TERM=" + term;
    } else if (term == "linux") {
        c.tier = Tier::T1, c.linux_console = true, c.why = "TERM=linux (console)";
    } else if (colorterm == "truecolor" || colorterm == "24bit") {
        c.tier = Tier::T3, c.why = "COLORTERM=" + colorterm;
    } else if (!env("WT_SESSION").empty()) {
        c.tier = Tier::T3, c.why = "Windows Terminal (WT_SESSION)";
    } else if (program == "Apple_Terminal") {
        c.tier = darwin >= 25 ? Tier::T3 : Tier::T2;
        c.why = darwin >= 25 ? "Terminal.app on macOS 26 or later" : "Terminal.app before macOS 26";
    } else if (program == "iTerm.app" || program == "WezTerm" || program == "ghostty" || program == "vscode") {
        c.tier = Tier::T3, c.why = "TERM_PROGRAM=" + program;
    } else if (has(term, "kitty") || has(term, "ghostty") || has(term, "alacritty") || has(term, "foot") ||
               has(term, "direct")) {
        c.tier = Tier::T3, c.why = "TERM=" + term;
    } else if (has(term, "256color")) {
        c.tier = Tier::T2, c.why = "TERM=" + term;
    } else if (term.empty()) {
#if defined(_WIN32)
        c.tier = Tier::T2, c.why = "Windows console (conhost)";
#else
        c.tier = Tier::T1, c.why = "no TERM";
#endif
    } else if (has(term, "xterm") || has(term, "screen") || has(term, "tmux") || has(term, "rxvt")) {
        c.tier = Tier::T2, c.why = "TERM=" + term;
    } else {
        c.tier = Tier::T1, c.why = "TERM=" + term + " (unknown: 16 colours)";
    }
    return c;
}

void apply_reply(Caps& caps, const std::string& r) {
    if (r.size() >= 4 && r[0] == '\x1b' && r[1] == '[' && r[2] == '?' && r.back() == 'c') caps.answered = true;
    if (r.size() >= 4 && r[0] == '\x1b' && r[1] == '[' && r[2] == '?' && r.back() == 'u') caps.kitty_keys = true;
    const char* mode = std::strstr(r.c_str(), "?2026;");
    if (mode && r.size() >= 2 && r.back() == 'y') {
        const int ps = std::atoi(mode + 6);
        caps.sync = ps == 1 || ps == 2;
    }
}

const char* probe_query() { return "\x1b[?u\x1b[?2026$p\x1b[c"; }

bool has_da1(const std::string& bytes) {
    for (size_t i = bytes.find("\x1b[?"); i != std::string::npos; i = bytes.find("\x1b[?", i + 1)) {
        size_t j = i + 3;
        while (j < bytes.size() && ((bytes[j] >= '0' && bytes[j] <= '9') || bytes[j] == ';')) ++j;
        if (j < bytes.size() && bytes[j] == 'c') return true;
    }
    return false;
}

// ------------------------------------------------------------------------------------------------- restore hooks
namespace {
// Leave mouse, synchronized output, attributes, charset and the alternate screen; show the cursor.
const char RESTORE[] = "\x1b[?1006l\x1b[?1002l\x1b[?1000l\x1b[?2026l\x1b[0m\x1b(B\x1b[?25h\x1b[?1049l";
const char RESTORE_PALETTE[] = "\x1b]R";
const char KITTY_POP[] = "\x1b[<u";
volatile std::sig_atomic_t g_active = 0, g_palette = 0, g_resized = 0, g_quit = 0, g_kitty = 0;

#if defined(_WIN32)
HANDLE g_in = INVALID_HANDLE_VALUE, g_out = INVALID_HANDLE_VALUE;
DWORD g_in_mode = 0, g_out_mode = 0;
UINT g_out_cp = 0, g_in_cp = 0;

void raw_write(const char* s, size_t n) {
    DWORD done = 0;
    if (g_out != INVALID_HANDLE_VALUE) WriteFile(g_out, s, DWORD(n), &done, nullptr);
}

void restore_now() {
    if (!g_active) return;
    g_active = 0;
    if (g_palette) raw_write(RESTORE_PALETTE, sizeof RESTORE_PALETTE - 1);
    if (g_kitty) raw_write(KITTY_POP, sizeof KITTY_POP - 1);
    raw_write(RESTORE, sizeof RESTORE - 1);
    SetConsoleMode(g_in, g_in_mode);
    SetConsoleMode(g_out, g_out_mode);
    if (g_out_cp) SetConsoleOutputCP(g_out_cp);
    if (g_in_cp) SetConsoleCP(g_in_cp);
}

BOOL WINAPI on_console_event(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) return TRUE;  // raw mode: Ctrl+C arrives as a key
    g_quit = 1;
    restore_now();
    return FALSE;
}
#else
struct termios g_saved {};

void raw_write(const char* s, size_t n) {
    while (n > 0) {
        const ssize_t w = ::write(STDOUT_FILENO, s, n);
        if (w <= 0) return;
        s += w, n -= size_t(w);
    }
}

void restore_now() {  // async-signal-safe: write(2) and tcsetattr(3) only
    if (!g_active) return;
    g_active = 0;
    if (g_palette) raw_write(RESTORE_PALETTE, sizeof RESTORE_PALETTE - 1);
    if (g_kitty) raw_write(KITTY_POP, sizeof KITTY_POP - 1);
    raw_write(RESTORE, sizeof RESTORE - 1);
    tcsetattr(STDIN_FILENO, TCSANOW, &g_saved);
}

void on_winch(int) { g_resized = 1; }
void on_quit(int) { g_quit = 1; }
#endif

void on_crash(int sig) {
    restore_now();
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

void install_hooks() {
    static bool done = false;
    if (done) return;
    done = true;
    std::atexit([] { restore_now(); });
    static std::terminate_handler previous = std::set_terminate([] {
        restore_now();
        if (previous) previous();
        std::abort();
    });
    for (int sig : {SIGSEGV, SIGABRT, SIGFPE, SIGILL}) std::signal(sig, on_crash);
#if defined(_WIN32)
    SetConsoleCtrlHandler(on_console_event, TRUE);
#else
    std::signal(SIGBUS, on_crash);
    struct sigaction sa {};
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;  // no SA_RESTART: select() returns at once and the frame is redrawn at the new size
    sa.sa_handler = on_winch;
    sigaction(SIGWINCH, &sa, nullptr);
    sa.sa_handler = on_quit;
    for (int sig : {SIGTERM, SIGHUP, SIGINT, SIGQUIT}) sigaction(sig, &sa, nullptr);
#endif
}
}  // namespace

// ------------------------------------------------------------------------------------------------- terminal

bool Terminal::open(std::string* error, bool linux_palette) {
    if (open_) return true;
#if defined(_WIN32)
    g_in = GetStdHandle(STD_INPUT_HANDLE);
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!GetConsoleMode(g_in, &g_in_mode) || !GetConsoleMode(g_out, &g_out_mode)) {
        if (error) *error = "stdin / stdout is not a console";
        return false;
    }
    const DWORD out_mode = g_out_mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING |
                           DISABLE_NEWLINE_AUTO_RETURN;
    if (!SetConsoleMode(g_out, out_mode)) {
        if (error) *error = "this console has no VT processing (Windows 10 1809 or later needed)";
        return false;
    }
    DWORD in_mode = g_in_mode & ~DWORD(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT |
                                       ENABLE_QUICK_EDIT_MODE);
    in_mode |= ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS;
    SetConsoleMode(g_in, in_mode);
    g_out_cp = GetConsoleOutputCP();
    g_in_cp = GetConsoleCP();
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#else
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        if (error) *error = "stdin / stdout is not a terminal";
        return false;
    }
    if (tcgetattr(STDIN_FILENO, &g_saved) != 0) {
        if (error) *error = std::string("tcgetattr: ") + std::strerror(errno);
        return false;
    }
    struct termios raw = g_saved;
    raw.c_iflag &= ~tcflag_t(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_cflag |= CS8;
    raw.c_lflag &= ~tcflag_t(ECHO | ICANON | IEXTEN | ISIG);  // Ctrl+C arrives as a key (quits)
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);
#endif
    install_hooks();
    g_active = 1;
    open_ = true;
    std::string enter = "\x1b[?1049h\x1b[?25l\x1b[?1000h\x1b[?1002h\x1b[?1006h\x1b[0m\x1b[H\x1b[2J";
    if (linux_palette) {
        g_palette = 1;
        char buf[16];
        for (int i = 0; i < 16; ++i) {
            const Rgb c = vga16()[size_t(i)];
            std::snprintf(buf, sizeof buf, "\x1b]P%X%02x%02x%02x", i, c.r, c.g, c.b);
            enter += buf;
        }
    }
    write(enter);
    return true;
}

void Terminal::enable_key_releases() {
    if (!open_ || g_kitty) return;
    g_kitty = 1;
    write("\x1b[>2u");
}

void Terminal::close() {
    if (!open_) return;
    open_ = false;
    restore_now();
}

TermSize Terminal::size() const {
    TermSize s;
#if defined(_WIN32)
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (GetConsoleScreenBufferInfo(g_out, &info)) {
        s.w = info.srWindow.Right - info.srWindow.Left + 1;
        s.h = info.srWindow.Bottom - info.srWindow.Top + 1;
    }
#else
    struct winsize ws {};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) s.w = ws.ws_col, s.h = ws.ws_row;
#endif
    return s;
}

std::string Terminal::read(int timeout_ms) {
    std::string out;
#if defined(_WIN32)
    if (WaitForSingleObject(g_in, DWORD(timeout_ms < 0 ? 0 : timeout_ms)) != WAIT_OBJECT_0) return out;
    INPUT_RECORD rec[64];
    DWORD n = 0;
    if (!ReadConsoleInputW(g_in, rec, 64, &n)) return out;
    std::u16string units;
    for (DWORD i = 0; i < n; ++i) {
        if (rec[i].EventType == WINDOW_BUFFER_SIZE_EVENT) g_resized = 1;
        if (rec[i].EventType != KEY_EVENT || !rec[i].Event.KeyEvent.bKeyDown) continue;
        const wchar_t ch = rec[i].Event.KeyEvent.uChar.UnicodeChar;
        if (ch) units += char16_t(ch);
    }
    for (size_t i = 0; i < units.size(); ++i) {
        char32_t cp = units[i];
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < units.size()) cp = 0x10000 + ((cp - 0xD800) << 10) + (units[++i] - 0xDC00);
        utf8_append(out, cp);
    }
#else
    fd_set set;
    FD_ZERO(&set);
    FD_SET(STDIN_FILENO, &set);
    struct timeval tv {};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    if (select(STDIN_FILENO + 1, &set, nullptr, nullptr, &tv) <= 0) return out;
    char buf[4096];
    const ssize_t n = ::read(STDIN_FILENO, buf, sizeof buf);
    if (n > 0) out.assign(buf, size_t(n));
#endif
    return out;
}

bool Terminal::write(const std::string& bytes) {
#if defined(_WIN32)
    size_t at = 0;
    while (at < bytes.size()) {
        DWORD done = 0;
        if (!WriteFile(g_out, bytes.data() + at, DWORD(bytes.size() - at), &done, nullptr) || !done) return false;
        at += done;
    }
#else
    size_t at = 0;
    while (at < bytes.size()) {
        const ssize_t w = ::write(STDOUT_FILENO, bytes.data() + at, bytes.size() - at);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return false;
        at += size_t(w);
    }
#endif
    return true;
}

bool Terminal::take_resized() {
    const bool r = g_resized;
    g_resized = 0;
    return r;
}

bool Terminal::quit_requested() { return g_quit; }

std::string Terminal::probe(int timeout_ms, const std::string& extra) {
    write(extra + probe_query());
    std::string got;
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (!has_da1(got)) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now());
        if (left.count() <= 0) break;
        got += read(int(left.count()));
    }
    return got;
}

}  // namespace ksphmi::tui
