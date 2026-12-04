"""Ready-made situations for the HMI, selectable at runtime (``--scenario``, the window, the web control page).

A scenario resets the simulated world (vessel, scene, maneuver node, target, crew, the KSPHMIFlight fixtures and the
contract states) and then sets up one situation, so the Pi / Mac / web HMI against kspsim reaches every scene and
feature. Everything served is synthetic or a shared fixture (hmi-cpp/tests/data), never the game's own data.

Other parts of kspsim plug in their own scenarios through the registry::

    from kspsim import scenarios

    def docking(sim):
        sim.load("orbit")                    # the flight model's vessel
        ...                                  # whatever the DOCKING scene needs

    scenarios.register("docking", "Docking approach", docking, group="flight",
                       hmi_scene="docking", description="target vessel 200 m ahead, docking port selected")

Hooks reserved for parallel work: ``docking`` (DOCKING scene) and ``cameras`` (CAMERAS scene) are not defined here;
their modules register them (see ``HOOKS``).
"""
from __future__ import annotations

import logging
import math
from dataclasses import dataclass, field
from typing import Callable

from . import physics, terrain

log = logging.getLogger("kspsim.scenarios")

# hmi-cpp's flight scenes (cockpitinput.hpp FlightScene): the scenario's hmi_scene is only a hint for the operator
# (the HMI picks its own scene; the control page's remote keys step through them).
HMI_SCENES = ("instruments", "cockpit", "mechjeb", "orbit", "vessel", "contracts", "map")
HOOKS = ("docking", "cameras")  # scenario names other modules register (parallel agents)

# The Tracking Station's other vessels (SpaceCenter.Vessels besides the active one): synthetic names.
FLEET = (
    dict(name="Kerbin Relay 1", type="relay", situation="orbiting", crew=0, body="Kerbin", ap=2_863_330.0, pe=2_863_330.0),
    dict(name="Mun Station", type="station", situation="orbiting", crew=3, body="Mun", ap=52_000.0, pe=48_000.0),
    dict(name="Minmus Lander", type="lander", situation="landed", crew=2, body="Minmus", ap=0.0, pe=-60_000.0),
    dict(name="Debris (Kerbal X)", type="debris", situation="sub_orbital", crew=0, body="Kerbin", ap=72_000.0,
         pe=-420_000.0),
    dict(name="Jool Probe", type="probe", situation="escaping", crew=0, body="Kerbin", ap=-1.0, pe=95_000.0),
    dict(name="KSC Flag", type="flag", situation="landed", crew=0, body="Kerbin", ap=0.0, pe=-600_000.0),
)


@dataclass
class Scenario:
    name: str
    title: str
    apply: Callable
    group: str = "flight"            # flight, facility or event (the control page's sections)
    hmi_scene: str = ""              # the HMI flight scene that shows it best (a hint)
    description: str = ""
    events: list = field(default_factory=list)  # labels of the timed events it schedules


REGISTRY: dict[str, Scenario] = {}


def register(name: str, title: str, apply: Callable, group: str = "flight", hmi_scene: str = "",
             description: str = "", events=()) -> Scenario:
    """Add (or replace) a scenario; ``apply(sim)`` runs after the world is reset (see reset())."""
    REGISTRY[name] = Scenario(name, title, apply, group, hmi_scene, description, list(events))
    return REGISTRY[name]


def names() -> list[str]:
    return list(REGISTRY)


def reset(sim) -> None:
    """The world every scenario starts from: flight, no node, no target, a ship with Jebediah aboard, fixtures as
    the plugin's tests, all contracts active again, no pending events, 1x warp, running."""
    sim.clear_events()
    with sim.lock:
        sim.vessel_type = "ship"
        sim.crew = [dict(name="Jebediah Kerman", trait="Pilot", experience=8.0)]
        sim.target_body = False
        sim.descent_report = None
        sim.map_fixture = "map_view_v1.txt"
        sim.fleet = [dict(v) for v in FLEET]
        sim.manual_values = None
        sim.forced = {}
        sim.node = {}
        sim.paused = False
        sim.camera_mode = 0
    sim.set_time_warp(rails=0)
    sim.set_manual(throttle=0.0)
    server = sim.server
    if server is not None:
        server.contracts_finished = {}
        server.contracts_ut_shift = 0.0
        server.descent_report = None


def apply(sim, name: str) -> Scenario:
    """Reset the world and set up scenario `name` (ValueError names the known ones)."""
    if name not in REGISTRY:
        raise ValueError("unknown scenario %r (one of %s)" % (name, ", ".join(REGISTRY)))
    s = REGISTRY[name]
    reset(sim)
    s.apply(sim)
    with sim.lock:
        sim.scenario_name = name
    log.info("scenario %s: %s", name, s.title)
    return s


# ---------------------------------------------------------------------------------------------- helpers
def _flight(sim, physics_scenario: str) -> None:
    sim.load(physics_scenario)
    sim.set_scene("flight")


