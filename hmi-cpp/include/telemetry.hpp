// Flight data sources (port of telemetry.py, with NavigationStreams and SystemsStreams).
//
// Every source runs in its own thread and publishes immutable Snapshots; the display thread only calls latest(),
// so a slow or lost connection never blocks drawing.
//  * KrpcSource reads the active vessel from the kRPC mod running inside KSP.
//  * DemoSource flies a Kepler orbit around Kerbin, so the screens can be developed without the game.
#pragma once

#include <map>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <set>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "endpoint.hpp"
#include "gameart.hpp"
#include "keyboard.hpp"
#include "krpc.hpp"
#include "model.hpp"
#include "terrain.hpp"

namespace ksphmi {

/// KSP's own Shift / Ctrl throttle rate: the whole range in two seconds (FlightInputHandler).
constexpr double KEY_THROTTLE_RATE = 0.5;

/// Send one keyboard command the way the game's own key acts. In flight (vessel != 0): SAS, RCS, gear, lights,
/// brakes, abort, staging, action groups and SAS modes through kRPC Control (one-shot changes, like the keys and
/// the board's edge toggles); throttle full / cut through KSPHMIFlight.SetThrottle (KSPSerialIO.Hmi.dll: a
/// one-shot change, so the PC's own Shift / Ctrl keep working); time warp and quicksave / quickload through
/// SpaceCenter. In the VAB only SAS / RCS, through KSPHMI.Press, the board's editor navigation (SAS next screen,
/// RCS previous). Any other scene ignores keys. Returns what happened, for the log. Errors propagate.
/// `control`: the vessel's cached Control object (0 = look it up).
std::string send_command(krpc::Client& c, const Command& cmd, uint64_t vessel, const std::string& scene,
                         uint64_t control = 0);

/// The held keys, in flight: KSPHMIFlight.SetAxes with the six axes when `axes` (every tick while one is held, then
/// once with zeros; the plugin drops values older than 0.5 s and the board's joystick wins over them) and
/// KSPHMIFlight.NudgeThrottle(direction * KEY_THROTTLE_RATE * dt) while Shift / Ctrl are held.
void send_held(krpc::Client& c, const Held& h, double throttle_dt, bool axes);

class Source {
public:
    virtual ~Source();
    void start();
    void stop();
    /// The last published snapshot (any thread). Virtual for SwitchSource (sourceswitch.hpp), which hands out its
    /// current target's snapshots.
    virtual std::shared_ptr<const Snapshot> latest() const;
    const char* name() const { return name_; }
    /// A keyboard command from the display thread. Never blocks: a source with a game link queues it for its own
    /// thread, the others only log it.
    virtual void command(const Command& c);
    /// The held keys now (display thread, on every change). Ignored without a game link.
    virtual void hold(const Held&) {}
    /// Whether the cockpit panel scene is on screen (display thread): its extra kRPC streams exist only then.
    virtual void set_cockpit(bool) {}
    /// Whether the MechJeb scene is on screen (display thread): MechJeb is polled only then.
    virtual void set_mechjeb(bool) {}
    /// Whether the CONTRACTS scene is on screen (display thread): the contracts are polled faster then.
    virtual void set_contracts(bool) {}
    /// Whether the MAP VIEW scene is on screen (display thread): the map report and camera are polled only then.
    virtual void set_map(bool) {}
    /// Whether the DOCKING scene is on screen (display thread): the docking ports are read only then.
    virtual void set_docking(bool) {}
    /// What the SCANSAT scene wants read (display thread, on every change): the report faster, its maps and a site.
    virtual void set_scansat(const ScansatWants&) {}
    /// The game PC's address the link uses (any thread; "" without a KSP 1 kRPC link): the CAMERAS scene's channel
    /// (camerafeed.hpp) connects to the same host.
    virtual std::string game_address() { return ""; }

protected:
    explicit Source(const char* name);
    virtual void run() = 0;
    virtual void publish(Snapshot snap);
    virtual void on_stop() {}
    /// Sleep up to `seconds` or until wake(); true when stop() was called.
    bool wait(double seconds);
    /// End the current wait() early (a queued keyboard press), without stopping.
    void wake();
    bool stopping() const { return stop_; }
    /// Ask the thread to finish without joining it (callable from the thread itself).
    void request_stop();

private:
    void run_guarded();
    const char* name_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::shared_ptr<const Snapshot> latest_;
    bool linked_ = false;  ///< a published snapshot had a game link (Snapshot::link_lost); guarded by mutex_
    ShipChangeTracker ship_changes_;  ///< Snapshot::ship_change across the published reports; guarded by mutex_
    std::atomic<bool> stop_{false};
    bool wake_ = false;  ///< guarded by mutex_
    std::thread thread_;
};

/// First line of an error, at most 160 characters (telemetry.py _short).
std::string short_error(const std::exception& e);

/// The VAB ship report over kRPC: KSPHMI.Revision() on every poll (about twice a second), KSPHMI.ShipReport()
/// only when the revision changes. A server error (no KSPHMI service: KSPSerialIO.Hmi.dll or kRPC missing, wrong
/// scene) or a report that does not parse clears the report, so the display keeps its static cards; a server error
/// is retried after `retry_seconds`. Link errors (krpc::ConnectionError) propagate: the session reconnects as usual.
class ShipReportPoller {
public:
    explicit ShipReportPoller(double retry_seconds = 5.0) : retry_seconds_(retry_seconds) {}
    std::shared_ptr<const ShipReport> poll(krpc::Client& c, double now);
    /// Forget the report and the revision (scene left, new connection).
    void reset();
    /// Why there is no report ("" while there is one or before the first poll).
    const std::string& problem() const { return problem_; }
    int fetches = 0;  ///< ShipReport calls made (tests)

private:
    void fail(const std::string& why, bool log_warning);
    double retry_seconds_;
    std::shared_ptr<const ShipReport> report_;
    std::optional<uint32_t> revision_;
    double retry_at_ = -1e9;
    std::string problem_;
};

/// The bodies' real looks over kRPC (KSPHMIBodies, KSPSerialIO.Hmi 0.19.8.4): Revision() every 2 s, List() when it
/// changes, then Look(name) for each body whose hash changed, at most 3 per poll and `first` before the others, so
/// the first full set arrives over a few seconds without stalling the telemetry loop. A missing service (older DLL)
/// is retried every 30 s, logged once. Link errors (krpc::ConnectionError) propagate.
class BodyLookPoller {
public:
    std::shared_ptr<const BodyLooks> poll(krpc::Client& c, double now, const std::string& first = "");
    int fetches = 0;  ///< Look calls (tests)

private:
    std::shared_ptr<const BodyLooks> looks_;
    std::map<std::string, std::string> wanted_;  ///< hashes from the last List()
    std::optional<uint32_t> revision_;
    double next_ = -1e9;
    std::string problem_;
};

/// The detail looks (KSPHMIBodies.Details / DetailPart, KSPSerialIO.Hmi 0.19.20.0) of the bodies MAP VIEW draws large
/// (`wanted`, most recent first; the first two are kept): Details() every 5 s while any is wanted; a body whose
/// listed hash is not held is read from the disk cache (`cache_dir`/<name>-<hash>.png) or downloaded one part
/// (192 KiB) per poll, checked against its hash, saved and decoded. Details no longer wanted are dropped (memory:
/// 8 MB per 2048 x 1024 look). Without zlib or the service (older DLL, retried every 30 s) it returns null.
/// Link errors (krpc::ConnectionError) propagate.
class BodyDetailPoller {
public:
    explicit BodyDetailPoller(std::string cache_dir = body_look_cache_dir()) : dir_(std::move(cache_dir)) {}
    std::shared_ptr<const BodyDetails> poll(krpc::Client& c, double now, const std::vector<std::string>& wanted);
    int lists = 0, parts = 0, disk_reads = 0, decoded = 0;  ///< tests

private:
    void publish(const std::string& name, BodyDetail detail, const std::vector<std::string>& keep);
    std::shared_ptr<const BodyDetails> details_;
    std::map<std::string, BodyDetailInfo> listed_;
    std::set<std::string> bad_;  ///< name#hash that failed to decode: not fetched again
    struct Download {
        std::string name, hash;
        size_t total = 0;
        std::vector<uint8_t> bytes;
    };
    std::optional<Download> download_;
    double next_list_ = -1e9, retry_ = -1e9;
    std::string dir_, problem_;
};

/// The EVE cloud layers KSP's map view draws (KSPHMIBodies.Clouds, KSPSerialIO.Hmi 0.19.24.0): every 10 s while MAP VIEW
/// draws any body large (`wanted`), the last answer kept (their turn is propagated from its UT). An older plugin
/// (RpcError) or a malformed answer: no clouds, retried every 60 s, logged once. Link errors propagate.
class CloudPoller {
public:
    std::shared_ptr<const CloudReport> poll(krpc::Client& c, double now, bool wanted);
    int calls = 0;  ///< tests

private:
    std::shared_ptr<const CloudReport> report_;
    double next_ = -1e9;
    std::string problem_;
};

/// The game's own icons (KSPHMIBodies.GameArt / GameArtPart, KSPSerialIO.Hmi 0.19.23.0): the art cached on disk
/// (`cache_dir`/gameart.txt and <atlas>-<hash>.png, keyed by content hash: fetched once per game install) is
/// published at the first poll, then GameArt() is asked every 30 s; an atlas whose hash is neither held nor cached is
/// downloaded one part (192 KiB) per poll and checked against its hash. An older plugin (RpcError) is retried every
/// 60 s and the cached art stays. Link errors (krpc::ConnectionError) propagate.
class GameArtPoller {
public:
    explicit GameArtPoller(std::string cache_dir = game_art_cache_dir()) : dir_(std::move(cache_dir)) {}
    std::shared_ptr<const GameArt> poll(krpc::Client& c, double now);
    int lists = 0, parts = 0, disk_reads = 0;  ///< tests

private:
    bool load(const std::string& description, std::map<std::string, std::vector<uint8_t>>* pngs);
    std::shared_ptr<const GameArt> art_;
    std::string description_;  ///< the description art_ was made from
    bool cache_read_ = false;
    std::map<std::string, std::vector<uint8_t>> downloaded_;  ///< atlases fetched for the pending description
    double next_ = -1e9;
    std::string dir_, problem_;
};

/// The reliefs (KSPHMIBodies.Relief, KSPSerialIO.Hmi 0.19.21.0) of the bodies MAP VIEW draws large (`wanted`, the
/// first three kept): read from the disk cache (`cache_dir`/<name>.relief.txt) at once, then asked of the game once
/// per session per body (every 2 s while it answers "v1 pending": the plugin samples 131,072 heights over many
/// frames, once per terrain); a different terrain signature replaces the cached one. `radius` of each body from the
/// map report turns heights into normals. An older plugin (RpcError) is retried every 30 s. Link errors propagate.
class BodyReliefPoller {
public:
    explicit BodyReliefPoller(std::string cache_dir = body_look_cache_dir()) : dir_(std::move(cache_dir)) {}
    std::shared_ptr<const BodyReliefs> poll(krpc::Client& c, double now, const std::vector<std::string>& wanted,
                                            const std::shared_ptr<const MapReport>& map);
    int asks = 0, disk_reads = 0;  ///< tests

private:
    std::shared_ptr<const BodyReliefs> reliefs_;
    std::set<std::string> confirmed_, none_;  ///< asked of the game this session: up to date / no terrain
    std::map<std::string, double> next_;      ///< when to ask again while pending
    double retry_ = -1e9;
    std::string dir_, problem_;
};

/// KSPHMIFlight.Descent (KSPSerialIO.Hmi 0.19.8.5) twice a second while `wanted` (the path may meet the ground). An
/// RpcError (an older plugin) leaves `known` false for 30 s, so the conic to sea level stands in; link errors
/// propagate.
class DescentPoller {
public:
    struct Result {
        std::shared_ptr<const DescentReport> report;
        bool known = false;  ///< the plugin answered (a null report: the path clears the ground)
        double at = 0;       ///< monotonic seconds of the answer
    };
    Result poll(krpc::Client& c, double now, bool wanted);
    int calls = 0;  ///< Descent calls (tests)

private:
    Result last_;
    double next_ = -1e9, retry_ = -1e9;
    std::string problem_;
};

/// KSPHMIFlight.TerrainTile (KSPSerialIO.Hmi 0.19.12.0): the DESCENT ground map's tiles while the Descent report
/// names a terrain signature (`terrain=`). Every half second it works out the map's window (descent_window), wants
/// the coarse tiles then the fine ones (terrain_level), reads up to 8 from the disk cache and asks the plugin for up
/// to 2 more ("v1 pending" while the game samples them: asked again later); each tile is saved in `cache_dir` and
/// never fetched again for that body and signature. A missing procedure (older plugin) is retried every 30 s, logged
/// once: the map then stays as plain as before. Link errors propagate.
class TerrainPoller {
public:
    explicit TerrainPoller(std::string cache_dir = terrain_cache_dir()) : dir_(std::move(cache_dir)) {}
    std::shared_ptr<const TerrainSet> poll(krpc::Client& c, double now, const std::string& body,
                                           const std::shared_ptr<const DescentReport>& report, double radius);
    void reset();
    int fetches = 0, disk_reads = 0, pending = 0;  ///< tests

private:
    std::shared_ptr<const TerrainSet> set_;
    std::set<TileId> none_;
    double next_ = -1e9, retry_ = -1e9;
    std::string dir_, problem_;
};

/// The Tracking Station's fleet over kRPC (SpaceCenter answers outside flight too): every vessel's name, type,
/// situation, body, apsides and crew, the planets' positions and the program's funds / science / reputation /
/// contracts, read every `period` seconds (about 8 calls per vessel). A vessel that vanishes mid-read is skipped; a
/// failed read keeps the last fleet and is logged once per reason. Link errors (krpc::ConnectionError) propagate.
class FleetPoller {
public:
    explicit FleetPoller(double period = 5.0) : period_(period) {}
    std::shared_ptr<const Fleet> poll(krpc::Client& c, double now);
    /// Forget the fleet and the body cache (scene left, new connection).
    void reset();
    int reads = 0;  ///< complete reads (tests)

private:
    struct Body {
        std::string name;
        double atmosphere = 0;
        uint64_t parent = 0;  ///< 0 for the star
    };
    const Body& body(krpc::Client& c, uint64_t id);
    std::shared_ptr<const Fleet> read(krpc::Client& c);
    double period_;
    double next_ = -1e9;
    std::map<uint64_t, Body> bodies_;
    std::shared_ptr<const Fleet> fleet_;
    std::string problem_;
};

/// The VESSEL panel over kRPC: KSPHMIFlight.VesselState() every `period` seconds, VesselShape() only when the
/// state's revision is not the shape held (new vessel, staging, docking). A server error (no KSPHMIFlight service:
/// KSPSerialIO.Hmi.dll older than 0.19.7.0 or kRPC missing) or text that does not parse clears the view and is
/// retried after `retry_seconds`, logged once per reason. Link errors (krpc::ConnectionError) propagate.
class VesselViewPoller {
public:
    explicit VesselViewPoller(double period = 0.5, double retry_seconds = 5.0)
        : period_(period), retry_seconds_(retry_seconds) {}
    std::shared_ptr<const VesselView> poll(krpc::Client& c, double now);
    /// Forget the view (new vessel session, new connection).
    void reset();
    int shape_fetches = 0;  ///< VesselShape calls made (tests)

private:
    void fail(const std::string& why, double now);
    double period_, retry_seconds_;
    std::optional<VesselView> shape_;
    std::shared_ptr<const VesselView> view_;
    double next_ = -1e9;
    std::string problem_;
};

/// The VESSEL wireframe over kRPC: KSPHMIFlight.VesselWireState() every `period` seconds, VesselWire() only when
/// the state's revision is not the geometry held (new vessel, staging, docking, the plugin's settle re-measures).
/// A server error (no such procedure: KSPSerialIO.Hmi.dll older than 0.19.10.0) or text that does not parse clears
/// the wireframe and is retried after `retry_seconds`, logged once per reason; the caller then polls the older
/// VesselViewPoller. Link errors (krpc::ConnectionError) propagate.
class VesselWirePoller {
public:
    explicit VesselWirePoller(double period = 0.5, double retry_seconds = 5.0)
        : period_(period), retry_seconds_(retry_seconds) {}
    std::shared_ptr<const VesselWire> poll(krpc::Client& c, double now);
    /// Forget the wireframe (new vessel session, new connection).
    void reset();
    /// Why there is no wireframe ("" while there is one or before the first poll).
    const std::string& problem() const { return problem_; }
    int geometry_fetches = 0;  ///< VesselWire calls made (tests)

private:
    void fail(const std::string& why, double now);
    double period_, retry_seconds_;
    std::optional<VesselWire> geometry_;
    std::shared_ptr<const VesselWire> wire_;
    double next_ = -1e9;
    std::string problem_;
};

/// The VESSEL 3D model over kRPC (KSPSerialIO.Hmi.dll 0.19.13.0): KSPHMIFlight.VesselModel() (the manifest) when the
/// wireframe's revision is not the model held, at most once a second while the plugin is still exporting (its manifest
/// lags the wireframe until every mesh and texture is read), then every mesh and texture the manifest names that is
/// not yet in memory: from the disk cache (ModelDiskCache) or VesselModelMesh / VesselModelTexture by key, for at most
/// `budget_s` per poll so the telemetry loop keeps its pace. A complete model is published only for the wireframe's
/// revision (same part order). A missing procedure (older plugin) is logged once and retried after 30 s; the VESSEL
/// view keeps the wireframe meanwhile. Link errors (krpc::ConnectionError) propagate.
class VesselModelPoller {
public:
    explicit VesselModelPoller(std::string cache_dir = ModelDiskCache::default_dir(), double budget_s = 0.04)
        : disk_(std::move(cache_dir)), budget_(budget_s) {}
    std::shared_ptr<const VesselModel> poll(krpc::Client& c, double now, uint32_t wire_revision);
    /// Forget the model held (new vessel session, new connection); fetched meshes and textures stay in memory.
    void reset();
    const std::string& problem() const { return problem_; }
    int manifest_fetches = 0, key_fetches = 0, disk_hits = 0;  ///< tests
    /// Fetched bytes since the last complete model (logged with it).
    size_t fetched_bytes = 0;

private:
    void fail(const std::string& why, double now, double retry);
    ModelDiskCache disk_;
    double budget_;
    std::optional<ModelManifest> manifest_;
    std::map<std::string, std::shared_ptr<const ModelMesh>> meshes_;
    std::map<std::string, std::shared_ptr<const ModelTexture>> textures_;
    size_t stored_bytes_ = 0;
    std::shared_ptr<const VesselModel> model_;
    double next_ = -1e9, started_ = 0;
    std::string problem_;
};

/// The MechJeb scene over kRPC: KSPHMIFlight.MechJebRevision() every `period` seconds, MechJebReport() only when
/// the revision changes. A server error (no such procedure: KSPSerialIO.Hmi.dll without MechJeb support, scene
/// changing) or a report that does not parse clears the report (the scene says "no data") and is retried after
/// `retry_seconds`, logged once per reason. Link errors (krpc::ConnectionError) propagate.
class MechJebPoller {
public:
    explicit MechJebPoller(double period = 0.5, double retry_seconds = 5.0)
        : period_(period), retry_seconds_(retry_seconds) {}
    std::shared_ptr<const MechJebReport> poll(krpc::Client& c, double now);
    /// Forget the report (scene hidden, new vessel session, new connection).
    void reset();
    /// Why there is no report ("" while there is one or before the first poll).
    const std::string& problem() const { return problem_; }
    int fetches = 0;  ///< MechJebReport calls made (tests)

private:
    void fail(const std::string& why, double now, bool retry);
    double period_, retry_seconds_;
    std::shared_ptr<const MechJebReport> report_;
    std::optional<uint32_t> revision_;
    double next_ = -1e9;
    std::string problem_;
};

/// KSPHMIFlight.Contracts (KSPSerialIO.Hmi 0.19.9.0) in every flight scene (user, 2026-12-04: the contract popups):
/// every `period` seconds, every `fast_period` while the CONTRACTS scene is shown (the plugin rebuilds it at most
/// once a second). Each new report goes through a ContractWatcher: events() holds the popups' events, and the first
/// report after reset() (a new connection, back in flight) is only their baseline. A server error (an older plugin,
/// a scene change) or a report that does not parse keeps the last report, says why in problem() and retries after
/// `retry_seconds`, logged once per reason. Link errors propagate.
class ContractsPoller {
public:
    explicit ContractsPoller(double period = 2.0, double retry_seconds = 10.0, double fast_period = 1.0)
        : period_(period), fast_period_(fast_period), retry_seconds_(retry_seconds) {}
    std::shared_ptr<const ContractsReport> poll(krpc::Client& c, double now, bool fast = false);
    /// Forget the report (left flight, new connection): the next one is a baseline. events() are kept.
    void reset();
    const std::string& problem() const { return problem_; }
    std::shared_ptr<const std::vector<ContractEvent>> events() const { return watcher_.recent(); }
    int fetches = 0;  ///< Contracts calls made (tests)

private:
    double period_, fast_period_, retry_seconds_;
    ContractWatcher watcher_;
    double last_call_ = -1e9;
    std::shared_ptr<const ContractsReport> report_;
    std::string text_;
    double next_ = -1e9;
    std::string problem_;
};

/// KSPHMIFlight.MapView (KSPSerialIO.Hmi 0.19.14.0) every `period` seconds and KSPHMIFlight.MapCamera on every
/// call while the MAP VIEW scene is shown. A report whose text did not change keeps its arrival time, so the HMI
/// propagates from it smoothly. A server error (an older plugin, a scene change) or a report that does not parse
/// keeps the last report, says why in problem() and retries after `retry_seconds`, logged once per reason. Link
/// errors propagate.
class MapPoller {
public:
    explicit MapPoller(double period = 0.5, double retry_seconds = 10.0) : period_(period), retry_seconds_(retry_seconds) {}
    /// Fill s.map, s.map_at, s.map_camera, s.map_camera_at and s.map_problem.
    void poll(krpc::Client& c, double now, Snapshot& s);
    void reset();
    const std::string& problem() const { return problem_; }
    int fetches = 0, camera_fetches = 0;  ///< calls made (tests)

private:
    double period_, retry_seconds_;
    std::shared_ptr<const MapReport> report_;
    std::string text_;
    double at_ = 0, next_ = -1e9;
    std::optional<MapCamera> camera_;
    double camera_at_ = 0;
    std::string problem_;
};

/// The SCANSAT scene over kRPC (KSPSerialIO.Hmi with SCANsat support): KSPHMIFlight.ScansatRevision() every `period`
/// seconds while the scene is shown and every `idle_period` otherwise (the tab appears only with SCANsat), and
/// ScansatReport() only when the revision changes. While shown, each wanted map is asked of ScansatMap(request) every
/// half second until SCANsat has drawn it ("v1 pending"), then downloaded with ScansatMapPart for at most `budget_s`
/// per poll and checked against its hash; a map is asked again after `refresh_s` (the coverage grows while the
/// scanners run), and the one held stays on screen meanwhile. A site is read when it moves and every 2 s. A server
/// error (an older plugin, a scene change) clears the report, says why in problem() and is retried after
/// `retry_seconds`, logged once per reason. Link errors (krpc::ConnectionError) propagate.
class ScansatPoller {
public:
    explicit ScansatPoller(double period = 1.0, double idle_period = 5.0, double retry_seconds = 10.0,
                           double budget_s = 0.03, double refresh_s = 30.0)
        : period_(period), idle_period_(idle_period), retry_seconds_(retry_seconds), budget_(budget_s),
          refresh_(refresh_s) {}
    /// Fill the snapshot's scansat fields.
    void poll(krpc::Client& c, double now, const ScansatWants& wants, Snapshot& s);
    /// Forget everything (left flight, new vessel session, new connection).
    void reset();
    const std::string& problem() const { return problem_; }
    int fetches = 0, map_calls = 0, parts = 0, site_calls = 0;  ///< calls made (tests)

private:
    struct Slot {
        std::shared_ptr<const ScansatMap> map;  ///< the last map drawn for this slot (kept while a newer one renders)
        std::string asked;                      ///< the request text being rendered or downloaded, "" = none
        std::optional<ScansatMapReply> ready;   ///< the map to download
        std::vector<uint8_t> bytes;             ///< downloaded so far
        double next = -1e9, got_at = -1e9, progress = -1;
        std::string problem;
    };
    void poll_report(krpc::Client& c, double now, bool shown);
    void poll_slot(krpc::Client& c, double now, double deadline, const std::optional<ScansatMapRequest>& request,
                   Slot& slot);
    void fail(const std::string& why, double now);
    double period_, idle_period_, retry_seconds_, budget_, refresh_;
    std::shared_ptr<const ScansatReport> report_;
    std::optional<uint32_t> revision_;
    double next_ = -1e9;
    std::string problem_;
    Slot main_, zoom_;
    std::optional<ScansatSite> site_;
    double site_lat_ = 0, site_lon_ = 0, site_at_ = -1e9;
};

/// KSPHMIFlight.ScansatAction(command) for a SCANsat command: the plugin's reply. Errors propagate.
std::string send_scansat(krpc::Client& c, const Command& cmd);

/// KSPHMIFlight.MechJebSet(key, text) or MechJebAction(key) for a MechJeb command: the plugin's reply ("ok",
/// "unknown key", "read only", "invalid value", "unavailable"). Errors propagate.
std::string send_mechjeb(krpc::Client& c, const Command& cmd);

struct Context;  // scenes.hpp

class KrpcSource : public Source {
public:
    struct Options {
        std::string address = "localhost";
        int rpc_port = 50000, stream_port = 50001;
        double rate_hz = 10, retry_seconds = 3;
        std::string client_name = "KSP HMI";
        bool discovery = true;
        double tcp_timeout = 5;      ///< reaching the port (a firewall on a Public network drops rather than refuses)
        double connect_timeout = 20;  ///< the whole handshake, longer than tcp_timeout so the two causes stay apart
        int context_port = 50002;
        std::string prefer_mac;  ///< the PC's Ethernet MAC, normalised (endpoint.hpp); "" = first resolver answer
        /// Snapshot::source_label of every snapshot ("" = the game; "SIMULATOR" when the Pi screen follows kspsim,
        /// sourceswitch.hpp), also put in front of the waiting screen's server line.
        std::string label;
        /// Where this target's art is cached on disk ("" = the usual dirs; "sim" for the Pi's simulator target): the
        /// look, relief, terrain, game art and vessel model caches go to "<dir>-<scope>" (scoped_cache_dir), so the
        /// simulator's stand-in art never replaces the game's cached art (user, 2026-12-04).
        std::string cache_scope;
    };
    explicit KrpcSource(Options options);
    ~KrpcSource() override;
    std::string address() const;
    /// The IPv4 address the link uses: address() itself, or with prefer_mac its chosen address (endpoint.hpp).
    std::string target() const;
    void command(const Command& c) override;
    void hold(const Held& h) override;
    void set_cockpit(bool shown) override;
    void set_mechjeb(bool shown) override;
    void set_contracts(bool shown) override;
    void set_map(bool shown) override;
    void set_docking(bool shown) override;
    void set_scansat(const ScansatWants& wants) override;
    std::string game_address() override { return target(); }

protected:
    void run() override;
    void publish(Snapshot snap) override;
    void on_stop() override;
    // Overridable for tests (reconnect / discovery without a server).
    virtual std::unique_ptr<krpc::Client> connect();
    virtual void session(krpc::Client& conn);
    virtual std::string discover_server();
    void follow(krpc::Client& conn, uint64_t vessel);
    /// Send the queued keyboard commands and the held keys (telemetry thread). An RpcError is logged and drops
    /// that command only; a failing held-key call is logged once per distinct error.
    void send_inputs(krpc::Client& conn, uint64_t vessel, const std::string& scene);
    /// In flight, a command thread sends each queued command as soon as it arrives, on the same connection (one
    /// RPC at a time), so a click never waits for the rest of a telemetry iteration. Returns when `stop` is set.
    void command_loop(krpc::Client& conn, uint64_t vessel, uint64_t control, const std::atomic<bool>& stop);
    /// Send one command and log what happened, with its time in the queue and in kRPC.
    void send_one(krpc::Client& conn, const Command& cmd, uint64_t vessel, const std::string& scene, uint64_t control);
    /// A MechJeb command: logged with its reply and timing ("mechjeb: ... -> ok (queued 2 ms, kRPC 48 ms)"); the
    /// reply is published with the next snapshot (Snapshot::mechjeb_reply).
    void send_mechjeb_one(krpc::Client& conn, const Command& cmd);
    /// A SCANsat command, logged and replied like a MechJeb one (Snapshot::scansat_reply).
    void send_scansat_one(krpc::Client& conn, const Command& cmd);

