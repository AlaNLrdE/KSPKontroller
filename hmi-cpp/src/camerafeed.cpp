#include "camerafeed.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <sstream>

#include "fmt.hpp"
#include "log.hpp"
#include "model.hpp"
#include "net.hpp"

#ifdef KSPHMI_HAVE_ZLIB
#include <zlib.h>
#endif

namespace ksphmi {
namespace {

const char* const LOG = "ksphmi.cameras";
constexpr size_t MAX_MESSAGE = 8u << 20;

std::string decoded(const std::string& s) {
    auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && hex(s[i + 1]) >= 0 && hex(s[i + 2]) >= 0) {
            out += char(hex(s[i + 1]) * 16 + hex(s[i + 2]));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

/// key=value words of a line (after the first `skip` words).
std::vector<std::pair<std::string, std::string>> words(const std::string& line, size_t skip, std::vector<std::string>* head) {
    std::istringstream in(line);
    std::string w;
    std::vector<std::pair<std::string, std::string>> out;
    for (size_t i = 0; in >> w; ++i) {
        if (i < skip) {
            if (head) head->push_back(w);
            continue;
        }
        const size_t eq = w.find('=');
        if (eq != std::string::npos && eq > 0) out.emplace_back(w.substr(0, eq), w.substr(eq + 1));
    }
    return out;
}

bool to_int(const std::string& s, int& out) {
    if (s.empty() || s.size() > 10) return false;
    long v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
    }
    if (v > 1000000000) return false;
    out = int(v);
    return true;
}

double to_double(const std::string& s) {
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    return end && *end == 0 && std::isfinite(v) ? v : 0;
}

uint32_t argb_of_565(unsigned v) {
    const unsigned r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
    return 0xff000000u | ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
}

}  // namespace

std::string camera_kind_label(const std::string& kind) {
    if (kind == "dock") return "DOCKING PORT";
    if (kind == "claw") return "CLAW";
    if (kind == "rpm") return "RPM CAMERA";
    if (kind == "hullcam") return "HULLCAM";
    std::string out = kind;
    for (char& c : out) c = char(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

std::optional<CameraList> parse_camera_list(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line)) return std::nullopt;
    std::vector<std::string> head;
    CameraList list;
    int count = -1;
    for (const auto& [k, v] : words(line, 1, &head)) {
        if (k == "cameras" && !to_int(v, count)) return std::nullopt;
        if (k == "vessel") list.vessel = decoded(v);
    }
    if (head.empty() || head[0] != "v1" || count < 0) return std::nullopt;
    while (std::getline(in, line)) {
        std::vector<std::string> first;
        const auto kv = words(line, 1, &first);
        if (first.empty() || first[0] != "cam") continue;  // a later line kind is no format change
        CameraInfo c;
        for (const auto& [k, v] : kv) {
            if (k == "id") c.id = decoded(v);
            else if (k == "kind") c.kind = v;
            else if (k == "name") c.name = decoded(v);
            else if (k == "part") c.part = decoded(v);
            else if (k == "fov") {
                const double f = to_double(v);
                if (f > 0 && f < 180) c.fov = f;
            }
        }
        if (!c.id.empty()) list.cameras.push_back(std::move(c));
    }
    if (int(list.cameras.size()) != count) return std::nullopt;
    return list;
}

std::optional<CameraFrameHeader> parse_camera_frame_header(const std::string& line) {
    std::vector<std::string> head;
    CameraFrameHeader h;
    int bytes = -1;
    std::string fmt;
    for (const auto& [k, v] : words(line, 2, &head)) {
        if (k == "id") h.id = decoded(v);
        else if (k == "seq") to_int(v, h.seq);
        else if (k == "w") to_int(v, h.w);
        else if (k == "h") to_int(v, h.h);
        else if (k == "fmt") fmt = v;
        else if (k == "render") h.render_ms = to_double(v);
        else if (k == "age") to_int(v, h.age_ms);
        else if (k == "bytes") to_int(v, bytes);
    }
    if (head.size() < 2 || head[0] != "v1" || head[1] != "frame") return std::nullopt;
    if (h.w < 2 || h.h < 2 || h.w > 4096 || h.h > 4096 || bytes < 0 || (fmt != "rgb565" && fmt != "rgb565z"))
        return std::nullopt;
    h.zlib = fmt == "rgb565z";
    h.bytes = size_t(bytes);
    return h;
}

std::optional<CameraStatus> parse_camera_status(const std::string& text) {
    std::vector<std::string> head;
    CameraStatus s;
    for (const auto& [k, v] : words(text, 3, &head))
        if (k == "reason") s.reason = decoded(v);
    if (head.size() < 3 || head[0] != "v1" || head[1] != "status") return std::nullopt;
    s.state = head[2];
    return s;
}

bool decode_camera_pixels(const CameraFrameHeader& h, const std::string& data, std::vector<uint32_t>& out,
                          std::string* why) {
    const size_t n = size_t(h.w) * size_t(h.h), raw_size = n * 2;
    auto fail = [&](const std::string& text) {
        if (why) *why = text;
        return false;
    };
    if (data.size() != h.bytes) return fail("frame payload size differs from its header");
    const unsigned char* raw = reinterpret_cast<const unsigned char*>(data.data());
    std::vector<unsigned char> inflated;
    if (h.zlib) {
#ifdef KSPHMI_HAVE_ZLIB
        inflated.resize(raw_size);
        uLongf got = uLongf(raw_size);
        if (uncompress(inflated.data(), &got, raw, uLong(data.size())) != Z_OK || got != raw_size)
            return fail("frame does not inflate to its size");
        raw = inflated.data();
#else
        return fail("zlib frame in a build without zlib");
#endif
    } else if (data.size() != raw_size) {
        return fail("frame size differs from w x h x 2");
    }
    out.resize(n);
    for (size_t i = 0; i < n; ++i) out[i] = argb_of_565(unsigned(raw[2 * i]) | unsigned(raw[2 * i + 1]) << 8);
    return true;
}

std::string encode_rgb565(const std::vector<uint32_t>& argb) {
    std::string out(argb.size() * 2, '\0');
    for (size_t i = 0; i < argb.size(); ++i) {
        const uint32_t p = argb[i];
        const unsigned v = ((p >> 8) & 0xf800) | ((p >> 5) & 0x07e0) | ((p >> 3) & 0x001f);
        out[2 * i] = char(v & 255);
        out[2 * i + 1] = char(v >> 8);
    }
    return out;
}

std::string camera_request(const std::string& id, int fps, int w, int h, bool zlib) {
    std::string escaped;
    for (unsigned char c : id) {
        if (std::isalnum(c) || c == '.' || c == '_' || c == '~' || c == '-') escaped += char(c);
        else escaped += fmt::str("%%%02X", c);
    }
    return fmt::str("v1 want id=%s fps=%d w=%d h=%d z=%d\n", escaped.c_str(), fps, w, h, zlib ? 1 : 0);
}

std::string camera_message(char type, const std::string& payload) {
    std::string m = "KC";
    m += type;
    const uint32_t n = uint32_t(payload.size());
    for (int i = 0; i < 4; ++i) m += char((n >> (8 * i)) & 255);
    return m + payload;
}

std::vector<uint32_t> synthetic_camera_frame(int w, int h, const std::string& kind, double t) {
    std::vector<uint32_t> px(size_t(std::max(0, w)) * size_t(std::max(0, h)), 0xff02040au);
    if (w <= 0 || h <= 0) return px;
    auto put = [&](int x, int y, uint32_t c) {
        if (x >= 0 && y >= 0 && x < w && y < h) px[size_t(y) * size_t(w) + size_t(x)] = c;
    };
    // Stars: a fixed pseudo-random field drifting slowly sideways.
    uint32_t seed = 12345;
    for (int i = 0; i < w * h / 900; ++i) {
        seed = seed * 1664525u + 1013904223u;
        const int x = int((seed >> 8) % unsigned(w) + unsigned(t * 6)) % w;
        seed = seed * 1664525u + 1013904223u;
        const int y = int((seed >> 8) % unsigned(h));
        const unsigned b = 120 + (seed & 127);
        put(x, y, 0xff000000u | b << 16 | b << 8 | b);
    }
    // A planet's limb under the view: blue ocean, a lit atmosphere band; RPM cameras look down at it more.
    const double cx = w * (.5 + .08 * std::sin(t * .1)), R = w * 1.6;
    const double cy = h + R - h * (kind == "rpm" ? .55 : .28);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const double d = std::hypot(x - cx, y - cy) - R;
            if (d > h * .06) continue;
            uint32_t& p = px[size_t(y) * size_t(w) + size_t(x)];
            if (d > 0) {  // atmosphere glow
                const double a = 1 - d / (h * .06);
                const int r = int(60 * a), g = int(130 * a), b = int(230 * a);
                p = 0xff000000u | uint32_t(std::max(int((p >> 16) & 255), r)) << 16 |
                    uint32_t(std::max(int((p >> 8) & 255), g)) << 8 | uint32_t(std::max(int(p & 255), b));
            } else {
                const double depth = std::min(1.0, -d / (h * .5));
                const double land = std::sin(x * .021 + t * .05 + std::sin(y * .03) * 2) * std::sin(y * .045 - t * .02);
                const int r = land > .35 ? int(70 + 50 * depth) : int(20 + 10 * depth);
                const int g = land > .35 ? int(110 + 40 * depth) : int(70 + 40 * depth);
                const int b = land > .35 ? int(60) : int(150 + 60 * (1 - depth));
                p = 0xff000000u | uint32_t(r) << 16 | uint32_t(g) << 8 | uint32_t(b);
            }
        }
    if (kind == "dock" || kind == "claw") {
        // The target vessel's docking port ahead: a grey disc with a cross, drifting off the boresight.
        const double tx = w * (.5 + .12 * std::sin(t * .37)), ty = h * (.45 + .1 * std::cos(t * .29));
        const double r = h * (.12 + .02 * std::sin(t * .2));
        for (int y = int(ty - r) - 1; y <= int(ty + r) + 1; ++y)
            for (int x = int(tx - r) - 1; x <= int(tx + r) + 1; ++x) {
                const double d = std::hypot(x - tx, y - ty);
                if (d <= r) put(x, y, d > r * .8 ? 0xffb8bcc0u : d < r * .25 ? 0xff30343au : 0xff8a9096u);
            }
        for (int i = -int(r); i <= int(r); ++i) put(int(tx) + i, int(ty), 0xffe8e030u), put(int(tx), int(ty) + i, 0xffe8e030u);
        // The port's own boresight reticle, fixed.
        const int bx = w / 2, by = h / 2, arm = h / 10;
        for (int i = arm / 3; i <= arm; ++i)
            put(bx + i, by, 0xff40ff60u), put(bx - i, by, 0xff40ff60u), put(bx, by + i, 0xff40ff60u), put(bx, by - i, 0xff40ff60u);
    }
    return px;
}

