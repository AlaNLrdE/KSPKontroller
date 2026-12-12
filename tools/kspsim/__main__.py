"""``python -m kspsim``: stand in for KSP + KSPSerialIO + kRPC, to test the Arduino and the Pi HMI without the game.

    ./ci sim                     window, board found by USB id, kRPC on 0.0.0.0:50000/50001
    ./ci sim --port COM5         a given serial port
    ./ci sim --no-board          only the Pi;  --no-krpc: only the board
    ./ci sim --headless          no window, status lines in the console
    ./ci sim --sas normal        start with SAS on in that mode (the vessel slews to it)
    ./ci sim --redux-orbit       also answer KSP 2 Redux's KSP2ORB1 orbit report on UDP 50003 (no KSP2HMI snapshot)
    ./ci sim --no-cameras        no camera channel on TCP 50004 (the CAMERAS scene then says NO CAMERA LINK)
    ./ci sim --scenario mun_transfer --web-port 8090   an HMI scenario (scenarios.py) and the web control page
"""
from __future__ import annotations

import argparse
import logging
import logging.handlers
import os
import sys
import threading
import time

from . import physics, scenarios, ships
from .arduino import BoardLink
from .krpcserver import KrpcServer
from .sim import SCENES, Simulator


# KSPSIM_LOG moves it (the Pi's kspsim-web.service: ~/dev/run/kspsim/kspsim.log)
LOG_FILE = os.environ.get("KSPSIM_LOG") or os.path.join(
    os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "build", "kspsim.log")


def setup_logging() -> str:
    """Console plus build/kspsim.log (rotated, 3 x 2 MB), so a session can be read after the fact."""
    fmt = logging.Formatter("%(asctime)s.%(msecs)03d %(name)s: %(message)s", datefmt="%Y-%m-%d %H:%M:%S")
    root = logging.getLogger()
    root.setLevel(logging.INFO)
    console = logging.StreamHandler()
    console.setFormatter(fmt)
    root.addHandler(console)
    try:
        os.makedirs(os.path.dirname(LOG_FILE), exist_ok=True)
        handler = logging.handlers.RotatingFileHandler(LOG_FILE, maxBytes=2_000_000, backupCount=3, encoding="utf-8")
        handler.setFormatter(fmt)
        root.addHandler(handler)
    except OSError as e:
        root.warning("no log file %s: %s", LOG_FILE, e)
    return LOG_FILE


