"""Simulator state shared by the board link, the kRPC stand-in and the window: one lock, one clock."""
from __future__ import annotations

import logging
import math
import subprocess
import threading
import time

from . import facility, physics, ships
from .mechjeb import MechJebSim
from .scansat import ScansatSim

log = logging.getLogger("kspsim")

EDITOR_MODES = ("construction", "actions", "crew", "cargo")


def editor_step(mode: str, direction: int) -> str:
    """The editor mode a SAS (+1) / RCS (-1) press opens, as KSPSerialIO.Hmi's EditorPages.Step (style review S-030):
    three pages BUILD / ACTIONS / CREW & CARGO; KSP's CREW and CARGO screens are one page, entered on CREW."""
    page = {"actions": 1, "crew": 2, "cargo": 2}.get(mode, 0)
    return ("construction", "actions", "crew")[(page + direction) % 3]

SKINS = ("", "classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16")  # "" sends no skin field (as KSPSerialIO): the HMI's config decides
SCENES = ("flight", "space_center", "vab", "sph", "mission_control", "astronaut_complex",
          "research", "administration", "tracking_station", "closed")  # closed = KSP not running: kRPC ports closed, no telemetry

# Game state KSP reports back in VesselData.ActionGroups, bit = position (AGSAS .. AGAbort in the firmware);
# custom groups 1-10 follow at bits 6-15.
GAME_FLAGS = ("sas", "rcs", "lights", "gear", "brakes", "abort")
# Values the window can pin regardless of the flight model and of manual mode (caution / warning LED tests):
# g_force in g, stage_fuel and max_overheat in percent.
FORCEABLE = ("g_force", "stage_fuel", "max_overheat")
# kRPC VesselType, in its enum order (Vessel.Type; the HMI's VESSEL_TYPES)
VESSEL_TYPES = ("base", "debris", "lander", "plane", "probe", "relay", "rover", "ship", "station", "space_object",
                "unknown", "eva", "flag", "deployed_science_controller", "deployed_science_part", "dropped_part",
                "deployed_ground_part")
# The numpad scene remote's counts (KSPSerialIO.Hmi NumpadRemoteKeys, KSPHMIFlight.RemoteKeys), in report order
REMOTE_KEYS = ("steps", "side", "system", "vessel", "skin", "skins", "map", "focus", "real", "view")
# kRPC time warp: rails factor -> rate, physics factor -> rate (SpaceCenter.RailsWarpFactor / PhysicsWarpFactor)
RAILS_RATES = (1, 5, 10, 50, 100, 1000, 10000, 100000)
PHYSICS_RATES = (1, 2, 3, 4)
CAMERA_MODES = ("automatic", "free", "chase", "locked", "orbital", "iva", "map")  # kRPC CameraMode