int CameraSelection::apply(const CameraList& list) {
    for (size_t i = 0; i < list.cameras.size(); ++i)
        if (list.cameras[i].id == id_) return int(i);
    if (list.cameras.empty()) return -1;
    id_ = list.cameras.front().id;
    return 0;
}

int CameraSelection::step(const CameraList& list, int n) {
    const int count = int(list.cameras.size());
    if (!count) return -1;
    const int at = apply(list);
    const int next = ((at + n) % count + count) % count;
    id_ = list.cameras[size_t(next)].id;
    return next;
}

int CameraSelection::pick(const CameraList& list, int index) {
    if (index < 0 || index >= int(list.cameras.size())) return apply(list);
    id_ = list.cameras[size_t(index)].id;
    return index;
}

// ------------------------------------------------------------------------------------------------ TcpCameraFeed

TcpCameraFeed::TcpCameraFeed(std::function<std::string()> host, CameraFeedOptions options)
    : host_(std::move(host)), options_(options) {
    auto s = std::make_shared<CameraFeedState>();
    s->width = options_.width, s->height = options_.height, s->rate = options_.fps;
    state_ = s;
    thread_ = std::thread([this] { run(); });
}

TcpCameraFeed::~TcpCameraFeed() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void TcpCameraFeed::set_active(bool active) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (active_ == active) return;
        active_ = active;
    }
    log::info(LOG, active ? "cameras: scene shown, streaming" : "cameras: scene left, stream stopped");
    cv_.notify_all();
}

