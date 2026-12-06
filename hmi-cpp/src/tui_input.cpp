// ksptui keyboard and mouse decoder (tui_input.hpp).
#include "tui_input.hpp"

#include <cstdlib>

#include "tui_cells.hpp"

namespace ksphmi::tui {

namespace {
/// The numbers of CSI parameters; a kitty sub-parameter (":event") ends its number and is kept in `events`.
std::vector<int> numbers(const std::string& params, std::vector<int>* events = nullptr) {
    std::vector<int> out;
    std::string cur;
    bool sub = false;
    std::string ev;
    for (char c : params) {
        if (c == ':') {
            sub = true, ev.clear();
        } else if (c >= '0' && c <= '9') {
            (sub ? ev : cur) += c;
        } else if (c == ';') {
            if (events) events->push_back(sub && !ev.empty() ? std::atoi(ev.c_str()) : 1);
            sub = false;
            out.push_back(cur.empty() ? 0 : std::atoi(cur.c_str()));
            cur.clear();
        }
    }
    if (events) events->push_back(sub && !ev.empty() ? std::atoi(ev.c_str()) : 1);
    out.push_back(cur.empty() ? 0 : std::atoi(cur.c_str()));
    return out;
}

/// The kitty event type of a key's parameters (1 press, 2 repeat, 3 release) into the event.
void key_event_type(InputEvent& e, const std::string& params) {
    std::vector<int> ev;
    numbers(params, &ev);
    const int t = ev.size() >= 2 ? ev[1] : 1;
    e.repeat = t == 2, e.release = t == 3;
}
}  // namespace

size_t InputDecoder::decode(InputEvent& e) const {
    const std::string& b = buf_;
    const unsigned char c0 = static_cast<unsigned char>(b[0]);
    if (c0 == 0x1b) {
        if (b.size() < 2) return 0;
        const char c1 = b[1];
        if (c1 == '[') {
            if (b.size() < 3) return 0;
            if (b[2] == '[') {  // Linux console F1..F5: ESC [ [ A..E
                if (b.size() < 4) return 0;
                if (b[3] >= 'A' && b[3] <= 'E') {
                    e.kind = InputEvent::FKey, e.n = b[3] - 'A' + 1;
                    return 4;
                }
                e.kind = InputEvent::Reply, e.text = b.substr(0, 4);
                return 4;
            }
            size_t i = 2;
            while (i < b.size() && !(b[i] >= 0x40 && b[i] <= 0x7E)) ++i;
            if (i >= b.size()) return b.size() > 64 ? 1 : 0;  // a runaway sequence: drop its Esc
            const char final = b[i];
            const std::string params = b.substr(2, i - 2);
            const size_t used = i + 1;
            e.text = b.substr(0, used);
            if (!params.empty() && params[0] == '<' && (final == 'M' || final == 'm')) {
                const auto v = numbers(params.substr(1));
                if (v.size() >= 3) {
                    e.kind = InputEvent::Mouse, e.button = v[0], e.x = v[1] - 1, e.y = v[2] - 1, e.press = final == 'M';
                    if (e.button >= 32 && e.button < 64) e.motion = true, e.button -= 32;
                    return used;
                }
            }
            switch (final) {
                case 'A': e.kind = InputEvent::Up; return used;
                case 'B': e.kind = InputEvent::Down; return used;
                case 'C': e.kind = InputEvent::Right; return used;
                case 'D': e.kind = InputEvent::Left; return used;
                case 'P': case 'Q': case 'R': case 'S':
                    if (params.empty() || params[0] != '?') {
                        e.kind = InputEvent::FKey, e.n = final - 'P' + 1;
                        key_event_type(e, params);
                        return used;
                    }
                    break;
                case '~': {
                    static const int map[] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 0, 6, 7, 8, 9, 10, 0, 11, 12};
                    const int n = numbers(params)[0];
                    if (n > 0 && n < int(sizeof map / sizeof map[0]) && map[n]) {
                        e.kind = InputEvent::FKey, e.n = map[n];
                        key_event_type(e, params);
                        return used;
                    }
                    break;
                }
                case 'u':  // kitty keyboard protocol: CSI code ; mods : event u ("CSI ? flags u" is the probe's answer)
                    if (!params.empty() && params[0] != '?') {
                        const int code = numbers(params)[0];
                        key_event_type(e, params);
                        if (code == 27) e.kind = InputEvent::Escape;
                        else if (code == 13) e.kind = InputEvent::Enter;
                        else if (code == 9) e.kind = InputEvent::Tab;
                        else if (code == 127 || code == 8) e.kind = InputEvent::Backspace;
                        else if (code >= 32) e.kind = InputEvent::Char, e.ch = char32_t(code);
                        else break;
                        return used;
                    }
                    break;
                default: break;
            }
            e.kind = InputEvent::Reply;
            return used;
        }
        if (c1 == 'O') {
            if (b.size() < 3) return 0;
            const char c2 = b[2];
            if (c2 >= 'P' && c2 <= 'S') e.kind = InputEvent::FKey, e.n = c2 - 'P' + 1;
            else if (c2 == 'A') e.kind = InputEvent::Up;
            else if (c2 == 'B') e.kind = InputEvent::Down;
            else if (c2 == 'C') e.kind = InputEvent::Right;
            else if (c2 == 'D') e.kind = InputEvent::Left;
            else if (c2 == 'M') e.kind = InputEvent::Enter;
            else e.kind = InputEvent::Reply, e.text = b.substr(0, 3);
            return 3;
        }
        if (c1 == ']' || c1 == 'P' || c1 == '_') {  // OSC / DCS / APC answers: up to BEL or ST
            for (size_t i = 2; i < b.size(); ++i) {
                if (b[i] == '\x07') return e.kind = InputEvent::Reply, e.text = b.substr(0, i + 1), i + 1;
                if (b[i] == '\x1b' && i + 1 < b.size() && b[i + 1] == '\\')
                    return e.kind = InputEvent::Reply, e.text = b.substr(0, i + 2), i + 2;
            }
            return b.size() > 256 ? 1 : 0;
        }
        if (c1 >= '0' && c1 <= '9') {
            e.kind = InputEvent::EscDigit, e.ch = char32_t(c1);
            return 2;
        }
        e.kind = InputEvent::Escape;  // Esc alone, or Alt+key: the key follows as its own event
        return 1;
    }
    if (c0 == '\r' || c0 == '\n') return e.kind = InputEvent::Enter, 1;
    if (c0 == '\t') return e.kind = InputEvent::Tab, 1;
    if (c0 == 0x7f) return e.kind = InputEvent::Backspace, 1;
    if (c0 >= 1 && c0 <= 26) return e.kind = InputEvent::Ctrl, e.ch = char32_t('a' + c0 - 1), 1;
    size_t n = c0 < 0x80 ? 1 : (c0 >> 5) == 6 ? 2 : (c0 >> 4) == 14 ? 3 : (c0 >> 3) == 30 ? 4 : 1;
    if (b.size() < n) return 0;
    const std::u32string cp = utf8_decode(b.substr(0, n));
    e.kind = InputEvent::Char, e.ch = cp.empty() ? 0 : cp[0];
    return n;
}

void InputDecoder::feed(const std::string& bytes) {
    buf_ += bytes;
    while (!buf_.empty()) {
        InputEvent e;
        const size_t used = decode(e);
        if (!used) break;
        out_.push_back(e);
        buf_.erase(0, used);
    }
}

std::vector<InputEvent> InputDecoder::take(bool flush) {
    if (flush && !buf_.empty()) {
        // What is still waiting after the timeout was a lone Esc (or a cut sequence): Esc, then the rest as keys.
        InputEvent e;
        e.kind = InputEvent::Escape;
        out_.push_back(e);
        const std::string rest = buf_.substr(1);
        buf_.clear();
        feed(rest);
    }
    std::vector<InputEvent> out;
    out.swap(out_);
    return out;
}

}  // namespace ksphmi::tui