class Simulator:
    def __init__(self, scenario: str = "orbit", warp: float = 1.0, tick: float = 0.05) -> None:
        self.lock = threading.RLock()
        self.vessel: physics.Vessel | None = None
        self.vessel_uid = 9  # object ids derive from it; a new vessel gets a new uid, as a switch in KSP does
        self.scene = "flight"
        self.skin = ""  # HMI look sent on the UDP context channel: "" = none (the HMI's [display] skin decides)
        # Editor ship served by the KSPHMI kRPC service in the VAB/SPH (ships.NAMES; "" = no service, as without
        # KSPSerialIO.Hmi.dll). Every change is a new revision, as the plugin's onEditorShipModified.
        self.ship = "kerbal_x"
        self.ship_revision = 1
        self.editor_mode = "construction"
        self.editor_group = "custom1"
        # The HMI's facility command (facility.py): on unless the control page turns it off (as HmiSceneCommands = 0 in
        # the plugin's config.xml); the launch site's vessel selection dialog open over the Space Center; an editor
        # craft with unsaved changes (the first SPACE CENTER press then answers "unsaved"); a stock popup open in the
        # editor (a launch then answers "busy dialog", as a pre-flight warning or the launch site's recover dialog).
        self.facility_commands = True
        self.launch_dialog = False
        self.editor_unsaved = False
        self.editor_dialog = False
        self._facility_last: tuple[object, int, str] | None = None
        # MechJeb behind KSPHMIFlight.MechJeb* (the HMI's MechJeb scene): the shared fixture's values, Set validation
        # and engage/disengage/timed launch actions (tools/kspsim/mechjeb.py).
        self.mechjeb = MechJebSim()
        # SCANsat behind KSPHMIFlight.Scansat* (the HMI's SCANSAT scene): the shared fixture's report, synthetic maps and
        # sites, the target actions (tools/kspsim/scansat.py).
        self.scansat = ScansatSim()
        self.warp = warp
        self.ut = 0.0
        # The HMI DOCKING scene (kspsim --docking): UT when the synthetic approach to "Demo Station" began, None = off.
        self.docking_since: float | None = None
        self.tick = tick
        self.board_driven = False       # True while ControlPackets arrive (the window's controls step aside)
        self.manual = physics.Controls()
        self.board_throttle = True      # False: the engine follows the window's throttle even with the board linked
        self.last_board = physics.Controls()  # what the board sent last, shown in the window as received
        self.manual_values: dict | None = None  # manual mode: physics frozen, these values reported as typed
        # What the game reports as active (ActionGroups), changed by the window (as keys in KSP would) or by the
        # board. Like KSPSerialIO, a board bit is applied as a level only when it differs from the bit the board
        # sent before (VControlsOld), so a toggle pressed in the game is kept until the board's bit changes.
        self.game = {f: False for f in GAME_FLAGS}
        self.game_groups = 0            # custom action groups, bit n = group n (1-10)
        # The HMI cockpit panel (kRPC Control properties without a board bit): which systems the simulated vessel
        # has (Parts lists) and their state, its parachutes (kRPC ParachuteState) and a NavBall speed mode set
        # over kRPC (None = the window's / flight model's value).
        self.fitted = {"ReactionWheels": True, "SolarPanels": True, "Antennas": True, "Lights": True,
                       "Legs": False, "Wheels": False, "Radiators": False, "CargoBays": False, "Intakes": False}
        self.panel = {"ReactionWheels": True, "SolarPanels": False, "Antennas": False, "Radiators": False,
                      "CargoBays": False, "Intakes": False, "StageLock": False}
        self.chutes = [0, 0]            # two parachutes, stowed
        self.speed_mode_set = None
        self.keyboard_axes = (0.0,) * 6  # KSPHMIFlight.SetAxes: pitch, yaw, roll, X, Y, Z (recorded, not flown)
        self._sas_mode = 1              # autopilot mode + 1 (1 stability assist .. 10 maneuver), sent while SAS is on
        self._sas_state = (False, 1)    # (SAS on, mode) last logged
        self._sas_since = 0.0           # UT of the last SAS change, for the "on target" log line
        self._sas_settled = True
        self._board_prev = physics.Controls()  # the plugin's VControlsOld
        self._board_seeded = False      # the plugin's StageSeeded: the first packet of a link only seeds the bits
        self.node: dict = {}            # a maneuver node on the flight model (set_node), under manual values
        self.forced: dict = {}          # FORCEABLE key -> pinned value (window overrides)
        self._last_board = 0.0
        self._ksp_check = (0.0, False)
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, name="Simulator", daemon=True)
        self.listeners: list = []       # callables(scene) told when the scene changes (the kRPC server)
        # The world around the vessel the scenarios set (tools/kspsim/scenarios.py) and the control page changes:
        self.scenario_name = scenario
        self.vessel_type = "ship"       # VESSEL_TYPES: "eva" makes the HMI show a kerbal on EVA
        self.crew: list[dict] = [dict(name="Jebediah Kerman", trait="Pilot", experience=8.0)]
        self.target_body = False        # the Mun targeted: ORBIT's target orbit, closest approach, encounters
        self.descent_report: str | None = None  # KSPHMIFlight.Descent text (None: not served, as an old plugin)
        self.map_fixture = "map_view_v1.txt"    # KSPHMIFlight.MapView: a shared fixture in hmi-cpp/tests/data
        self.remote = {k: 0 for k in REMOTE_KEYS}  # KSPHMIFlight.RemoteKeys counts (the control page presses them)
        self.paused = False             # KRPC.Paused; the clock stops (the Esc menu)
        self.camera_mode = 0            # CAMERA_MODES index (SpaceCenter.Camera.Mode; the HMI's map key)
        self.rails_warp = 0             # SpaceCenter.RailsWarpFactor / PhysicsWarpFactor (the HMI's , . / keys)
        self.physics_warp = 0
        self.career = dict(funds=1_234_567.0, science=842.5, reputation=356.0)  # career values (Tracking Station)
        self.fleet: list[dict] = []     # other vessels SpaceCenter.Vessels lists (scenarios.FLEET)
        self.server = None              # the KrpcServer, when one runs (contract events from the control page)
        self._timers: list = []         # (monotonic due, label, fn): scenario events (after())
        self.load(scenario)

    @property
    def sas_mode(self) -> int:
        return self._sas_mode

    @sas_mode.setter
    def sas_mode(self, mode: int) -> None:
        """Select the SAS mode (1 stability assist .. 10 maneuver, physics.SAS_MODES); the vessel slews to it
        while SAS is on."""
        mode = int(mode)
        if not 1 <= mode <= len(physics.SAS_MODES):
            raise ValueError("SAS mode must be 1-%d" % len(physics.SAS_MODES))
        with self.lock:
            self._sas_mode = mode

    def _update_autopilot(self) -> None:
        """Give the vessel this tick's SAS direction (None with SAS off) and log SAS changes."""
        v = self.vessel
        state = (self.game["sas"], self._sas_mode)
        if state != self._sas_state:
            if state[0]:
                log.info("SAS on, mode %s", physics.SAS_MODES[state[1] - 1])
            else:
                log.info("SAS off")
            self._sas_state = state
            self._sas_since, self._sas_settled = self.ut, False
        v.autopilot = v.sas_target(self._sas_mode, self.reported()) if state[0] else None
        if state[0] and self._sas_mode > 1 and v.autopilot == physics.HOLD and not self._sas_settled:
            log.info("SAS %s: no direction (no target, node or speed), holding the attitude",
                     physics.SAS_MODES[self._sas_mode - 1])
            self._sas_settled = True

    def _after_step(self, was_steered: bool) -> None:
        v = self.vessel
        if v.steered and not was_steered:
            log.info("attitude: vessel steered (SAS or stick), launch guidance off, thrust along the nose")
        if (self.game["sas"] and not self._sas_settled and isinstance(v.autopilot, tuple)
                and v.sas_error < 1.0):
            log.info("SAS %s: on target (%.2f deg) after %.1f s, attitude pitch %.1f heading %.1f roll %.1f",
                     physics.SAS_MODES[self._sas_mode - 1], v.sas_error, self.ut - self._sas_since, *v.attitude())
            self._sas_settled = True

    # -- control from the window --------------------------------------------------------------------
    def load(self, scenario: str) -> None:
        with self.lock:
            self.vessel = physics.scenario(scenario)
            self.vessel_uid += 1
            if not self.board_driven:
                self.vessel.apply_controls(physics.Controls(**vars(self.manual)))
        log.info("scenario %s (vessel uid %d)", scenario, self.vessel_uid)

    def set_orbit(self, apoapsis: float, periapsis: float, inclination: float, true_anomaly: float) -> None:
        """Move the current vessel (same vessel, no switch) onto a new orbit; ValueError explains a bad request."""
        with self.lock:
            physics.set_orbit(self.vessel, apoapsis, periapsis, inclination, true_anomaly)
        log.info("orbit set: Ap %.1f km, Pe %.1f km, inc %.2f deg, true anomaly %.0f deg",
                 apoapsis / 1e3, periapsis / 1e3, inclination, true_anomaly)

    def set_vessel(self, name: str | None = None, stage_fuel: float | None = None) -> None:
        with self.lock:
            if name:
                self.vessel.name = name
            if stage_fuel is not None:
                f = max(0.0, min(100.0, stage_fuel)) / 100
                self.vessel.liquid_fuel = physics.LIQUID_FUEL * f
                self.vessel.oxidizer = physics.OXIDIZER * f

    def set_node(self, prograde: float | None, seconds: float = 300.0, normal: float = 0.0,
                 radial: float = 0.0) -> None:
        """Create or replace the maneuver node, `seconds` from now (a fixed UT: it counts down as in KSP), with
        its delta-v in m/s along KSP's node axes; prograde None deletes it."""
        with self.lock:
            had = bool(self.node)
            if prograde is None:
                self.node = {}
            else:
                self.node = dict(prograde=float(prograde), normal=float(normal), radial=float(radial),
                                 ut=self.ut + float(seconds))
        if prograde is None:
            log.info("maneuver node deleted" if had else "maneuver node: none")
        else:
            log.info("maneuver node %s: prograde %.1f normal %.1f radial %.1f m/s, in %.0f s",
                     "updated" if had else "created", prograde, normal, radial, seconds)

    def node_preview(self) -> dict | None:
        """The node as reported, with the orbit it results in (window line), or None."""
        with self.lock:
            r = self.reported()
            if not r["node_enabled"]:
                return None
            ap, pe, e, _a = physics.extremes(*physics.maneuver_state(r))
            return dict(dv=r["node_dv"], time=r["node_time"], apoapsis=ap, periapsis=pe, eccentricity=e)

    # -- manual values --------------------------------------------------------------------------------
    def reported(self) -> dict:
        """The values the board and the HMI receive: typed ones in manual mode, else the flight model's, plus the
        game state (action_groups, the VesselData bit field) and the window's forced values on top of both."""
        with self.lock:
            values = self.vessel.report()
            if self.node:
                n = self.node
                dv = math.sqrt(n["prograde"] ** 2 + n["normal"] ** 2 + n["radial"] ** 2)
                v = values["orbital_speed"] or 1.0
                vs = values["vertical_speed"]
                vh = math.sqrt(max(0.0, v * v - vs * vs))
                # NavBall burn vector (up, north, east): prograde along the velocity, radial out perpendicular to
                # it in the up/east plane, normal to the south (the window's planar orbits have northward
                # anti-normal, as TransformDirection)
                values.update(node_enabled=1.0, node_prograde=n["prograde"], node_normal=n["normal"],
                              node_radial=n["radial"], node_dv=dv, node_remaining=dv, node_time=n["ut"] - self.ut,
                              burn_up=(n["prograde"] * vs + n["radial"] * vh) / v, burn_north=-n["normal"],
                              burn_east=(n["prograde"] * vh - n["radial"] * vs) / v)
            if self.target_body:
                values["target_enabled"] = 1.0
            if self.manual_values is not None:
                values.update(self.manual_values)
            values["stage_fuel"] = 100.0 * self.vessel.liquid_fuel / physics.LIQUID_FUEL
            values["max_overheat"] = int(self.vessel.heat * 100)
            values.update(self.forced)
            values["action_groups"] = self.action_groups()
            values["sas_mode"] = self.sas_mode
            return values

    # -- game state (what KSP reports as active) ------------------------------------------------------
    def action_groups(self) -> int:
        """VesselData.ActionGroups: bits 0-5 SAS RCS Light Gear Brakes Abort, bits 6-15 custom groups 1-10."""
        with self.lock:
            bits = sum(1 << i for i, f in enumerate(GAME_FLAGS) if self.game[f])
            return bits | ((self.game_groups >> 1) & 0x3FF) << 6

    def set_game(self, **flags) -> None:
        """Change the game state directly, as a key press in KSP would (T for SAS, R for RCS ...)."""
        with self.lock:
            for k, v in flags.items():
                if k not in self.game:
                    raise ValueError("unknown game flag %r" % k)
                self.game[k] = bool(v)

    def set_game_group(self, n: int, on: bool) -> None:
        if not 1 <= n <= 10:
            raise ValueError("action group must be 1-10")
        with self.lock:
            self.game_groups = self.game_groups | 1 << n if on else self.game_groups & ~(1 << n)

    def set_forced(self, key: str, value: float | None) -> None:
        """Pin a reported value (None releases it); wins over the flight model and manual mode."""
        if key not in FORCEABLE:
            raise ValueError("cannot force %r" % key)
        with self.lock:
            if value is None:
                self.forced.pop(key, None)
            else:
                self.forced[key] = value

    def _apply_levels(self, c: physics.Controls, prev: physics.Controls) -> None:
        """KSPSerialIO 0.19.3.14: a change of the SAS / RCS bit is a button press and toggles the game state; the
        other bits set the game state to their level when they changed since the last packet."""
        for f in GAME_FLAGS:
            if getattr(c, f) != getattr(prev, f):
                self.game[f] = (not self.game[f]) if f in ("sas", "rcs") else getattr(c, f)
        for n in range(1, 11):
            if (c.groups ^ prev.groups) >> n & 1:
                self.game_groups = self.game_groups | 1 << n if c.groups >> n & 1 else self.game_groups & ~(1 << n)

    def set_manual_mode(self, on: bool) -> None:
        """Manual mode starts from the current values, so only what is changed differs."""
        with self.lock:
            if on and self.manual_values is None:
                self.manual_values = {k: v for k, v in self.vessel.report().items() if k != "name"}
            elif not on:
                self.manual_values = None
        log.info("manual values %s", "on (physics frozen)" if on else "off")

    def set_manual_values(self, **values) -> None:
        with self.lock:
            if self.manual_values is None:
                raise ValueError("manual mode is off")
            situation = values.get("situation")
            if situation is not None and situation not in physics.SITUATIONS:
                raise ValueError("situation must be one of " + ", ".join(physics.SITUATIONS))
            unknown = set(values) - {k for k, *_ in physics.REPORTED_FIELDS} - {"situation"}
            if unknown:
                raise ValueError("unknown value(s): " + ", ".join(sorted(unknown)))
            self.manual_values.update(values)

    def facility_command(self, text: str, peer: object = None) -> str | None:
        """Answer one ``KSPHMI/1 GO`` datagram as KSPSerialIO's HmiContext does (None: no reply at all) and carry the
        action out on the simulated scene: a building opens its scene (the launch pad / runway only their vessel
        selection dialog), SPACE CENTER leaves a dialog, the editor or the Tracking Station, and launch (from the VAB
        / SPH with a craft that has parts) puts the simulated ship on the pad in flight (no runway in the physics:
        the SPH launches to the pad too)."""
        go = facility.parse(text)
        if go is None:
            return None
        scene = None
        with self.lock:
            last = self._facility_last
            if last is not None and last[1] == go.nonce:  # as the plugin: the nonce alone (new socket, same request)
                return last[2]
            status, reason, scene = self._facility_act(go)
            answer = facility.reply(go.nonce, status, reason)
            self._facility_last = (peer, go.nonce, answer)
        if scene:
            self.set_scene(scene)
        log.info("facility command %s%s: %s", go.target, " (confirm)" if go.confirm else "", answer)
        return answer

    def _facility_act(self, go: facility.Request) -> tuple[str, str, str | None]:
        """(status, reason, the scene to switch to or None), under the lock."""
        if not self.facility_commands:
            return "disabled", "", None
        if not go.known:
            return "invalid", "", None
        action, reason = facility.plan(self.scene, self.launch_dialog, go.target)
        if action == "Refuse":
            return "refused", reason, None
        if action == "Here":
            return "ok", "here", None
        if action == "OpenBuilding":
            if go.target in ("launchpad", "runway"):
                self.launch_dialog = True
                return "ok", "", None
            return "ok", "", go.target
        if action == "CloseLaunchDialog":
            self.launch_dialog = False
            return "ok", "", None
        if action == "Launch":
            status, reason = facility.launch_check(self.ship != "empty", self.editor_dialog, True, go.confirm)
            if status != "ok":
                return status, reason, None
            self.editor_unsaved = False  # the stock launch saves the craft first
            self.load("pad")
            self.map_fixture = "map_view_pad_v1.txt"  # as the "pad" scenario
            return "ok", "", "flight"
        if action == "LeaveEditor" and self.editor_unsaved and not go.confirm:
            return "unsaved", "", None
        self.editor_unsaved = False
        return "ok", "", "space_center"

    def set_scene(self, scene: str) -> None:
        assert scene in SCENES
        with self.lock:
            self.scene = scene
            self._board_seeded = False
            if scene != "space_center":
                self.launch_dialog = False
        for f in self.listeners:
            f(scene)
        log.info("scene %s", scene)

    def set_time_warp(self, rails: int | None = None, physics: int | None = None) -> None:
        """kRPC's warp setters: a rails factor (0-7) or a physics factor (0-3); the clock runs that many times faster
        than the base rate. Setting one clears the other, as in KSP."""
        with self.lock:
            if rails is not None:
                self.rails_warp, self.physics_warp = max(0, min(len(RAILS_RATES) - 1, int(rails))), 0
            elif physics is not None:
                self.physics_warp, self.rails_warp = max(0, min(len(PHYSICS_RATES) - 1, int(physics))), 0
            rate = RAILS_RATES[self.rails_warp] if self.rails_warp else PHYSICS_RATES[self.physics_warp]
            self.warp = float(rate)
        log.info("time warp %dx", rate)

    def set_paused(self, paused: bool) -> None:
        with self.lock:
            self.paused = bool(paused)
        log.info("game %s", "paused" if paused else "running")

    def press_remote(self, key: str, value: int | None = None) -> None:
        """A numpad remote key, as KSPSerialIO.Hmi counts it: steps +1/-1 (* and /), skin = N (numpad 1-5, also
        counts skins), the others +1. The HMI acts on the change between samples."""
        if key not in REMOTE_KEYS:
            raise ValueError("unknown remote key %r (one of %s)" % (key, ", ".join(REMOTE_KEYS)))
        with self.lock:
            if key == "steps":
                self.remote["steps"] += -1 if value is not None and value < 0 else 1
            elif key == "skin":
                if not 1 <= int(value or 0) <= 5:
                    raise ValueError("skin must be 1-5")
                self.remote["skin"] = int(value)
                self.remote["skins"] += 1
            else:
                self.remote[key] += 1
        log.info("remote key %s%s", key, "" if value is None else " %s" % value)

    def remote_report(self) -> str:
        with self.lock:
            return "v1 " + " ".join("%s=%d" % (k, self.remote[k]) for k in REMOTE_KEYS)

    def after(self, seconds: float, label: str, fn) -> None:
        """Run fn() on the clock thread `seconds` of wall time from now (scenario events: a contract completing)."""
        with self.lock:
            self._timers.append((time.monotonic() + seconds, label, fn))
        log.info("event in %.0f s: %s", seconds, label)

    def pending_events(self) -> list[tuple[float, str]]:
        now = time.monotonic()
        with self.lock:
            return sorted((max(0.0, due - now), label) for due, label, _ in self._timers)

    def clear_events(self) -> None:
        with self.lock:
            self._timers = []

    def _run_timers(self) -> None:
        now = time.monotonic()
        with self.lock:
            due = [t for t in self._timers if t[0] <= now]
            self._timers = [t for t in self._timers if t[0] > now]
        for _, label, fn in due:
            log.info("event: %s", label)
            try:
                fn()
            except Exception:  # noqa: BLE001 - one bad event never stops the clock
                log.exception("event %s failed", label)

    def set_ship(self, name: str) -> None:
        """Put a sample ship in the editor (ships.NAMES), or "" to answer as if KSPSerialIO.Hmi.dll were missing."""
        ships.ship(name)  # raises for an unknown name
        with self.lock:
            self.ship = name
            self.ship_revision += 1
        log.info("editor ship %s (revision %d)", name or "none: no KSPHMI service", self.ship_revision)

    def set_editor_mode(self, mode: str) -> None:
        if mode not in EDITOR_MODES:
            raise ValueError("unknown editor mode: " + mode)
        with self.lock:
            if self.editor_mode != mode:
                self.editor_mode = mode
                self.ship_revision += 1
        log.info("editor mode %s", mode)

    def editor_press(self, button: str) -> None:
        """KSPHMI.Press from the HMI keyboard: in the VAB, SAS steps to the next editor screen and RCS to the
        previous one, like a board press in KSPSerialIO.Hmi (the SPH ignores it)."""
        if button not in ("SAS", "RCS"):
            raise ValueError("button must be SAS or RCS")
        with self.lock:
            if self.scene == "vab":
                direction = 1 if button == "SAS" else -1
                self.set_editor_mode(editor_step(self.editor_mode, direction))

    def set_editor_group(self, group: str) -> None:
        valid = ("stage", "gear", "lights", "brakes", "abort", "sas", "rcs") + tuple("custom%d" % n for n in range(1,11))
        if group not in valid:
            raise ValueError("unknown editor group: " + group)
        with self.lock:
            if self.editor_group != group:
                self.editor_group = group
                self.ship_revision += 1

    def ship_report(self) -> str:
        """What KSPHMI.ShipReport() answers now ("" when the sample has no ship)."""
        with self.lock:
            sample = ships.ship(self.ship)
            return ships.report_text(self.ship_revision, ships.editor_sample(sample, self.editor_mode, self.editor_group)) if sample else ""

    def set_skin(self, skin: str) -> None:
        """Ask the Raspberry Pi HMI for a look ("classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"), or "" to leave it to its config."""
        assert skin in SKINS
        with self.lock:
            changed, self.skin = skin != self.skin, skin
        if changed:
            log.info("HMI skin %s", skin or "from the HMI config")

    def set_manual(self, **changes) -> None:
        with self.lock:
            for k, v in changes.items():
                setattr(self.manual, k, v)
                if k in self.game and not self.board_driven:  # the window's switch acts on the game at once
                    self.game[k] = bool(v)
            if self.vessel and not self.board_driven:
                self.vessel.apply_controls(physics.Controls(**vars(self.manual)))
            elif self.vessel and not self.board_throttle:  # board linked, engine on the window's throttle
                self.vessel.apply_controls(physics.Controls(**{**vars(self.last_board), "throttle": self.manual.throttle}))

    # -- used by the links --------------------------------------------------------------------------
    def board_controls(self, c: physics.Controls) -> None:
        with self.lock:
            self._last_board = time.monotonic()
            self.board_driven = True
            self.last_board = c
            if self.scene in ("vab", "sph"):
                if self._board_seeded:
                    for field, direction in (("rcs", -1), ("sas", 1)):
                        if getattr(c, field) != getattr(self._board_prev, field):
                            self.set_editor_mode(editor_step(self.editor_mode, direction))
                self._board_seeded = True
                self._board_prev = c
                return
            if self._board_seeded:
                self._apply_levels(c, self._board_prev)
            self._board_seeded = True
            self._board_prev = c
            if not self.board_throttle:
                c = physics.Controls(**{**vars(c), "throttle": self.manual.throttle})
            if self.vessel:
                self.vessel.apply_controls(c)

    def board_linked(self) -> None:
        """A new link (handshake): like the plugin, the next packet only seeds the toggle bits."""
        with self.lock:
            self._board_seeded = False

    def vessel_for_board(self) -> physics.Vessel | None:
        with self.lock:
            return self.vessel if self.scene in ("flight", "vab", "sph") else None

    def ksp_running(self) -> bool:
        """KSP owns the serial port when it runs; checked at most every 5 s (tasklist is slow)."""
        t, running = self._ksp_check
        if time.monotonic() - t > 5:
            try:
                out = subprocess.run(["tasklist"], capture_output=True, text=True, timeout=10).stdout
                running = "KSP_x64.exe" in out
            except (OSError, subprocess.SubprocessError):
                running = False
            self._ksp_check = (time.monotonic(), running)
        return running

    # -- clock ------------------------------------------------------------------------------------------
    def start(self) -> None:
        self._thread.start()

    def stop(self) -> None:
        self._stop.set()
        self._thread.join(timeout=2)

    def _run(self) -> None:
        last = time.monotonic()
        while not self._stop.wait(self.tick):
            now = time.monotonic()
            dt = (now - last) * self.warp
            last = now
            self._run_timers()
            with self.lock:
                if self.board_driven and now - self._last_board > 3:  # board gone: the window drives again
                    self.board_driven = False
                    if self.vessel:
                        self.vessel.apply_controls(physics.Controls(**vars(self.manual)))
                if self.scene == "closed" or self.paused:
                    continue
                self.ut += dt
                if self.vessel and self.manual_values is None:  # on rails outside flight too, as in KSP
                    self.step_vessel(dt)

    def step_vessel(self, dt: float) -> None:
        """One tick of the flight model with this tick's SAS direction (the clock thread; tests call it)."""
        with self.lock:
            self._update_autopilot()
            was = self.vessel.steered
            self.vessel.step(dt)
            self._after_step(was)