void TcpCameraFeed::step(int n) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto s = std::make_shared<CameraFeedState>(*state_);
    s->selected = selection_.step(s->list, n);
    state_ = s;
}

void TcpCameraFeed::pick(int index) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto s = std::make_shared<CameraFeedState>(*state_);
    s->selected = selection_.pick(s->list, index);
    state_ = s;
}

std::shared_ptr<const CameraFeedState> TcpCameraFeed::latest() {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

void TcpCameraFeed::publish(const std::function<void(CameraFeedState&)>& change) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto s = std::make_shared<CameraFeedState>(*state_);
    change(*s);
    s->selected = selection_.apply(s->list);
    state_ = s;
}

bool TcpCameraFeed::wait(double seconds) {
    std::unique_lock<std::mutex> lock(mutex_);
    const bool was = active_;
    cv_.wait_for(lock, std::chrono::duration<double>(seconds), [&] { return stop_ || active_ != was; });
    return stop_;
}

void TcpCameraFeed::run() {
    int fails = 0;
    while (true) {
        bool active;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [&] { return stop_ || active_; });
            if (stop_) return;
            active = active_;
        }
        (void)active;
        const std::string host = host_ ? host_() : "";
        if (host.empty()) {
            publish([](CameraFeedState& s) {
                s.link = CameraFeedState::Link::Unreachable, s.problem = "no game address yet", s.listed = false;
            });
            if (wait(1.0)) return;
            continue;
        }
        const bool healthy = session(host);
        fails = healthy ? 0 : std::min(fails + 1, 16);
        bool still;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stop_) return;
            still = active_;
        }
        // Back off after failures (refused, closed at once, too many clients): 3, 6, 12, 24, 30 s ...
        const double retry = std::min(options_.max_retry_seconds, options_.retry_seconds * std::pow(2.0, std::max(0, fails - 1)));
        if (still && fails > 1) log::info(LOG, fmt::str("cameras: retrying in %.0f s", retry));
        if (still && wait(retry)) return;
    }
}

