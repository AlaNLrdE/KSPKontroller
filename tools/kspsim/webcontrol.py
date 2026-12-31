"""kspsim's web control page (``--web-port``, docs/simulator.rst "Web control page"): standard library only.

    GET  /            the page (inline HTML/CSS/JS, no external libraries)
    GET  /api/state   JSON: scenario, scene, clock, vessel, controls, events, contracts, kRPC clients, what was served
    POST /api/action  JSON {"action": NAME, ...}: scenario, scene, pause, warp, throttle, stage, sas, sas_mode, flag,
                      node, contract, remote, skin, ship, pi_screen (see Control.act)

Pi screen GAME / SIMULATOR (``--pi-source-file``, docs/simulator.rst): the Pi's physical screen (ksphmi.service)
follows the game PC or this simulator. The ``pi_screen`` action writes ``source = "game" | "sim"`` into that file
(the Pi's ~/dev/run/ksphmi/source.toml); ksphmi switches live and answers in source.applied next to it, which the
page shows. The choice lives in the Pi's private state, so it survives restarts of either service.

It drives the same Simulator as the window and the command line. POSTs must be same-origin JSON (a cross-site
form cannot send one). There is no PIN: the page only drives the simulator, never the game; bind it to 127.0.0.1
(``--web-host``) where the LAN must not reach it.
"""
from __future__ import annotations

import ipaddress
import json
import logging
import math
import os
import socket
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlsplit

from . import physics, scenarios, ships
from .sim import CAMERA_MODES, GAME_FLAGS, REMOTE_KEYS, SCENES, SKINS

log = logging.getLogger("kspsim.web")

CONTRACT_IDS = ("2101", "2102", "2103", "2104")
PI_SCREEN_TARGETS = ("game", "sim")


def _toml_source(path: str):
    """The ``source`` value and the other top-level scalars of a source.toml / source.applied file, or None."""
    try:
        with open(path, encoding="utf-8") as f:
            text = f.read()
    except OSError:
        return None
    values = {}
    for line in text.splitlines():
        line = line.split("#", 1)[0].strip()
        if "=" not in line:
            continue
        key, value = (part.strip() for part in line.split("=", 1))
        values[key] = value.strip('"')
    return values


class PiScreen:
    """The Pi screen's GAME / SIMULATOR choice: written to ``path`` (ksphmi's source.toml), read back from
    source.applied, which ksphmi writes when it has switched."""

    def __init__(self, path: str) -> None:
        self.path = path
        self.applied_path = os.path.join(os.path.dirname(path), "source.applied")

    def state(self) -> dict:
        requested = (_toml_source(self.path) or {}).get("source", "game")  # no file: the game, ksphmi's default
        applied = _toml_source(self.applied_path) or {}
        at = applied.get("applied", "")
        return dict(available=True, file=self.path, requested=requested if requested in PI_SCREEN_TARGETS else "game",
                    applied=applied.get("source", ""), applied_at=float(at) if at.replace(".", "", 1).isdigit() else 0.0,
                    pid=applied.get("pid", ""))

    def set(self, target: str) -> None:
        if target not in PI_SCREEN_TARGETS:
            raise ValueError("the Pi screen is %s, not %r" % (" or ".join(PI_SCREEN_TARGETS), target))
        os.makedirs(os.path.dirname(self.path) or ".", exist_ok=True)
        tmp = self.path + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            f.write("# The Pi screen's source, chosen on kspsim's control page (docs/hmi.rst \"Pi screen source\")\n"
                    "source = \"%s\"  # game | sim\n" % target)
        os.replace(tmp, self.path)  # ksphmi never reads a half-written file


