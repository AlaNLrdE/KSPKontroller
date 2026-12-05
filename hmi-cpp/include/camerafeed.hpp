// The CAMERAS scene's data (user, 2026-12-04): what the vessel's cameras see, streamed by KSPSerialIO.Hmi's camera
// channel (plugin 0.19.26.0, docs/hmi.rst "CAMERAS scene", docs/plugin.rst "Camera channel").
//
// Not kRPC: a TCP connection of its own to the game PC (CAMERA_PORT, the kRPC address), opened only while the scene
// is shown, on its own thread, so frames never wait behind telemetry and telemetry never waits behind frames. The
// plugin renders one camera at a time and only while asked ("v1 want ..."), so the game pays for the extra scene
// render only while the scene is on screen. Wire format v1 (KSPSerialIO.Hmi CameraFormat; the shared fixture
// tests/data/camera_stream_v1.txt): messages "KC" + type + 4-byte little-endian length + payload; 'L' the camera list,
// 'F' a frame (a text line, '\n', RGB565 little-endian pixels, top row first, zlib-wrapped for fmt=rgb565z), 'S' a
// status line.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace ksphmi {

constexpr int CAMERA_PORT = 50004;

struct CameraInfo {
    std::string id, kind, name, part;  ///< kind: dock, claw, rpm (RasterPropMonitor), hullcam
    double fov = 60;                   ///< vertical field of view, degrees
};

struct CameraList {
    std::string vessel;
    std::vector<CameraInfo> cameras;
};

/// "DOCKING PORT", "CLAW", "RPM CAMERA", "HULLCAM", else the kind in capitals.
std::string camera_kind_label(const std::string& kind);

/// The 'L' payload; nothing when it is not v1.
std::optional<CameraList> parse_camera_list(const std::string& text);

struct CameraFrameHeader {
    std::string id;
    int seq = 0, w = 0, h = 0;
    bool zlib = false;
    double render_ms = 0;  ///< the plugin's render time on Unity's thread
    int age_ms = 0;        ///< render to send, in the plugin
    size_t bytes = 0;
};
/// The 'F' payload's text line (without '\n'); nothing when it is not v1 or a size is out of range.
std::optional<CameraFrameHeader> parse_camera_frame_header(const std::string& line);

struct CameraStatus {
    std::string state, reason;  ///< idle | streaming | paused; reason percent-decoded
};
std::optional<CameraStatus> parse_camera_status(const std::string& text);

/// The pixels after the header: RGB565 (inflated first for zlib) to ARGB8888. False with `why` on a size mismatch,
/// a corrupt zlib stream or a zlib frame in a build without zlib.
bool decode_camera_pixels(const CameraFrameHeader& h, const std::string& data, std::vector<uint32_t>& out,
                          std::string* why = nullptr);
/// RGB565 little-endian of ARGB8888 pixels (tests, the demo feed).
std::string encode_rgb565(const std::vector<uint32_t>& argb);
/// The request line (with '\n') asking for camera `id`.
std::string camera_request(const std::string& id, int fps, int w, int h, bool zlib);
/// One message ("KC", type, length, payload).
std::string camera_message(char type, const std::string& payload);

/// A synthetic camera picture (the demo feed, tests, kspsim draws a similar one): stars, a planet's limb and, for a
/// docking port or claw, a docking target ahead; `t` seconds move it. ARGB8888, top row first.
std::vector<uint32_t> synthetic_camera_frame(int w, int h, const std::string& kind, double t);

struct CameraFrame {
    std::string id;
    int seq = 0, w = 0, h = 0;
    std::vector<uint32_t> pixels;  ///< ARGB8888, top row first
    double received = 0;           ///< monotonic() when it arrived
    double render_ms = 0;
    int age_ms = 0;                ///< render to send, in the plugin
    size_t bytes = 0;              ///< on the wire
};