bool TcpCameraFeed::session(const std::string& host) {
    const double started = monotonic();
    bool framed = false;
    std::string refused;  // the plugin's reason when it turns the connection away
    auto failed = [&](const std::string& why) {
        publish([&](CameraFeedState& s) {
            s.link = CameraFeedState::Link::Unreachable, s.problem = why, s.listed = false, s.frame = nullptr, s.fps = 0;
            s.list = CameraList{};  // never a stale list under NO CAMERA LINK
        });
    };
    publish([](CameraFeedState& s) { s.link = CameraFeedState::Link::Connecting, s.problem.clear(); });
    const auto addr = net::resolve_ipv4(host, options_.port);
    if (!addr) return failed(host + " does not resolve"), false;
    net::Fd fd(net::open_socket(SOCK_STREAM));
    if (!fd) return failed("no socket"), false;
    net::set_nonblocking(fd.get(), true);
    if (net::connect_to(fd.get(), *addr) != 0) {
        const int e = net::last_error();
        if (!net::connect_pending(e)) return failed(net::error_text(e)), false;
        if (net::wait(fd.get(), true, int(options_.connect_timeout * 1000)) <= 0)
            return failed(fmt::str("TCP %d timed out", options_.port)), false;
        if (const int pe = net::pending_error(fd.get())) return failed(fmt::str("TCP %d: ", options_.port) + net::error_text(pe)), false;
    }
    net::set_no_delay(fd.get());
    net::set_keepalive(fd.get());  // the plugin sends nothing while no camera changes: silence alone is no fault
    log::info(LOG, fmt::str("cameras: linked to %s:%d", host.c_str(), options_.port));
#ifdef KSPHMI_HAVE_ZLIB
    const bool zlib = true;
#else
    const bool zlib = false;
#endif
    std::string inbox, sent_id;
    bool sent_stop = false;
    char buffer[65536];
    arrivals_.clear();
    auto send_line = [&](const std::string& line) {
        size_t at = 0;
        while (at < line.size()) {
            const long n = net::send_some(fd.get(), line.data() + at, line.size() - at);
            if (n > 0) {
                at += size_t(n);
                continue;
            }
            const int e = net::last_error();
            if (n < 0 && (net::would_block(e) || net::interrupted(e))) {
                if (net::wait(fd.get(), true, 1000) <= 0) return false;
                continue;
            }
            return false;
        }
        return true;
    };
    std::string why = "closed by the game";
    while (true) {
        bool active, stop;
        std::string want;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            active = active_, stop = stop_;
            want = selection_.id();
        }
        if (stop) return true;
        if (!active) {
            if (!sent_stop) send_line("v1 stop\n");
            publish([](CameraFeedState& s) { s.link = CameraFeedState::Link::Off, s.listed = false, s.fps = 0; });
            log::info(LOG, "cameras: link closed (scene left)");
            return true;
        }
        if (!want.empty() && want != sent_id) {
            if (!send_line(camera_request(want, options_.fps, options_.width, options_.height, zlib))) {
                why = "send failed";
                break;
            }
            sent_id = want;
            log::info(LOG, "cameras: streaming " + want);
        }
        const int r = net::wait(fd.get(), false, 100);
        if (r < 0) {
            why = net::error_text(net::last_error());
            break;
        }
        if (r == 0) continue;
        const long n = net::recv_some(fd.get(), buffer, sizeof buffer);
        if (n == 0) break;
        if (n < 0) {
            const int e = net::last_error();
            if (net::would_block(e) || net::interrupted(e)) continue;
            why = net::error_text(e);
            break;
        }
        inbox.append(buffer, size_t(n));
        bool bad = false;
        while (inbox.size() >= 7) {
            if (inbox[0] != 'K' || inbox[1] != 'C') {
                bad = true;
                break;
            }
            const uint32_t len = uint32_t((unsigned char)inbox[3]) | uint32_t((unsigned char)inbox[4]) << 8 |
                                 uint32_t((unsigned char)inbox[5]) << 16 | uint32_t((unsigned char)inbox[6]) << 24;
            if (len > MAX_MESSAGE) {
                bad = true;
                break;
            }
            if (inbox.size() < 7 + size_t(len)) break;
            const char type = inbox[2];
            const std::string payload = inbox.substr(7, len);
            inbox.erase(0, 7 + size_t(len));
            if (type == 'L') {
                if (auto list = parse_camera_list(payload)) {
                    log::info(LOG, fmt::str("cameras: %zu on %s", list->cameras.size(), list->vessel.c_str()));
                    publish([&](CameraFeedState& s) {
                        s.link = CameraFeedState::Link::Linked, s.listed = true, s.list = std::move(*list);
                    });
                    sent_id.clear();  // ask again: the plugin may have lost the camera with the old list
                }
            } else if (type == 'S') {
                if (auto st = parse_camera_status(payload)) {
                    if (st->reason.rfind("too many", 0) == 0) refused = st->reason;
                    publish([&](CameraFeedState& s) { s.status = *st; });
                }
            } else if (type == 'F') {
                const size_t eol = payload.find('\n');
                const auto head = eol == std::string::npos ? std::nullopt : parse_camera_frame_header(payload.substr(0, eol));
                auto frame = std::make_shared<CameraFrame>();
                std::string problem;
                if (!head || !decode_camera_pixels(*head, payload.substr(eol + 1), frame->pixels, &problem)) {
                    log::warning(LOG, "cameras: frame dropped: " + (head ? problem : std::string("bad header")));
                    continue;
                }
                frame->id = head->id, frame->seq = head->seq, frame->w = head->w, frame->h = head->h;
                frame->received = monotonic(), frame->render_ms = head->render_ms, frame->age_ms = head->age_ms;
                frame->bytes = head->bytes;
                arrivals_.push_back(frame->received);
                while (!arrivals_.empty() && frame->received - arrivals_.front() > 2.0) arrivals_.erase(arrivals_.begin());
                const double fps = arrivals_.size() > 1 ? (arrivals_.size() - 1) / std::max(1e-3, arrivals_.back() - arrivals_.front()) : 0;
                publish([&](CameraFeedState& s) {
                    s.link = CameraFeedState::Link::Linked, s.fps = fps;
                    s.kb_per_frame = s.kb_per_frame ? s.kb_per_frame * .8 + frame->bytes / 1024.0 * .2 : frame->bytes / 1024.0;
                    s.frame = frame;
                    framed = true;
                });
            }
        }
        if (bad) {
            why = "not a camera channel (bad message)";
            break;
        }
    }
    log::warning(LOG, "cameras: link lost: " + why);
    failed(refused.empty() ? why : refused);
    return framed || monotonic() - started > 10;
}

