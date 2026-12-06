// ksptui keyboard and mouse decoder (docs/tui.rst "Input"): bytes from the terminal to key events. F-keys in the
// xterm (CSI n ~), VT100/PF (ESC O P..S) and Linux console (CSI [ A..E) forms, Esc then a digit as the F-key
// fallback, arrows, Ctrl letters, Backspace, SGR mouse reports (mode 1006, motion with 1002), the kitty keyboard
// protocol's event types (CSI 24;1:3 ~ = F12 released, CSI code;mods:event u) and the capability probe's answers.
#pragma once

#include <string>
#include <vector>

namespace ksphmi::tui {

struct InputEvent {
    enum Kind { Char, FKey, EscDigit, Escape, Enter, Tab, Backspace, Up, Down, Left, Right, Ctrl, Mouse, Reply };
    Kind kind = Char;
    char32_t ch = 0;  ///< Char: the character; Ctrl: the letter ('t' for Ctrl+T); EscDigit: '0'..'9'
    int n = 0;        ///< FKey: 1..12
    int x = 0, y = 0;  ///< Mouse: 0-based cell
    int button = 0;    ///< Mouse: SGR button code (0 left, 64/65 wheel)
    bool press = true; ///< Mouse: press (M) or release (m)
    bool motion = false;  ///< Mouse: a move with a button held (mode 1002, button code + 32)
    bool release = false, repeat = false;  ///< keys: kitty keyboard protocol event types 3 / 2 (else a press)
    std::string text;  ///< Reply: a terminal answer such as "\x1b[?62;22c" or "\x1b[?2026;2$y"
};

class InputDecoder {
public:
    /// Add bytes from the terminal; complete events come out of take().
    void feed(const std::string& bytes);
    /// Events decoded so far. With `flush`, a lone Esc (or an incomplete sequence) that waited past its timeout is
    /// returned as Escape (call it when no more bytes arrived for about 50 ms).
    std::vector<InputEvent> take(bool flush = false);
    /// Bytes still waiting for the rest of a sequence.
    bool pending() const { return !buf_.empty(); }

private:
    /// One event from the front of buf_: consumed bytes, 0 when the sequence is incomplete.
    size_t decode(InputEvent& e) const;
    std::string buf_;
    std::vector<InputEvent> out_;
};

}  // namespace ksphmi::tui