/// What the CAMERAS scene shows: published as an immutable snapshot by a feed.
struct CameraFeedState {
    enum class Link { Off, Connecting, Unreachable, Linked } link = Link::Off;
    std::string problem;   ///< why Unreachable (refused, timed out, no game address)
    bool listed = false;   ///< a list arrived on this connection
    CameraList list;
    int selected = -1;     ///< index in list.cameras, -1 without cameras
    CameraStatus status;   ///< the plugin's last status line
    std::shared_ptr<const CameraFrame> frame;
    double fps = 0;        ///< frames received per second (last two seconds)
    double kb_per_frame = 0;
    int width = 0, height = 0, rate = 0;  ///< asked for
    const CameraInfo* current() const {
        return selected >= 0 && selected < int(list.cameras.size()) ? &list.cameras[size_t(selected)] : nullptr;
    }
    /// Seconds since the frame was rendered (receipt plus the plugin's own delay); < 0 without a frame.
    double frame_age(double now) const { return frame ? now - frame->received + frame->age_ms / 1000.0 : -1; }
};

/// The chosen camera by id, so it survives list changes (a part added or lost): a vanished id falls back to the first.
class CameraSelection {
public:
    int apply(const CameraList& list);
    /// `n` cameras on (negative: back), cyclically; returns the new index (-1 without cameras).
    int step(const CameraList& list, int n);
    int pick(const CameraList& list, int index);
    const std::string& id() const { return id_; }

private:
    std::string id_;
};

/// A camera feed: the TCP one (the game) or the demo's synthetic one. Display thread calls only.
class CameraFeed {
public:
    virtual ~CameraFeed() = default;
    /// The scene is shown: stream (the plugin renders only then).
    virtual void set_active(bool active) = 0;
    /// Previous / next camera (buttons, Ctrl+6 / Ctrl+7, numpad 6 / 7 on this scene).
    virtual void step(int n) = 0;
    virtual void pick(int index) = 0;
    virtual std::shared_ptr<const CameraFeedState> latest() = 0;
};

struct CameraFeedOptions {
    int port = CAMERA_PORT;
    int fps = 8, width = 960, height = 540;
    double retry_seconds = 3, connect_timeout = 3;
    double max_retry_seconds = 30;  ///< failed connections back off, doubling up to this (never a tight reconnect loop)
};

/// The plugin's channel on its own thread. `host` names the game PC (the kRPC source's address), "" while unknown;
/// called on the feed's thread before each connection.
class TcpCameraFeed final : public CameraFeed {
public:
    TcpCameraFeed(std::function<std::string()> host, CameraFeedOptions options);
    ~TcpCameraFeed() override;
    void set_active(bool active) override;
    void step(int n) override;
    void pick(int index) override;
    std::shared_ptr<const CameraFeedState> latest() override;

private:
    void run();
    /// One connection; true when it was healthy (a list and frames, or long enough), which resets the back-off.
    bool session(const std::string& host);
    bool wait(double seconds);  ///< sleep, ended early by stop or a change of `active`; true when stopping
    void publish(const std::function<void(CameraFeedState&)>& change);
    std::function<std::string()> host_;
    CameraFeedOptions options_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    bool active_ = false, stop_ = false;
    CameraSelection selection_;  ///< mutex_
    std::shared_ptr<const CameraFeedState> state_;
    std::vector<double> arrivals_;  ///< feed thread: receipt times of the last frames
    std::thread thread_;
};

/// The demo's feed (--demo, render tests): `count` synthetic cameras (docking port, claw, RPM camera ...) on the demo
/// vessel, a new frame 8 times a second while active, through the same RGB565 encode / decode path.
class DemoCameraFeed final : public CameraFeed {
public:
    explicit DemoCameraFeed(int count = 3, int width = 640, int height = 360);
    void set_active(bool active) override { active_ = active; }
    void step(int n) override;
    void pick(int index) override;
    std::shared_ptr<const CameraFeedState> latest() override;
    /// Hold the picture's time (tests): every frame then shows `t`.
    void hold(std::optional<double> t) { hold_ = t; }

private:
    CameraList list_;
    CameraSelection selection_;
    bool active_ = false;
    int width_, height_, seq_ = 0;
    double made_ = -1e9;
    std::optional<double> hold_;
    std::shared_ptr<const CameraFeedState> state_;
    void rebuild(bool new_frame);
};

}  // namespace ksphmi