// ------------------------------------------------------------------------------------------------ DemoCameraFeed

DemoCameraFeed::DemoCameraFeed(int count, int width, int height) : width_(width), height_(height) {
    list_.vessel = "Kerbal X";
    static const CameraInfo samples[] = {
        {"4100200300:dock:0", "dock", "Docking port", "Clamp-O-Tron Docking Port", 60},
        {"4100200301:claw:0", "claw", "Claw", "Advanced Grabbing Unit", 60},
        {"4100200302:rpm:0", "rpm", "ExtCam1", "JSI External Radial-mount Camera", 60},
        {"4100200303:hullcam:0", "hullcam", "Hullcam", "Hullcam VDS Mk1", 50},
    };
    for (int i = 0; i < count && i < 4; ++i) list_.cameras.push_back(samples[i]);
    rebuild(false);
}

void DemoCameraFeed::step(int n) {
    selection_.step(list_, n);
    rebuild(true);
}

void DemoCameraFeed::pick(int index) {
    selection_.pick(list_, index);
    rebuild(true);
}

std::shared_ptr<const CameraFeedState> DemoCameraFeed::latest() {
    const double now = monotonic();
    if (active_ && (now - made_ >= 1.0 / 8 || !state_->frame)) rebuild(true);
    return state_;
}