    Options options_;
    double period_;

private:
    /// address() resolved with the prefer_mac rule before each connection (telemetry thread); logs a change.
    std::string choose_target();
    mutable std::mutex address_mutex_;
    /// Options::address as configured (a name is resolved on every attempt); a discovered number replaces
    /// options_.address only until a connection to it fails.
    std::string configured_;
    std::optional<EndpointResolver> endpoint_;  ///< for a host name with prefer_mac (telemetry thread)
    bool endpoint_ok_ = false;                  ///< the last connection to the chosen address worked
    std::string target_;                        ///< the chosen address, "" = address() (address_mutex_)
    std::mutex client_mutex_;
    krpc::Client* active_ = nullptr;
    /// Skin field of the last context reply, refreshed about once a second in every state (telemetry thread).
    std::string context_skin_;
    int context_misses_ = 0;  ///< context requests without a reply in a row (note_context_skin)
    void note_context_skin(const Context& ctx);
    double context_at_ = -1e9;
    ShipReportPoller ship_;
    FleetPoller fleet_;
    BodyLookPoller looks_;
    BodyDetailPoller details_;
    BodyReliefPoller reliefs_;
    CloudPoller clouds_;
    GameArtPoller game_art_;
    DescentPoller descent_;
    TerrainPoller terrain_;
    VesselViewPoller vessel_view_;
    VesselWirePoller vessel_wire_;
    VesselModelPoller vessel_model_;
    std::mutex input_mutex_;
    std::vector<Command> commands_;  ///< keyboard commands waiting for the telemetry thread (input_mutex_)
    std::condition_variable input_cv_;  ///< a command was queued, or the command thread must stop
    bool sender_active_ = false;        ///< in flight the command thread sends commands_ (input_mutex_)
    Held held_;                      ///< held keys as the display thread last saw them (input_mutex_)
    std::atomic<bool> cockpit_{false};  ///< the cockpit panel scene is shown: follow() keeps CockpitStreams
    std::atomic<bool> mechjeb_{false};  ///< the MechJeb scene is shown: follow() polls MechJeb
    MechJebPoller mechjeb_poller_;
    std::atomic<bool> map_{false};  ///< the MAP VIEW scene is shown: follow() polls the map report and camera
    MapPoller map_poller_;
    std::atomic<bool> docking_{false};  ///< the DOCKING scene is shown: follow() keeps DockingStreams
    std::atomic<bool> contracts_{false};  ///< the CONTRACTS scene is shown: follow() polls the contracts faster
    ContractsPoller contracts_poller_;
    std::optional<MechJebReply> mechjeb_reply_;  ///< the plugin's last MechJeb reply (input_mutex_)
    ScansatWants scansat_;  ///< what the SCANSAT scene wants read (input_mutex_)
    ScansatPoller scansat_poller_;
    std::optional<ScansatReply> scansat_reply_;  ///< the plugin's last SCANsat reply (input_mutex_)
    std::optional<FacilityReply> facility_reply_;  ///< KSPSerialIO's last facility command reply (input_mutex_)
    uint32_t go_nonce_ = 0;  ///< the last facility command's nonce (telemetry thread; random start, see go_one)
    /// One facility command over UDP 50002 (not kRPC): its reply goes into the next snapshot.
    void go_one(const Command& cmd);
    Held sent_;                      ///< held keys last sent (telemetry thread)
    double nudged_at_ = -1;          ///< last NudgeThrottle, -1 while no throttle key is held
    std::string held_problem_;       ///< last held-key error logged
};

constexpr double KERBIN_MU = 3.5316e12;
constexpr double KERBIN_RADIUS = 600000.0;
constexpr double KERBIN_ATMOSPHERE = 70000.0;
constexpr double KERBIN_ROTATION_SPEED = 174.94;  // equatorial surface speed, m/s

struct KeplerState {
    double radius, true_anomaly, speed, radial_speed;
};

/// Elliptic orbit (0 <= e < 1) at a mean anomaly.
KeplerState kepler_state(double a, double e, double mu, double mean_anomaly);

constexpr double KERBIN_SOI = 84159286.0;

/// The demo's maneuver node: a prograde burn of `prograde` m/s at true anomaly `anomaly` (radians) of the orbit
/// (a, e), in the demo's frame (orbit in the x/z plane).
ManeuverOrbit demo_maneuver(double a, double e, double mu, double anomaly = 2.3, double prograde = 150);

/// A kerbal on EVA, as KrpcSource reports one (`--demo-eva`, the render tests): Alan Kerman, a level 4 pilot,
/// walking on Duna's equator with a part-used jetpack; no stages, no SAS / RCS / throttle / node, no side view.
Snapshot demo_eva(double ut = 0);

/// The Tracking Station of a career save (`--demo-tracking`, the render tests): 14 vessels around Kerbin, the Mun,
/// Minmus, Duna and Kerbol, one of them decaying, and the stock planets at `ut`.
Snapshot demo_tracking(double ut = 0);

/// A lander falling towards the Mun's equator over rolling hills (`--demo-descent`, the render tests): the DESCENT
/// view with a KSPHMIFlight.Descent report, the vessel moving along the path and starting over every few seconds.
Snapshot demo_descent(double ut = 0);

/// A ship on an 80 x 250 km Kerbin orbit, time accelerated by `speed`. No game or network needed.
/// `eva`: the kerbal of demo_eva() instead.
/// A facility scene of the game without the game (`--demo-scene`, the render tests): the context `scene` (space_center,
/// vab, sph, tracking_station, mission_control, ...), the career program of demo_tracking() and, in the VAB / SPH, a
/// small craft on editor page `editor_mode`.
Snapshot demo_facility(const std::string& scene, const std::string& editor_mode = "construction");

/// A waiting screen without a game (`--demo-waiting`, the render tests): "search" (LINK SEARCH, never linked),
/// "lost" (LINK LOST: a link existed and dropped), "noflight" (NOT IN FLIGHT: the game answers, no vessel and no
/// facility screen) or "sim" (the SIMULATOR source's LINK SEARCH); anything else reads as "search".
Snapshot demo_waiting(const std::string& kind);

/// The demo's SCANsat data for what the SCANSAT scene wants (DemoSource, the render tests): s.scansat when it has
/// none (demo_scansat_report()), the maps (demo_scansat_map, drawn once per request and kept) and the site readout.
void demo_scansat(Snapshot& s, const ScansatWants& wants);

class DemoSource : public Source {
public:
    explicit DemoSource(double speed = 20.0, double rate_hz = 10.0, double periapsis = 80000.0,
                        double apoapsis = 250000.0);
    ~DemoSource() override;
    Snapshot sample(double ut) const;
    bool eva = false;
    bool tracking = false;  ///< demo_tracking() instead
    bool descent = false;   ///< demo_descent() instead
    /// demo_facility(facility) instead when not empty; the touch screen's facility keys then move it as the game
    /// would (a craft with unsaved changes in the editor: the first SPACE CENTER answers "unsaved").
    std::string facility;
    /// demo_waiting(waiting) instead when not empty (`--demo-waiting`).
    std::string waiting;
    void command(const Command& c) override;
    void set_scansat(const ScansatWants& wants) override;

protected:
    void run() override;

private:
    double speed_, period_s_, a_, e_;
    /// The SCANSAT scene's wants, the target its SET / CLEAR TARGET made (none = the report's own; `cleared` = none)
    /// and the demo plugin's last reply (demo_mutex_).
    ScansatWants demo_scansat_;
    std::optional<std::pair<double, double>> demo_target_;
    bool demo_target_cleared_ = false;
    std::optional<ScansatReply> demo_scansat_reply_;
    std::mutex demo_mutex_;  ///< facility, demo_editor_, demo_unsaved_, demo_reply_ (commands come from the display)
    std::string demo_editor_ = "construction";
    bool demo_unsaved_ = true;
    std::optional<FacilityReply> demo_reply_;
};

}  // namespace ksphmi