class Control:
    """The page's model: state() for GET, act() for POST (both usable without HTTP, as the tests do)."""

    def __init__(self, sim, server=None, hmi_url: str = "https://{host}:8443/?game=sim",
                 pi_source_file: str = "") -> None:
        self.sim, self.server, self.hmi_url = sim, server, hmi_url
        self.pi_screen = PiScreen(pi_source_file) if pi_source_file else None
        self.started = time.monotonic()

    # -- state ------------------------------------------------------------------------------------------------
    def state(self, host: str = "localhost") -> dict:
        sim, server = self.sim, self.server
        with sim.lock:
            r = sim.reported() if sim.vessel is not None else {}
            vessel = dict(name=r.get("name", ""), situation=r.get("situation", ""), altitude=r.get("altitude", 0.0),
                          apoapsis=r.get("apoapsis", 0.0), periapsis=r.get("periapsis", 0.0),
                          speed=r.get("orbital_speed", 0.0), vertical_speed=r.get("vertical_speed", 0.0),
                          stage=r.get("stage_number", 0), stage_fuel=r.get("stage_fuel", 0.0),
                          throttle=sim.vessel.controls.throttle if sim.vessel else 0.0, type=sim.vessel_type)
            node = sim.node_preview() if sim.scene == "flight" else None
            state = dict(
                scenario=sim.scenario_name, scene=sim.scene, ut=sim.ut, warp=sim.warp, rails_warp=sim.rails_warp,
                paused=sim.paused, skin=sim.skin, ship=sim.ship, camera=CAMERA_MODES[sim.camera_mode],
                game={f: sim.game[f] for f in GAME_FLAGS}, sas_mode=physics.SAS_MODES[sim.sas_mode - 1],
                target=sim.target_body, vessel=vessel, node=node, remote=dict(sim.remote),
                descent=sim.descent_report is not None, map_fixture=sim.map_fixture,
                events=[dict(label=label, seconds=round(t, 1)) for t, label in sim.pending_events()])
        state["scenarios"] = [dict(name=s.name, title=s.title, group=s.group, hmi_scene=s.hmi_scene,
                                   description=s.description) for s in scenarios.REGISTRY.values()]
        state["hooks"] = [h for h in scenarios.HOOKS if h not in scenarios.REGISTRY]
        state["choices"] = dict(scenes=list(SCENES), skins=list(SKINS), ships=list(ships.NAMES),
                                sas_modes=list(physics.SAS_MODES), remote=list(REMOTE_KEYS),
                                flags=list(GAME_FLAGS), contracts=list(CONTRACT_IDS))
        state["hmi_url"] = self.hmi_url.format(host=host)
        state["pi_screen"] = self.pi_screen.state() if self.pi_screen else dict(available=False)
        state["now"] = time.time()
        if server is not None:
            now = time.monotonic()
            with server._lock:
                clients = list(server.clients.values())
            state["krpc"] = dict(listening=server.listening, address=server.address, rpc_port=server.rpc_port,
                                 stream_port=server.stream_port, context_port=server.context_port, error=server.error)
            state["clients"] = [dict(name=c.name, address=c.address, calls=c.calls, streams=len(c.streams),
                                     seconds=round(now - c.connected_at)) for c in clients]
            with server._stats_lock:
                stats = {k: list(v) for k, v in server.stats.items()}
            state["served"] = [dict(name=k, calls=v[0], errors=v[1], error=v[2]) for k, v in sorted(stats.items())]
            report = server.contracts_finished
            state["contracts"] = [dict(id=c, state=report[c][0] if c in report else "active") for c in CONTRACT_IDS]
        return state

    # -- actions ----------------------------------------------------------------------------------------------
    def act(self, request: dict) -> str:
        """Do one action; returns a line for the page, raises ValueError for a bad request."""
        sim = self.sim
        action = str(request.get("action", ""))
        value = request.get("value")
        if action == "scenario":
            s = scenarios.apply(sim, str(value))
            return "scenario %s: %s" % (s.name, s.title)
        if action == "scene":
            if value not in SCENES:
                raise ValueError("unknown scene %r" % value)
            sim.set_scene(value)
            return "scene " + value
        if action == "pause":
            sim.set_paused(bool(value))
            return "paused" if value else "running"
        if action == "warp":
            sim.set_time_warp(rails=int(value))
            return "time warp %gx" % sim.warp
        if action == "throttle":
            t = max(0.0, min(1.0, _finite(value)))
            sim.set_manual(throttle=t)
            return "throttle %d%%" % round(t * 100)
        if action == "stage":
            sim.set_manual(stage=True)
            threading.Timer(0.3, lambda: sim.set_manual(stage=False)).start()
            return "stage"
        if action == "flag":
            name = str(request.get("name", ""))
            if name not in GAME_FLAGS:
                raise ValueError("unknown flag %r" % name)
            sim.set_game(**{name: bool(value)})
            return "%s %s" % (name.upper(), "on" if value else "off")
        if action == "sas_mode":
            if value not in physics.SAS_MODES:
                raise ValueError("unknown SAS mode %r" % value)
            sim.sas_mode = physics.SAS_MODES.index(value) + 1
            return "SAS mode " + value
        if action == "target":
            with sim.lock:
                sim.target_body = bool(value)
            return "Mun targeted" if value else "no target"
        if action == "node":
            if value is None:
                sim.set_node(None)
                return "node deleted"
            sim.set_node(_finite(value), _finite(request.get("seconds", 300)))
            return "node %.0f m/s" % float(value)
        if action == "contract":
            cid, state = str(request.get("id", "")), str(value)
            if cid not in CONTRACT_IDS or state not in ("completed", "failed"):
                raise ValueError("contract must be one of %s, state completed or failed" % ", ".join(CONTRACT_IDS))
            if self.server is None:
                raise ValueError("no kRPC server (--no-krpc)")
            self.server.finish_contract(cid, state)
            return "contract %s %s" % (cid, state)
        if action == "remote":
            sim.press_remote(str(request.get("key", "")), None if value is None else int(value))
            return "remote %s" % request.get("key")
        if action == "skin":
            if value not in SKINS:
                raise ValueError("unknown skin %r" % value)
            sim.set_skin(value)
            return "skin " + (value or "from the HMI config")
        if action == "ship":
            sim.set_ship(str(value))
            return "ship " + (value or "none")
        if action == "pi_screen":
            if self.pi_screen is None:
                raise ValueError("no Pi screen control here (kspsim runs without --pi-source-file)")
            self.pi_screen.set(str(value))
            log.info("Pi screen source: %s requested (%s)", value, self.pi_screen.path)
            return "Pi screen: %s requested" % ("SIMULATOR" if value == "sim" else "GAME")
        raise ValueError("unknown action %r" % action)


