"""A simulated MechJeb behind KSPHMIFlight.MechJeb* (KSPSerialIO.Hmi.dll's reflection bridge, docs/hmi.rst
"MechJeb scene"): report format v1, starting from the shared fixture hmi-cpp/tests/data/mechjeb_report_v1.txt,
with the plugin's MechJebSet validation and MechJebAction effects. Thread safe: kRPC connections and the window
call it from their own threads."""
from __future__ import annotations

import math
import os
import threading
import urllib.parse

FIXTURE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "hmi-cpp", "tests", "data",
                       "mechjeb_report_v1.txt")

# Values only MechJeb itself changes (MechJebSet answers "read only").
READ_ONLY = {"ascent.enabled", "ascent.status", "ascent.t_minus", "ascent.classic.auto_turn_start_altitude",
             "node.enabled", "node.state", "node.count", "node.next_in", "node.next_dv", "node.burn_time",
             "maneuver.time_refs", "maneuver.error", "landing.enabled", "landing.status", "landing.target_set",
             "rendezvous.enabled", "rendezvous.status", "docking.enabled", "docking.status", "target.name",
             "target.distance", "target.speed", "translatron.mode", "translatron.active_speed", "spaceplane.enabled",
             "spaceplane.status", "spaceplane.runway_name", "airplane.enabled", "rendezvous.planner_error",
             "rendezvous.same_soi", "rendezvous.target_pe", "rendezvous.target_ap", "rendezvous.orbit_pe",
             "rendezvous.orbit_ap", "rendezvous.relative_inclination", "rendezvous.closest_approach_in",
             "rendezvous.closest_approach_separation"}
# Reported only while armed (MechJeb's TimedLaunch): absent from the fixture, inserted after ascent.status.
T_MINUS, T_MINUS_AFTER = "ascent.t_minus", "ascent.status"
# 0/1 settings: anything else is an invalid value.
FLAGS = {"ascent.classic.auto", "ascent.force_roll", "ascent.limit_aoa", "ascent.limit_qa",
         "ascent.corrective_steering", "ascent.autostage", "ascent.autodeploy_solar_panels",
         "ascent.autodeploy_antennas", "ascent.skip_circularization", "thrust.limit_q", "thrust.limit_overheat",
         "thrust.limit_acceleration", "thrust.limit_throttle", "thrust.limit_min_throttle", "thrust.smooth_throttle",
         "thrust.prevent_flameout", "thrust.prevent_unstable_ignition", "thrust.differential_throttle",
         "staging.hot_staging", "staging.drop_solids", "staging.autostaging_once", "node.autowarp", "rendezvous.autowarp",
         "node.rcs_only",
         "node.kill_roll", "landing.deploy_gears", "landing.deploy_chutes", "landing.rcs_adjustment",
         "docking.force_roll", "docking.override_safe_distance", "docking.override_target_size", "translatron.kill_h",
         "spaceplane.brake_on_landing", "airplane.heading_hold", "airplane.altitude_hold", "airplane.vspeed_hold",
         "airplane.speed_hold", "airplane.roll_hold", "smartass.force_roll", "smartass.auto_disable"}
# Whole numbers with their allowed range.
INTEGERS = {"ascent.path": (0, 2), "ascent.last_stage": (0, 99), "staging.autostage_limit": (0, 99),
            "maneuver.operation": (0, 7), "maneuver.time_ref": (0, 13), "landing.limit_gears_stage": (0, 99),
            "landing.limit_chutes_stage": (0, 99), "spaceplane.runway": (0, 1), "smartass.target": (0, 22)}