def log_status(board, server, period: float = 5.0) -> None:
    """What the window shows, in the log: on every change, and at least every 30 s."""
    log = logging.getLogger("kspsim.status")
    last, last_at = None, 0.0
    while True:
        time.sleep(period)
        parts = []
        if board:
            b = board.status
            d = b.debug or {}
            age = "never" if not b.last_controls else "%.1f s ago" % (time.monotonic() - b.last_controls)
            parts.append("board %s %s [%s] sent %d recv %d bad %d last ControlPacket %s uptime %s" % (
                b.state, b.port or "-", b.detail.replace("\n", " "), b.sent, b.received, b.bad, age,
                "%d ms" % b.uptime_ms if b.uptime_ms else "--"))
            if d:
                parts.append("debug " + " ".join("%s=%s" % kv for kv in sorted(d.items())))
        if server:
            parts.append("kRPC clients %d" % len(server.clients))
        line = " | ".join(parts)
        key = line.split(" sent ")[0] if board else line  # state/port/detail changes; counters alone do not
        now = time.monotonic()
        if line and (key != last or now - last_at >= 30):
            log.info("%s", line)
            last, last_at = key, now


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(prog="kspsim", description=__doc__.splitlines()[0])
    ap.add_argument("--port", help="Arduino serial port (default: the first Arduino USB port)")
    ap.add_argument("--no-board", action="store_true", help="do not open the serial port")
    ap.add_argument("--no-krpc", action="store_true", help="do not open the kRPC ports")
    ap.add_argument("--address", default="0.0.0.0", help="kRPC listen address (default all interfaces)")
    ap.add_argument("--rpc-port", type=int, default=50000)
    ap.add_argument("--stream-port", type=int, default=50001)
    ap.add_argument("--context-port", type=int, default=50002,
                    help="UDP scene context port (the HMI asks on 50002; the Pi's kspsim-web.service uses 50012 "
                         "behind ksphmi-web's ?game=sim)")
    ap.add_argument("--web-port", type=int, default=0, help="serve the web control page on this port (0 = off)")
    ap.add_argument("--web-host", default="0.0.0.0", help="web control page listen address")
    ap.add_argument("--hmi-url", default="https://{host}:8443/?game=sim",
                    help="the web HMI link on the control page ({host} = the host the page was opened with)")
    ap.add_argument("--pi-source-file", default="",
                    help="the Pi screen's GAME / SIMULATOR control file (ksphmi's source.toml): the web page gets a "
                         "switch for it (kspsim-web.service; default off)")
    ap.add_argument("--refresh", type=float, default=0.2, help="seconds between VesselData packets (plugin default)")
    ap.add_argument("--scenario", default="orbit", choices=scenarios.names(),
                    help="start in this scenario (scenarios.py; the web control page switches them at runtime)")
    ap.add_argument("--warp", type=float, default=1.0)
    ap.add_argument("--node", metavar="DV[,SECONDS]",
                    help="start with a prograde maneuver node of DV m/s, SECONDS (default 300) ahead: the HMI's "
                         "dashed orbit (the window's Maneuver node tab changes or deletes it)")
    sas_names = [m.replace(" ", "-") for m in physics.SAS_MODES]
    ap.add_argument("--sas", choices=sas_names, help="start with SAS on in this mode")
    ap.add_argument("--skin", choices=("classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"),
                    help="ask the Pi HMI for this look on the UDP 50002 context reply (default: its own config)")
    ap.add_argument("--scene", choices=SCENES, help="start in this game scene (default flight)")
    ap.add_argument("--editor-mode", choices=("construction", "actions", "crew", "cargo"), default="construction")
    ap.add_argument("--ship", choices=[n for n in ships.NAMES if n] + ["none"],
                    help="editor ship the KSPHMI service reports in the VAB (default kerbal_x; none = no service, "
                         "as without KSPSerialIO.Hmi.dll)")
    ap.add_argument("--no-board-throttle", action="store_true",
                    help="ignore the board's throttle axis (engine off unless the window's slider says otherwise)")
    ap.add_argument("--redux-orbit", action="store_true",
                    help="answer KSP2ORB1 (KSP 2 Redux orbit report v1) on UDP 50003 from the simulated orbit")
    ap.add_argument("--camera-port", type=int, default=50004, help="camera channel TCP port (default 50004)")
    ap.add_argument("--no-cameras", action="store_true",
                    help="do not serve the camera channel (synthetic CAMERAS frames on TCP 50004)")
    ap.add_argument("--docking", action="store_true",
                    help="target a docking port on 'Demo Station' approaching the vessel's own port (the HMI's "
                         "DOCKING scene; tools/kspsim/docking.py)")
    ap.add_argument("--no-scansat", action="store_true",
                    help="answer as a game without SCANsat (the HMI hides its SCANSAT scene; tools/kspsim/scansat.py)")
    ap.add_argument("--scansat-target-off", action="store_true",
                    help="answer SET TARGET with \"off\", as the plugin does with HmiScansatTarget 0 (its default)")
    ap.add_argument("--headless", action="store_true", help="no window; print the status every 2 s")
    ap.add_argument("--seconds", type=float, default=0, help="with --headless: quit after this long (0 = never)")
    ap.add_argument("--status-period", type=float, default=2.0,
                    help="with --headless: seconds between status lines on stdout (the service: 60)")
    args = ap.parse_args(argv)
    log_path = setup_logging()
    logging.getLogger("kspsim").info("kspsim started: %s (log %s)", " ".join(sys.argv[1:] if argv is None else argv), log_path)

    sim = Simulator("orbit", args.warp)
    sim.board_throttle = not args.no_board_throttle
    server = None if args.no_krpc else KrpcServer(sim, args.address, args.rpc_port, args.stream_port,
                                                   context_port=args.context_port)
    sim.server = server
    scenarios.apply(sim, args.scenario)
    sim.warp = args.warp
    if args.skin:
        sim.set_skin(args.skin)
    if args.ship:
        sim.set_ship("" if args.ship == "none" else args.ship)
    sim.set_editor_mode(args.editor_mode)
    if args.node:
        dv, _, seconds = args.node.partition(",")
        sim.set_node(float(dv), float(seconds or 300))
    if args.docking:
        sim.docking_since = sim.ut
    sim.scansat.missing = args.no_scansat
    sim.scansat.target_enabled = not args.scansat_target_off
    if args.sas:
        sim.set_game(sas=True)
        sim.sas_mode = sas_names.index(args.sas) + 1
    board = None if args.no_board else BoardLink(sim, args.port, args.refresh)
    redux = None
    if args.redux_orbit:
        from .redux import ReduxOrbitServer
        redux = ReduxOrbitServer(sim, args.address)
        redux.start()
    cameras = None
    if not args.no_krpc and not args.no_cameras:
        from .cameras import CameraServer
        cameras = CameraServer(args.address, args.camera_port)
        try:
            cameras.start()
        except OSError as e:
            logging.getLogger("kspsim").warning("camera channel not served: %s", e)
            cameras = None
    if server:
        sim.listeners.append(lambda scene: server.stop() if scene == "closed" else server.start())
        server.start()
    if args.scene:
        sim.set_scene(args.scene)
    web = None
    if args.web_port:
        from .webcontrol import WebControl
        web = WebControl(sim, server, args.web_host, args.web_port, args.hmi_url, args.pi_source_file)
        web.start()
    sim.start()
    if board:
        board.start()
    threading.Thread(target=log_status, args=(board, server), name="StatusLog", daemon=True).start()
    try:
        if args.headless:
            end = time.monotonic() + args.seconds if args.seconds else float("inf")
            while time.monotonic() < end:
                time.sleep(min(max(0.1, args.status_period), max(0.0, end - time.monotonic())))
                with sim.lock:
                    v = sim.vessel
                    el = v.elements()
                    line = "%s alt %.1f km Ap %.1f km Pe %.1f km thr %d%%" % (
                        v.situation(), v.altitude / 1e3, el.apoapsis / 1e3, el.periapsis / 1e3, v.controls.throttle * 100)
                if board:
                    b = board.status
                    line += " | board %s %s sent %d recv %d" % (b.state, b.port, b.sent, b.received)
                if server:
                    line += " | kRPC clients %d" % len(server.clients)
                print(line, flush=True)
        else:
            from .app import App
            App(sim, board, server).run()
    except KeyboardInterrupt:
        pass
    finally:
        if web:
            web.stop()
        if board:
            board.stop()
        if server:
            server.stop()
        if redux:
            redux.stop()
        if cameras:
            cameras.stop()
        sim.stop()
    return 0


if __name__ == "__main__":
    sys.exit(main())