def _no_constant(name: str):
    raise ValueError("%s is not a number here" % name)


def _finite(value) -> float:
    number = float(value)
    if not math.isfinite(number):
        raise ValueError("a finite number is expected")
    return number


class _Handler(BaseHTTPRequestHandler):
    control: Control = None  # set per server
    server_version = "kspsim-web"
    timeout = 15  # seconds without data: an idle connection must not keep its thread

    def log_message(self, fmt, *args):  # the access log goes to debug, actions to info
        log.debug("%s " + fmt, self.client_address[0], *args)

    def _send(self, status: int, body: bytes, ctype: str) -> None:
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Referrer-Policy", "no-referrer")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def _json(self, status: int, obj) -> None:
        self._send(status, json.dumps(obj).encode(), "application/json")

    def _host(self) -> str:
        host = self.headers.get("Host", "") or socket.gethostname()
        if host.startswith("["):
            return host.split("]")[0] + "]"
        return host.rsplit(":", 1)[0] if ":" in host else host

    def _local_name(self) -> bool:
        """False for a public name in Host: a hostile web page can point its own domain at this address (DNS
        rebinding) and would then pass the Origin check."""
        host = self._host().strip("[]").rstrip(".").lower()
        try:
            ipaddress.ip_address(host.split("%", 1)[0])
            return True
        except ValueError:
            return "." not in host or host.endswith((".local", ".lan", ".home", ".internal", ".home.arpa")) \
                or host == socket.getfqdn().lower()

    def do_GET(self):  # noqa: N802
        path = urlsplit(self.path).path
        if path in ("/", "/index.html"):
            self._send(200, PAGE.encode("utf-8"), "text/html; charset=utf-8")
        elif path == "/api/state":
            self._json(200, self.control.state(self._host()))
        else:
            self._send(404, b"not found\n", "text/plain")

    do_HEAD = do_GET

    def do_POST(self):  # noqa: N802
        if urlsplit(self.path).path != "/api/action":
            return self._send(404, b"not found\n", "text/plain")
        if not self._local_name():
            return self._json(403, {"error": "open this page by its address or .local name"})
        origin = self.headers.get("Origin")
        if origin and urlsplit(origin).netloc != self.headers.get("Host", ""):
            return self._json(403, {"error": "cross-origin request refused"})
        if "application/json" not in self.headers.get("Content-Type", ""):
            return self._json(415, {"error": "JSON only"})
        try:
            length = int(self.headers.get("Content-Length", "0") or 0)
        except ValueError:
            length = -1
        if length < 0:
            return self._json(400, {"error": "bad Content-Length"})
        if length > 4096:
            return self._json(413, {"error": "too large"})
        try:
            request = json.loads(self.rfile.read(length) or b"{}", parse_constant=_no_constant)
            if not isinstance(request, dict):
                raise ValueError("a JSON object is expected")
            message = self.control.act(request)
        except (ValueError, TypeError, OverflowError) as e:
            return self._json(400, {"error": str(e)})
        log.info("web %s: %s", self.client_address[0], message)
        self._json(200, {"ok": True, "message": message})