def descent_text(sim) -> str:
    """A live KSPHMIFlight.Descent report for the simulated vessel (format v1, DescentReport): the shared fixture's
    fields with the vessel's speeds, height and ground point, and the synthetic terrain's signature so the DESCENT
    map's tiles (KSPHMIFlight.TerrainTile, terrain.py) belong to it."""
    from .krpcserver import descent_fixture
    r = sim.reported()
    v = sim.vessel
    if r["situation"] in ("landed", "splashed", "pre_launch") or r["periapsis"] > 0:
        return "v1 none"
    lon = math.degrees(math.atan2(v.y, v.x) - physics.OMEGA * sim.ut)
    lon = (lon + 180) % 360 - 180
    ground = max(0.0, terrain.synthetic_height(0.0, lon))
    down = max(1.0, -r["vertical_speed"])
    radar = max(0.0, r["altitude"] - ground)
    impact = (lon + min(20.0, radar / 6000.0) + 180) % 360 - 180
    u = -r["vertical_speed"]  # downward speed (negative while still rising)
    fall = (-u + math.sqrt(u * u + 2 * physics.G0 * radar)) / physics.G0  # vacuum fall: a hint, not the plugin's path
    words = {"in": "%.1f" % fall, "lat": "0", "lon": "%.2f" % impact,
             "ground": "%.1f" % max(0.0, terrain.synthetic_height(0.0, impact)), "speed": "%.1f" % r["surface_speed"],
             "down": "%.1f" % down, "radar": "%.0f" % radar, "elevation": "%.0f" % ground,
             "terrain": "%08x" % terrain.SIGNATURE, "biome": "Grasslands", "mass": "%.0f" % r["mass"],
             "thrust": "%.0f" % r["available_thrust"]}
    out = []
    for w in descent_fixture().split():
        k, eq, _ = w.partition("=")
        out.append("%s=%s" % (k, words[k]) if eq and k in words else w)
    return " ".join(out)


def _mun_node(sim, dv: float = 841.0) -> None:
    """A prograde node that sends a 100 km circular orbit into the Mun's sphere (searched over one orbit)."""
    from .krpcserver import path_events
    period = 2 * math.pi * math.sqrt((physics.RADIUS + 100_000) ** 3 / physics.MU)
    best = None
    for k in range(48):
        seconds = 120 + period * k / 48
        with sim.lock:
            sim.node = dict(prograde=dv, normal=0.0, radial=0.0, ut=sim.ut + seconds)
            r = sim.reported()
        pos, vel = physics.maneuver_state(r)
        events = path_events(sim.ut + seconds, pos, vel, samples=150)
        if "soi" in events:
            best = seconds
            break
    sim.set_node(dv, best if best is not None else 600.0)


# ---------------------------------------------------------------------------------------------- scenarios
def _pad(sim):
    _flight(sim, "pad")
    sim.map_fixture = "map_view_pad_v1.txt"


def _ascent(sim):
    _flight(sim, "pad")
    sim.map_fixture = "map_view_pad_v1.txt"
    sim.set_manual(throttle=1.0)  # full throttle: the launch guidance flies it to orbit


def _orbit(sim):
    _flight(sim, "orbit")


def _mun_transfer(sim):
    sim.load("orbit")
    with sim.lock:
        physics.set_orbit(sim.vessel, 100_000, 100_000, 0.0, 0.0)
        sim.vessel.name = "Mun Lander"
    sim.set_scene("flight")
    sim.target_body = True
    _mun_node(sim)


def _descent(sim):
    _flight(sim, "suborbital")
    sim.map_fixture = "map_view_suborbital_v1.txt"
    sim.descent_report = lambda: descent_text(sim)


def _eva(sim):
    _flight(sim, "pad")
    with sim.lock:
        sim.vessel.name = "Valentina Kerman"
        sim.vessel_type = "eva"
        sim.crew = [dict(name="Valentina Kerman", trait="Pilot", experience=16.0)]


def _contracts(sim):
    _flight(sim, "orbit")
    server = sim.server
    if server is None:
        return
    sim.after(8, "contract 2101 completed", lambda: server.finish_contract("2101", "completed"))
    sim.after(16, "contract 2103 failed", lambda: server.finish_contract("2103", "failed"))


def _facility(scene: str, ship: str = ""):
    def apply_(sim):
        sim.load("pad")
        if ship:
            sim.set_ship(ship)
        sim.set_scene(scene)
    return apply_


register("pad", "On the launch pad", _pad, hmi_scene="instruments",
         description="Kerbal X on the pad, engines off (the pad's MAP VIEW fixture)")
register("ascent", "Ascent", _ascent, hmi_scene="cockpit",
         description="Kerbal X at full throttle off the pad; the launch guidance pitches over to orbit")
register("orbit", "Low Kerbin orbit", _orbit, hmi_scene="orbit", description="80 x 250 km orbit, no node")
register("mun_transfer", "Mun transfer", _mun_transfer, hmi_scene="orbit",
         description="100 km orbit, the Mun targeted, a prograde node (~841 m/s) with a Mun encounter")
register("descent", "Descent and landing", _descent, hmi_scene="map",
         description="suborbital fall over synthetic terrain: live KSPHMIFlight.Descent report and terrain tiles")
register("eva", "Kerbal on EVA", _eva, hmi_scene="instruments", description="Valentina on EVA next to the pad")
register("contracts", "Contracts completing and failing", _contracts, hmi_scene="contracts",
         description="orbit; contract 2101 completes after 8 s, 2103 fails after 16 s (the HMI's popups)",
         events=("contract 2101 completed", "contract 2103 failed"))
register("suborbital", "Suborbital hop", lambda sim: _flight(sim, "suborbital"), hmi_scene="orbit",
         description="falling back from a 120 km apoapsis, no descent report (the HMI's own conic)")
register("escape", "Escape trajectory", lambda sim: _flight(sim, "escape"), hmi_scene="orbit",
         description="hyperbolic departure from Kerbin")
register("space_center", "Space Center", _facility("space_center"), group="facility")
register("vab", "Vehicle Assembly Building", _facility("vab", "kerbal_x"), group="facility",
         description="the Kerbal X sample in the editor (KSPHMI.ShipReport)")
register("tracking_station", "Tracking Station", _facility("tracking_station"), group="facility",
         description="six synthetic vessels around Kerbin, the Mun and Minmus; career funds/science/reputation")
register("astronaut_complex", "Astronaut Complex", _facility("astronaut_complex"), group="facility")