void DemoCameraFeed::rebuild(bool new_frame) {
    auto s = std::make_shared<CameraFeedState>();
    s->link = CameraFeedState::Link::Linked;
    s->listed = true;
    s->list = list_;
    s->selected = selection_.apply(list_);
    s->status.state = list_.cameras.empty() ? "paused" : "streaming";
    if (list_.cameras.empty()) s->status.reason = "no cameras on this vessel";
    s->width = width_, s->height = height_, s->rate = 8;
    if (state_) s->frame = state_->frame, s->fps = state_->fps, s->kb_per_frame = state_->kb_per_frame;
    const CameraInfo* cam = s->current();
    if (new_frame && active_ && cam) {
        const double now = monotonic();
        CameraFrameHeader h;
        h.id = cam->id, h.seq = ++seq_, h.w = width_, h.h = height_, h.bytes = size_t(width_) * size_t(height_) * 2;
        auto f = std::make_shared<CameraFrame>();
        decode_camera_pixels(h, encode_rgb565(synthetic_camera_frame(width_, height_, cam->kind, hold_ ? *hold_ : now)), f->pixels);
        f->id = h.id, f->seq = h.seq, f->w = h.w, f->h = h.h, f->received = now, f->render_ms = 1.8, f->age_ms = 9;
        f->bytes = h.bytes / 3;  // about what zlib makes of a game picture (docs/hmi.rst "CAMERAS scene")
        s->frame = f;
        s->fps = 8, s->kb_per_frame = f->bytes / 1024.0;
        made_ = now;
    }
    if (!cam) s->frame = nullptr;
    state_ = s;
}

}  // namespace ksphmi