class _DualStackServer(ThreadingHTTPServer):
    """IPv6 socket that also accepts IPv4 (IPV6_V6ONLY off): Chrome may try the Pi's .local IPv6 address first and
    gave ERR_CONNECTION_REFUSED on an IPv4-only listener (user, 2026-12-04)."""
    address_family = socket.AF_INET6

    def server_bind(self) -> None:
        self.socket.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY, 0)
        super().server_bind()


class WebControl:
    """The page's HTTP server on its own thread; port 0 picks a free one (tests)."""

    def __init__(self, sim, server=None, host: str = "0.0.0.0", port: int = 8090,
                 hmi_url: str = "https://{host}:8443/?game=sim", pi_source_file: str = "") -> None:
        self.control = Control(sim, server, hmi_url, pi_source_file)
        handler = type("Handler", (_Handler,), {"control": self.control})
        ThreadingHTTPServer.allow_reuse_address = True
        self.httpd = None
        if host in ("0.0.0.0", "::", "") and socket.has_ipv6:
            try:
                self.httpd = _DualStackServer(("::", port), handler)
            except OSError:  # no IPv6 on this machine: IPv4 only
                self.httpd = None
        if self.httpd is None:
            self.httpd = ThreadingHTTPServer(("0.0.0.0" if host in ("::", "") else host, port), handler)
        self.httpd.daemon_threads = True
        self.port = self.httpd.server_address[1]
        self._thread = threading.Thread(target=self.httpd.serve_forever, name="kspsim-web", daemon=True)

    def start(self) -> None:
        self._thread.start()
        log.info("web control page on http://%s:%d/", self.httpd.server_address[0], self.port)

    def stop(self) -> None:
        self.httpd.shutdown()
        self.httpd.server_close()


