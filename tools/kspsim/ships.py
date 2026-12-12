"""Sample editor ships for the KSPHMI kRPC service (KSPSerialIO.Hmi.dll's ship report), text format version 1.

``report_text`` writes exactly what the plugin's ShipReportFormat writes (KSPSerialIO/KSPSerialIO.Hmi): the test
compares both with hmi-cpp/tests/data/ship_report_v1.txt, which the Pi's parser reads too.
"""
from __future__ import annotations

import math

VERSION = 1
# kspsim's ship choices: "" = no KSPHMI service at all (KSPSerialIO.Hmi.dll or kRPC missing: the Pi keeps its cards)
NAMES = ("", "kerbal_x", "checked", "grounded", "pending", "heavy", "empty")
# Pre-launch checks in the plugin's order (plugin 0.19.40.0+, docs/hmi.rst "Pre-launch checklist")
CHECKS = ("control", "crew", "power", "chute", "antenna", "staging", "fuel")
LIMITS = ("parts", "mass", "height", "width", "cost")


def escape(text: str) -> str:
    """Percent-encode every UTF-8 byte outside A-Z a-z 0-9 . _ ~ - (spaces, '=', ',' and '%' included)."""
    plain = set(b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._~-")
    return "".join(chr(b) if b in plain else "%%%02X" % b for b in text.encode("utf-8"))


def number(v, decimals: int) -> str:
    if v is None or not math.isfinite(v):
        return "nan"
    s = "%.*f" % (decimals, v)
    return s[1:] if s.startswith("-") and float(s) == 0 else s


def report_text(revision: int, ship: dict) -> str:
    """The whole ShipReport() answer for one revision."""
    lines = ["v=%d rev=%d facility=%s name=%s sit=%s" % (VERSION, revision, escape(ship["facility"]),
                                                          escape(ship["name"]), escape(ship["situation"]))]
    summary = "mass=%s dry=%s cost=%s" % (number(ship["mass"], 2), number(ship["dry"], 2), number(ship["cost"], 0))
    if ship.get("funds") is not None:
        summary += " funds=%s" % number(ship["funds"], 0)
    summary += " parts=%d crew=%d seats=%d size=%s,%s engines=%d" % (
        ship["parts"], ship["crew"], ship["seats"], number(ship["height"], 1), number(ship["width"], 1), ship["engines"])
    lines.append(summary)
    if "checks" in ship:  # chk=key:level[:reason],... (plugin 0.19.40.0+)
        lines.append("chk=" + ",".join(":".join(c for c in check if c) for check in ship["checks"]))
    if "limits" in ship:  # lim=key:used/limit,... (-1 = none; career and science games only)
        def figure(key, v):
            decimals = 2 if key == "mass" else 1 if key in ("height", "width") else 0
            return "-1" if v is None or v < 0 else number(v, decimals)
        lines.append("lim=" + ",".join("%s:%s/%s" % (key, figure(key, used), figure(key, limit))
                                         for key, used, limit in ship["limits"]))
    if "editor_mode" in ship:
        lines.append("editor=%s,%s" % (escape(ship["editor_mode"]), escape(ship.get("selected_group", ""))))
        for a in ship.get("actions", []):
            lines.append("ac=" + ",".join(escape(v) for v in a))
        for part_id, part, seat, name, role, level in ship.get("manifest", []):
            lines.append("seat=%s,%s,%d,%s,%s,%d" % (escape(part_id), escape(part), seat, escape(name), escape(role), level))
        for key, part, slots, mass, mass_cap, volume, volume_cap in ship.get("inventories", []):
            lines.append("inv=%s,%s,%d,%s,%s,%s,%s" % (escape(key), escape(part), slots, number(mass, 6),
                number(mass_cap, 6), number(volume, 3), number(volume_cap, 3)))
        for key, slot, name, quantity, mass, volume in ship.get("cargo", []):
            lines.append("cargo=%s,%d,%s,%d,%s,%s" % (escape(key), slot, escape(name), quantity, number(mass, 6), number(volume, 3)))
    if ship.get("pending"):
        lines.append("dv=pending")
    else:
        for st in ship["stages"]:
            fields = [str(st["stage"]), number(st["dv"], 0), number(st["vac"], 0), number(st["twr"], 2),
                      number(st["burn"], 0)]
            fields += ["%s:%d" % (escape(kind), n) for kind, n in st["events"]]
            lines.append("st=" + ",".join(fields))
        for st in ship["stages"]:
            for kind, title, count in st.get("items", []):
                lines.append("sp=%d,%s,%s,%d" % (st["stage"], escape(kind), escape(title), count))
        if ship["stages"]:  # Kerbin sea-level delta-v per stage (plugin 0.19.4.1+); the samples are kerbin_asl
            lines.append("kasl=" + ",".join("%d:%s" % (st["stage"], number(st.get("kasl", st["dv"]), 0))
                                            for st in ship["stages"]))
    return "\n".join(lines) + "\n"


def _kerbal_x() -> dict:
    return dict(facility="vab", name="Kerbal X", situation="kerbin_asl", mass=18.4, dry=6.1, cost=23400, funds=41200,
                parts=42, crew=1, seats=3, height=11.2, width=3.8, engines=5, stages=[
                    dict(stage=2, dv=1720, vac=1960, twr=1.63, burn=48, events=[("engines", 3), ("clamps", 1)]),
                    dict(stage=1, dv=1890, vac=2010, twr=1.41, burn=71, events=[("engines", 1), ("decouplers", 1)]),
                    dict(stage=0, dv=1210, vac=1340, twr=0.62, burn=52,
                         events=[("engines", 1), ("decouplers", 1), ("chutes", 1)])])


def _checked() -> dict:
    """Kerbal X as plugin 0.19.40.0 reports it: one warning (no generator), one failure (a decoupler faces the wrong
    way), within every limit of an upgraded VAB and pad (hmi-cpp/tests/data/ship_report_checklist.txt)."""
    return dict(_kerbal_x(), checks=[("control", "ok", ""), ("crew", "ok", ""), ("power", "warn", "no_generator"),
                                     ("chute", "ok", ""), ("antenna", "ok", ""), ("staging", "bad", "decoupler_facing"),
                                     ("fuel", "ok", "")],
                limits=[("parts", 42, 255), ("mass", 18.4, 140), ("height", 11.2, 70), ("width", 3.8, 43),
                        ("cost", 23400, 41200)])


def _grounded() -> dict:
    """A crewed lander in a level-1 VAB that fails or warns on every check and is over every limit: no probe core
    and no pilot, no power, no chute, no antenna, staging mistakes and fuel that cannot reach its engine."""
    return dict(facility="vab", name="Grounded Lander", situation="kerbin_asl", mass=24.6, dry=9.8, cost=52800,
                funds=31000, parts=46, crew=0, seats=2, height=22.5, width=10.4, engines=4,
                checks=[("control", "bad", "no_control"), ("crew", "warn", "no_crew"), ("power", "warn", "no_charge"),
                        ("chute", "warn", "chute_engine_stage"), ("antenna", "warn", "no_antenna"),
                        ("staging", "bad", "decoupler_facing"), ("fuel", "warn", "unreachable")],
                limits=[("parts", 46, 30), ("mass", 24.6, 18), ("height", 22.5, 20), ("width", 10.4, 9),
                        ("cost", 52800, 31000)],
                stages=[dict(stage=2, dv=980, vac=1150, twr=1.12, burn=64, events=[("engines", 3), ("clamps", 2)]),
                        dict(stage=1, dv=1340, vac=1610, twr=0.71, burn=88, events=[("engines", 1), ("decouplers", 1)]),
                        dict(stage=0, dv=0, vac=0, twr=0, burn=0, events=[("decouplers", 1), ("chutes", 1)])])


def ship(name: str) -> dict | None:
    """A sample ship by name (see NAMES); None for "" (no service)."""
    if name == "kerbal_x":  # reaches Minmus but is 330 m/s short of a Mun landing; plugin before 0.19.40.0 (no checks)
        return _kerbal_x()
    if name == "checked":  # the same ship with the pre-launch checklist: one warning, one failure, within limits
        return _checked()
    if name == "grounded":  # every check fails or warns and every limit is over (a level-1 VAB)
        return _grounded()
    if name == "pending":  # just modified: KSP has not finished its delta-v calculation
        return dict(_kerbal_x(), pending=True, stages=[])
    if name == "heavy":  # sandbox (no funds), launch TWR below 1: it cannot leave the pad
        return dict(facility="vab", name="Heavy Lifter", situation="kerbin_asl", mass=96.2, dry=31.5, cost=84200,
                    funds=None, parts=118, crew=3, seats=3, height=24.6, width=7.5, engines=9, stages=[
                        dict(stage=3, dv=2150, vac=2480, twr=0.74, burn=95, events=[("engines", 7), ("clamps", 4)]),
                        dict(stage=2, dv=1980, vac=2120, twr=0.95, burn=120, events=[("engines", 1), ("decouplers", 6)]),
                        dict(stage=1, dv=1630, vac=1700, twr=0.58, burn=140, events=[("engines", 1), ("decouplers", 1)]),
                        dict(stage=0, dv=0, vac=0, twr=0, burn=0, events=[("decouplers", 1), ("chutes", 3)])])
    if name == "empty":  # New in the editor: no parts, KSP never computes delta-v (the Pi shows EMPTY CRAFT)
        return dict(facility="vab", name="Untitled Space Craft", situation="kerbin_asl", mass=0, dry=0, cost=0,
                    funds=41200, parts=0, crew=0, seats=0, height=0, width=0, engines=0, pending=True, stages=[])
    if name == "":
        return None
    raise ValueError("unknown sample ship %r (choose from %s)" % (name, ", ".join(n or '""' for n in NAMES)))


def editor_sample(sample: dict, mode: str = "construction", selected: str = "custom1") -> dict:
    """Sample editor details shared by simulator UI, serial navigation and kRPC."""
    sample = dict(sample, editor_mode=mode, selected_group=selected)
    populated = sample["parts"] > 0
    sample["actions"] = [("custom1", "Communotron 16", "Toggle antenna")] if populated else []
    sample["manifest"] = [("1", "Mk1-3 Pod", i, "Valentina Kerman" if i < sample["crew"] else "",
        "Pilot" if i < sample["crew"] else "", 1 if i < sample["crew"] else 0) for i in range(sample["seats"])]
    sample["inventories"] = [("1:0", "Mk1-3 Pod", 3, .022, .05, 84, 120)] if populated else []
    sample["cargo"] = [("1:0", 0, "Repair kit", 2, .010, 20), ("1:0", 1, "EVA cylinder", 1, .012, 64)] if populated else []
    sample["stages"] = [dict(st, items=[(kind, {"engines":"Engine", "clamps":"Launch clamp", "decouplers":"Decoupler",
        "chutes":"Parachute", "fairings":"Fairing"}.get(kind,kind), count) for kind,count in st["events"]]) for st in sample["stages"]]
    return sample