# Ranges the plugin's own objects check (MechJebHmi), else "invalid value".
RANGES = {"landing.target_lat": (-90, 90), "landing.target_lon": (-180, 180)}
# One MechJeb member behind two keys: both rendezvous windows' Auto-warp is the node executor's (core.Node.Autowarp).
ALIASES = {"rendezvous.autowarp": "node.autowarp", "node.autowarp": "rendezvous.autowarp"}
# The Rendezvous Planner's buttons (MechJebModuleRendezvousGuidance) and its messages (MechJebFormat.Rendezvous*).
RENDEZVOUS_PLANNER = ("rendezvous.align_planes", "rendezvous.establish_orbit", "rendezvous.hohmann",
                      "rendezvous.match_velocities", "rendezvous.get_closer", "rendezvous.remove_nodes")
NO_TARGET = "Select a target to rendezvous with."
OTHER_SOI = "Rendezvous target must be in the same sphere of influence."
# (next node in s, its delta-v in m/s) after each planner button, plausible for the fixture's orbits.
PLANNER_NODES = {"rendezvous.align_planes": (1210.0, 14.6), "rendezvous.establish_orbit": (30.0, 98.3),
                 "rendezvous.hohmann": (845.0, 61.2), "rendezvous.match_velocities": (1520.5, 18.4),
                 "rendezvous.get_closer": (0.0, 4.2)}
RUNWAYS = ("KSC Runway 09", "Island Airfield 09")
ACTIONS = ("ascent.engage", "ascent.disengage", "ascent.launch_rendezvous", "ascent.launch_target_plane",
           "ascent.abort_timed_launch", "all.disengage",
           "node.execute_one", "node.execute_all", "node.abort",
           "maneuver.create", "maneuver.replace", "maneuver.remove_all",
           "landing.land_target", "landing.land_somewhere", "landing.stop", "landing.target_ksc",
           "rendezvous.engage", "rendezvous.disengage") + RENDEZVOUS_PLANNER + (
           "docking.engage", "docking.disengage",
           "translatron.off", "translatron.keep_orbital", "translatron.keep_surface", "translatron.keep_vertical",
           "translatron.direct", "translatron.exec", "translatron.panic",
           "spaceplane.autoland", "spaceplane.off", "airplane.engage", "airplane.disengage")
# The plugin's allowed time references per Maneuver Planner operation (MechJeb 2.15.3's TimeSelectors).
TIME_REFS = ("2,3,4,1", "2,3,4,1", "2,3,4,1", "2,3,1", "5,6,11,10,1", "7,8,13,12", "0", "9,1")
TRANSLATRON = ("translatron.off", "translatron.keep_orbital", "translatron.keep_surface", "translatron.keep_vertical",
               "translatron.direct")
STATES = ("ok", "missing", "nocore")


def fixture_values() -> tuple[str, dict]:
    """(version, ordered values) of the shared fixture, values decoded."""
    with open(FIXTURE, encoding="utf-8") as f:
        lines = f.read().replace("\r\n", "\n").split("\n")
    head = dict(w.split("=", 1) for w in lines[0].split() if "=" in w)
    values = {}
    for line in lines[1:]:
        if "=" in line:
            key, value = line.split("=", 1)
            values[key] = urllib.parse.unquote(value)
    return head.get("version", ""), values


def number_text(value: float) -> str:
    """As the plugin writes numbers: invariant culture, shortest round trip, integers without ".0"."""
    if value == int(value) and abs(value) < 1e15:
        return str(int(value))
    return repr(value)