PAGE = r"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>kspsim control</title>
<style>
  :root { color-scheme: light dark; --bg: #f4f6f8; --fg: #1d2329; --muted: #5d6a75; --card: #fff; --line: #d6dde3;
          --accent: #1565c0; --ok: #2e7d32; --bad: #c62828; --warn: #ef6c00; }
  @media (prefers-color-scheme: dark) { :root { --bg: #11161b; --fg: #dde3e8; --muted: #8b98a3; --card: #1a2129;
          --line: #2c3640; --accent: #64b5f6; --ok: #81c784; --bad: #ef9a9a; --warn: #ffb74d; } }
  * { box-sizing: border-box; }
  body { margin: 0; background: var(--bg); color: var(--fg); font: 14px/1.45 system-ui, sans-serif; }
  header { display: flex; flex-wrap: wrap; gap: 8px 16px; align-items: center; padding: 12px 16px;
           border-bottom: 1px solid var(--line); background: var(--card); }
  header h1 { font-size: 17px; margin: 0; }
  header a { color: var(--accent); font-weight: 600; }
  main { display: grid; gap: 12px; padding: 12px 16px; grid-template-columns: repeat(auto-fit, minmax(320px, 1fr)); }
  section { background: var(--card); border: 1px solid var(--line); border-radius: 8px; padding: 12px; min-width: 0; }
  h2 { font-size: 13px; text-transform: uppercase; letter-spacing: .06em; color: var(--muted); margin: 0 0 8px; }
  button, select, input { font: inherit; color: inherit; background: var(--bg); border: 1px solid var(--line);
                          border-radius: 6px; padding: 5px 10px; }
  button { cursor: pointer; } button:hover { border-color: var(--accent); }
  button.on { background: var(--accent); color: var(--card); border-color: var(--accent); }
  .row { display: flex; flex-wrap: wrap; gap: 6px; align-items: center; margin: 6px 0; }
  .grid { display: grid; grid-template-columns: max-content 1fr; gap: 2px 12px; }
  .muted { color: var(--muted); } .ok { color: var(--ok); } .bad { color: var(--bad); } .warn { color: var(--warn); }
  .scen { display: grid; gap: 6px; }
  .scen button { text-align: left; display: block; width: 100%; }
  .scen small { display: block; color: var(--muted); }
  .scen button.on small { color: inherit; opacity: .85; }
  table { width: 100%; border-collapse: collapse; font-size: 12px; }
  td, th { text-align: left; padding: 2px 6px; border-bottom: 1px solid var(--line); vertical-align: top; }
  td.n { text-align: right; font-variant-numeric: tabular-nums; }
  .scroll { max-height: 360px; overflow: auto; }
  #msg { min-height: 1.4em; }
  input[type=range] { width: 180px; padding: 0; }
</style>
</head>
<body>
<header>
  <h1>kspsim control</h1>
  <span id="clock" class="muted"></span>
  <a id="hmi" href="#" target="_blank" rel="noopener">Open the web HMI on the simulator</a>
  <span id="msg" class="muted"></span>
  <span id="piscreen" class="row" style="margin:0" hidden>Pi screen:
    <button data-piscreen="game">GAME</button><button data-piscreen="sim">SIMULATOR</button>
    <span id="pistate" class="muted"></span></span>
</header>
<main>
  <section><h2>Scenarios</h2><div id="scenarios" class="scen"></div><p id="hooks" class="muted"></p></section>
  <section><h2>Simulation</h2>
    <div class="row"><button id="pause"></button>
      <label>Warp <select id="warp"></select></label></div>
    <div class="row"><label>Scene <select id="scene"></select></label></div>
    <div class="grid" id="vessel"></div>
  </section>
  <section><h2>Flight controls</h2>
    <div class="row"><label>Throttle <input id="throttle" type="range" min="0" max="100" step="5"></label>
      <span id="thr"></span><button data-throttle="0">0</button><button data-throttle="100">Full</button></div>
    <div class="row"><button id="stage">STAGE</button></div>
    <div class="row" id="flags"></div>
    <div class="row"><label>SAS mode <select id="sasmode"></select></label></div>
    <div class="row"><button id="target"></button></div>
    <div class="row"><label>Node <input id="nodedv" type="number" value="840" style="width:6em"> m/s in
      <input id="nodet" type="number" value="300" style="width:5em"> s</label>
      <button id="nodeset">Set</button><button id="nodedel">Delete</button></div>
    <div id="node" class="muted"></div>
  </section>
  <section><h2>Events</h2>
    <div id="contracts"></div>
    <div id="events" class="muted"></div>
    <h2 style="margin-top:12px">HMI remote (numpad)</h2>
    <div class="row"><button data-remote="steps" data-value="-1">&lt; scene</button>
      <button data-remote="steps" data-value="1">scene &gt;</button>
      <button data-remote="side">side view</button><button data-remote="system">system</button>
      <button data-remote="vessel">vessel mode</button><button data-remote="map">map follow</button>
      <button data-remote="focus">map focus</button><button data-remote="view">3D/wire</button></div>
    <div class="row">Skin <span id="skins"></span></div>
    <div class="row"><label>VAB ship <select id="ship"></select></label></div>
  </section>
  <section><h2>kRPC clients</h2><div id="krpc" class="muted"></div><div id="clients"></div></section>
  <section><h2>What kspsim served</h2><div class="scroll"><table id="served"></table></div></section>
</main>
<script>
'use strict';
var S = null, busy = false;
function $(id) { return document.getElementById(id); }
function el(tag, attrs, text) {
  var e = document.createElement(tag);
  for (var k in attrs || {}) e.setAttribute(k, attrs[k]);
  if (text !== undefined) e.textContent = text;
  return e;
}
function act(body) {
  return fetch('/api/action', { method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(body) }).then(function (r) { return r.json(); }).then(function (j) {
      $('msg').textContent = j.error ? 'error: ' + j.error : j.message;
      $('msg').className = j.error ? 'bad' : 'muted';
      return refresh();
    });
}
function km(m) { return (m / 1000).toFixed(1) + ' km'; }
function hms(s) { s = Math.max(0, Math.floor(s)); var d = Math.floor(s / 21600); s -= d * 21600;
  return 'D' + (d + 1) + ' ' + [Math.floor(s / 3600), Math.floor(s / 60) % 60, s % 60]
    .map(function (n) { return String(n).padStart(2, '0'); }).join(':'); }
function options(sel, items, current, label) {
  if (sel.options.length !== items.length) {
    sel.innerHTML = '';
    items.forEach(function (v) { sel.appendChild(el('option', { value: v }, label ? label(v) : (v || '(none)'))); });
  }
  if (document.activeElement !== sel) sel.value = current;
}
function render() {
  var s = S;
  $('clock').textContent = 'UT ' + hms(s.ut) + (s.paused ? '  PAUSED' : '') + '  scenario ' + s.scenario;
  $('hmi').href = s.hmi_url;
  var p = s.pi_screen;
  $('piscreen').hidden = !p.available;
  if (p.available) {
    document.querySelectorAll('[data-piscreen]').forEach(function (b) {
      b.className = b.dataset.piscreen === p.requested ? 'on' : ''; });
    var shown = p.applied === 'sim' ? 'SIMULATOR' : p.applied === 'game' ? 'GAME' : '';
    $('pistate').textContent = !shown ? 'ksphmi has not answered yet (is ksphmi.service running?)'
      : p.applied === p.requested ? 'showing ' + shown : 'switching... (still ' + shown + ')';
    $('pistate').className = p.applied && p.applied !== p.requested ? 'warn' : 'muted';
  }
  var box = $('scenarios'); box.innerHTML = '';
  ['flight', 'facility', 'event'].forEach(function (group) {
    s.scenarios.filter(function (x) { return x.group === group; }).forEach(function (x) {
      var b = el('button', { 'data-scenario': x.name, class: x.name === s.scenario ? 'on' : '' });
      b.appendChild(el('strong', {}, x.title));
      b.appendChild(el('small', {}, x.description + (x.hmi_scene ? '  (HMI: ' + x.hmi_scene + ')' : '')));
      box.appendChild(b);
    });
  });
  $('hooks').textContent = s.hooks.length ? 'Reserved, not installed yet: ' + s.hooks.join(', ') : '';
  $('pause').textContent = s.paused ? 'Resume' : 'Pause';
  options($('warp'), [0, 1, 2, 3, 4, 5, 6, 7], s.rails_warp, function (v) { return [1, 5, 10, 50, 100, 1000, 10000, 100000][v] + 'x'; });
  options($('scene'), s.choices.scenes, s.scene);
  var v = s.vessel, g = $('vessel'); g.innerHTML = '';
  [['Vessel', v.name + ' (' + v.type + ')'], ['Situation', v.situation], ['Altitude', km(v.altitude)],
   ['Ap / Pe', km(v.apoapsis) + ' / ' + km(v.periapsis)], ['Speed', v.speed.toFixed(1) + ' m/s (vertical ' +
   v.vertical_speed.toFixed(1) + ')'], ['Stage', v.stage + ', fuel ' + v.stage_fuel.toFixed(0) + ' %'],
   ['Camera', s.camera], ['MAP VIEW', s.map_fixture + (s.descent ? ', descent report' : '')]]
    .forEach(function (p) { g.appendChild(el('span', { class: 'muted' }, p[0])); g.appendChild(el('span', {}, p[1])); });
  if (document.activeElement !== $('throttle')) $('throttle').value = Math.round(v.throttle * 100);
  $('thr').textContent = Math.round(v.throttle * 100) + ' %';
  var f = $('flags'); f.innerHTML = '';
  s.choices.flags.forEach(function (n) {
    f.appendChild(el('button', { 'data-flag': n, class: s.game[n] ? 'on' : '' }, n.toUpperCase()));
  });
  options($('sasmode'), s.choices.sas_modes, s.sas_mode);
  $('target').textContent = s.target ? 'Untarget the Mun' : 'Target the Mun';
  $('node').textContent = s.node ? 'Node ' + s.node.dv.toFixed(0) + ' m/s in ' + s.node.time.toFixed(0) + ' s: Ap ' +
    km(s.node.apoapsis) + ', Pe ' + km(s.node.periapsis) : 'No maneuver node';
  var c = $('contracts'); c.innerHTML = '';
  (s.contracts || []).forEach(function (k) {
    var r = el('div', { class: 'row' });
    r.appendChild(el('span', { class: k.state === 'active' ? '' : k.state === 'completed' ? 'ok' : 'bad' },
      'Contract ' + k.id + ': ' + k.state));
    if (k.state === 'active') {
      r.appendChild(el('button', { 'data-contract': k.id, 'data-value': 'completed' }, 'complete'));
      r.appendChild(el('button', { 'data-contract': k.id, 'data-value': 'failed' }, 'fail'));
    }
    c.appendChild(r);
  });
  $('events').textContent = s.events.length ? 'Coming: ' + s.events.map(function (e) {
    return e.label + ' in ' + e.seconds.toFixed(0) + ' s'; }).join('; ') : '';
  var sk = $('skins'); sk.innerHTML = '';
  // Every skin goes by name on the context channel ('' = no field: the HMI's own config), and the one sent is lit.
  // Never the numpad remote's skin key here (action 'remote', key 'skin', still in the API): the HMI lets the
  // latest request win, a key holding until the context value CHANGES, so a mix of both made buttons do nothing.
  s.choices.skins.slice(1).concat(['']).forEach(function (n) {
    var b = el('button', { 'data-skin': n }, n || 'config');
    if (s.skin === n) b.className = 'on';
    sk.appendChild(b);
  });
  options($('ship'), s.choices.ships, s.ship);
  var k = s.krpc;
  $('krpc').textContent = k ? (k.listening ? 'kRPC on ' + k.address + ':' + k.rpc_port + '/' + k.stream_port +
    ', context UDP ' + k.context_port : 'kRPC closed ' + (k.error || '')) : 'kRPC off (--no-krpc)';
  var t = el('table');
  t.appendChild(el('tr')).innerHTML = '<th>Client</th><th>From</th><th>Calls</th><th>Streams</th><th>For</th>';
  (s.clients || []).forEach(function (x) {
    var r = el('tr');
    [x.name, x.address, x.calls, x.streams, x.seconds + ' s'].forEach(function (v, i) {
      r.appendChild(el('td', i > 1 ? { class: 'n' } : {}, v)); });
    t.appendChild(r);
  });
  if (!(s.clients || []).length) t.appendChild(el('tr')).appendChild(el('td', { colspan: 5, class: 'muted' }, 'No HMI connected'));
  $('clients').innerHTML = ''; $('clients').appendChild(t);
  var sv = $('served'); sv.innerHTML = '<tr><th>Procedure</th><th>Calls</th><th>Errors</th></tr>';
  (s.served || []).forEach(function (x) {
    var r = el('tr', x.errors ? { title: x.error } : {});
    r.appendChild(el('td', x.errors ? { class: 'warn' } : {}, x.name));
    r.appendChild(el('td', { class: 'n' }, x.calls));
    r.appendChild(el('td', { class: 'n' + (x.errors ? ' warn' : '') }, x.errors ? x.errors + ': ' + x.error : ''));
    sv.appendChild(r);
  });
}
function refresh() {
  return fetch('/api/state', { cache: 'no-store' }).then(function (r) { return r.json(); })
    .then(function (s) { S = s; render(); })
    .catch(function (e) { $('msg').textContent = 'kspsim unreachable: ' + e; $('msg').className = 'bad'; });
}
document.addEventListener('click', function (e) {
  var b = e.target.closest('button'); if (!b || !S) return;
  var d = b.dataset;
  if (d.piscreen) act({ action: 'pi_screen', value: d.piscreen });
  else if (d.scenario) act({ action: 'scenario', value: d.scenario });
  else if (d.flag) act({ action: 'flag', name: d.flag, value: !S.game[d.flag] });
  else if (d.contract) act({ action: 'contract', id: d.contract, value: d.value });
  else if (d.skin !== undefined) act({ action: 'skin', value: d.skin });
  else if (d.remote) act({ action: 'remote', key: d.remote, value: d.value === undefined ? null : +d.value });
  else if (d.throttle !== undefined) act({ action: 'throttle', value: +d.throttle / 100 });
  else if (b.id === 'pause') act({ action: 'pause', value: !S.paused });
  else if (b.id === 'stage') act({ action: 'stage' });
  else if (b.id === 'target') act({ action: 'target', value: !S.target });
  else if (b.id === 'nodeset') act({ action: 'node', value: +$('nodedv').value, seconds: +$('nodet').value });
  else if (b.id === 'nodedel') act({ action: 'node', value: null });
});
$('warp').addEventListener('change', function () { act({ action: 'warp', value: +this.value }); });
$('scene').addEventListener('change', function () { act({ action: 'scene', value: this.value }); });
$('sasmode').addEventListener('change', function () { act({ action: 'sas_mode', value: this.value }); });
$('ship').addEventListener('change', function () { act({ action: 'ship', value: this.value }); });
$('throttle').addEventListener('change', function () { act({ action: 'throttle', value: this.value / 100 }); });
refresh(); setInterval(refresh, 1000);
</script>
</body>
</html>
"""