class MechJebSim:
    def __init__(self) -> None:
        self.lock = threading.Lock()
        self.version, self.values = fixture_values()
        self.order = list(self.values)  # the plugin's key order, kept when keys come and go
        self.state = "ok"  # ok, missing (MechJeb not installed) or nocore (no MechJeb part on the vessel)
        self.revision = 42
        self.t_minus: str | None = None  # ascent.t_minus while a timed launch is armed, else omitted
        self.calls: list[tuple[str, ...]] = []  # every Set / Action, for tests and the log

    def set_state(self, state: str) -> None:
        assert state in STATES, state
        with self.lock:
            if state != self.state:
                self.state = state
                self.revision += 1

    def report(self) -> str:
        with self.lock:
            if self.state == "missing":
                return "v=1 rev=%d mj=missing\n" % self.revision
            head = "v=1 rev=%d mj=%s version=%s\n" % (self.revision, self.state, self.version)
            if self.state != "ok":
                return head
            items = []
            for k in self.order:
                if k not in self.values:
                    continue
                v = self.values[k]
                items.append((k, v))
                if k == T_MINUS_AFTER and self.t_minus is not None:
                    items.append((T_MINUS, self.t_minus))
            return head + "".join("%s=%s\n" % (k, urllib.parse.quote(v, safe=".-_")) for k, v in items)

    def set(self, key: str, value: str) -> str:
        """KSPHMIFlight.MechJebSet: ok, unknown key, read only, invalid value or unavailable."""
        with self.lock:
            self.calls.append(("set", key, value))
            if self.state != "ok":
                return "unavailable"
            if key in READ_ONLY:
                return "read only"
            if key not in self.values:
                return "unknown key"
            try:
                number = float(value)
            except ValueError:
                return "invalid value"
            if not math.isfinite(number):
                return "invalid value"
            if key in FLAGS and number not in (0, 1):
                return "invalid value"
            if key in INTEGERS:
                low, high = INTEGERS[key]
                if number != int(number) or not low <= number <= high:
                    return "invalid value"
            if key in RANGES and not RANGES[key][0] <= number <= RANGES[key][1]:
                return "invalid value"
            v = self.values
            if key == "maneuver.time_ref" and number_text(number) not in v["maneuver.time_refs"].split(","):
                return "invalid value"  # not offered by the current operation
            before = dict(v)
            v[key] = number_text(number)
            if key in ALIASES:
                v[ALIASES[key]] = v[key]
            if key == "maneuver.operation":
                v["maneuver.time_refs"] = TIME_REFS[int(number)]
                v["maneuver.time_ref"] = TIME_REFS[int(number)].split(",")[0]
            elif key == "spaceplane.runway":
                v["spaceplane.runway_name"] = RUNWAYS[int(number)]
            elif key in ("landing.target_lat", "landing.target_lon"):
                v["landing.target_set"] = "1"
            if v != before:
                self.revision += 1
            return "ok"

    def action(self, action: str) -> str:
        """KSPHMIFlight.MechJebAction: engaging, disengaging and timed launches change ascent.enabled/status."""
        with self.lock:
            self.calls.append(("action", action))
            if self.state != "ok":
                return "unavailable"
            if action not in ACTIONS:
                return "unknown key"
            v = self.values
            if action == "ascent.engage":
                v["ascent.enabled"], v["ascent.status"] = "1", "Awaiting liftoff"
            elif action in ("ascent.disengage", "all.disengage"):
                v["ascent.enabled"], v["ascent.status"], self.t_minus = "0", "Off", None
            elif action in ("ascent.launch_rendezvous", "ascent.launch_target_plane"):
                v["ascent.enabled"], self.t_minus = "1", "30"
                v["ascent.status"] = "Launching to rendezvous" if action.endswith("rendezvous") else \
                    "Launching to target plane"
            elif action == "ascent.abort_timed_launch":
                self.t_minus, v["ascent.status"] = None, "Timed launch aborted"
            else:
                reply = self._phase2(action)
                if reply != "ok":
                    return reply
            if action == "all.disengage":
                self._phase2_stop_all()
            self.revision += 1
            return "ok"

    def _phase2(self, action: str) -> str:
        """The phase 2 actions (lock held): the same effects the plugin's MechJebActions have on the report."""
        v = self.values
        nodes = int(v["node.count"])
        if action in ("node.execute_one", "node.execute_all"):
            if nodes == 0:
                return "unavailable"
            v["node.enabled"], v["node.state"] = "1", "0"
        elif action == "node.abort":
            v["node.enabled"], v["node.state"] = "0", "3"
        elif action in ("maneuver.create", "maneuver.replace"):
            if action == "maneuver.create" or nodes == 0:
                nodes += 1
            v["node.count"], v["maneuver.error"] = str(nodes), ""
            v.setdefault("node.next_in", "754.2")
            v.setdefault("node.next_dv", "212.4")
            v.setdefault("node.burn_time", "24s")
        elif action == "maneuver.remove_all":
            v["node.count"] = "0"
            for k in ("node.next_in", "node.next_dv", "node.burn_time"):
                v.pop(k, None)
        elif action in ("landing.land_target", "landing.land_somewhere"):
            if action == "landing.land_target" and v["landing.target_set"] != "1":
                return "unavailable"
            v["landing.enabled"], v["landing.status"] = "1", "Coasting toward deceleration burn"
        elif action == "landing.stop":
            v["landing.enabled"], v["landing.status"] = "0", ""
        elif action == "landing.target_ksc":
            v["landing.target_set"], v["landing.target_lat"], v["landing.target_lon"] = "1", "-0.0972", "-74.5577"
        elif action in ("rendezvous.engage", "docking.engage"):
            if "target.name" not in v:
                return "unavailable"
            kind = action.split(".")[0]
            v[kind + ".enabled"] = "1"
            v[kind + ".status"] = "Planning to match planes" if kind == "rendezvous" else "Moving to docking start"
        elif action in RENDEZVOUS_PLANNER:
            return self._planner(action)
        elif action in ("rendezvous.disengage", "docking.disengage"):
            kind = action.split(".")[0]
            v[kind + ".enabled"], v[kind + ".status"] = "0", ""
        elif action in TRANSLATRON:
            v["translatron.mode"] = str(TRANSLATRON.index(action))
        elif action == "translatron.exec":
            v["translatron.active_speed"] = v["translatron.speed"]
        elif action == "translatron.panic":
            v["translatron.mode"] = "3"
        elif action == "spaceplane.autoland":
            v["spaceplane.enabled"], v["spaceplane.status"] = "1", "Proceeding to the initial approach point"
        elif action == "spaceplane.off":
            v["spaceplane.enabled"], v["spaceplane.status"] = "0", ""
        elif action == "airplane.engage":
            v["airplane.enabled"] = "1"
        elif action == "airplane.disengage":
            v["airplane.enabled"] = "0"
        return "ok"

    def _planner(self, action: str) -> str:
        """A Rendezvous Planner button (lock held): MechJeb's preconditions and messages, then the nodes it places
        (every button but Remove ALL nodes first removes all nodes; Establish new orbit places two when it raises the
        apoapsis or lowers the periapsis to the phasing altitude, else one)."""
        v = self.values
        why = NO_TARGET if "target.name" not in v else OTHER_SOI if v.get("rendezvous.same_soi") != "1" else ""
        if why:
            if v.get("rendezvous.planner_error") != why:
                v["rendezvous.planner_error"] = why
                self.revision += 1  # the refusal is in the report, like the plugin's
            return "unavailable"
        v["rendezvous.planner_error"] = ""
        for k in ("node.next_in", "node.next_dv", "node.burn_time"):
            v.pop(k, None)
        nodes = 0
        if action != "rendezvous.remove_nodes":
            nodes = 1
            if action == "rendezvous.establish_orbit":
                radius = float(v["rendezvous.phasing_altitude"])
                if float(v["rendezvous.orbit_ap"]) < radius or float(v["rendezvous.orbit_pe"]) > radius:
                    nodes = 2
            next_in, dv = PLANNER_NODES[action]
            v["node.next_in"], v["node.next_dv"] = number_text(next_in), number_text(dv)
            v["node.burn_time"] = "%ds" % max(1, round(dv / 4.5))
        v["node.count"] = str(nodes)
        return "ok"

    def _phase2_stop_all(self) -> None:
        for action in ("node.abort", "landing.stop", "rendezvous.disengage", "docking.disengage", "translatron.off",
                       "spaceplane.off", "airplane.disengage"):
            self._phase2(action)
        self.values["smartass.target"] = "0"
