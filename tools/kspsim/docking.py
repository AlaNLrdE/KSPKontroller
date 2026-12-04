"""A synthetic docking approach for the HMI's DOCKING scene (kspsim --docking).

The same approach as hmi-cpp's demo_docking() (src/docking.cpp): a docking port 60 m ahead of the vessel's own
port, closing over 90 % of each `cycle`-second loop with lateral offsets, pitch / yaw and roll errors that shrink,
then docked. Everything is expressed as kRPC reports it to the HMI: in the own port's ReferenceFrame (x to the port's
right, y out of the port, z out of its bottom). `t` is seconds of the approach clock; the loop starts a third of the
way in, mid approach. Keep the two copies in step (the HMI's test compares the C++ one with the scene's readouts).
"""
from __future__ import annotations

import math

PORT_TITLE = "Clamp-O-Tron Docking Port"
STATION = "Demo Station"


def _position(k: float, approach: float):
    s = max(0.0, 1 - k / approach)
    lateral = s ** 1.4
    return (2.4 * lateral * math.cos(.09 * k), 60 * s ** 1.6, -(1.5 * lateral * math.sin(.07 * k) + .3 * s))


def approach(t: float, cycle: float = 150.0) -> dict:
    """The state at approach clock `t`: docked, and when not docked position, velocity, facing and bottom."""
    span = max(10.0, cycle * .9)
    tau = math.fmod(t + cycle / 3, cycle)
    if tau < 0:
        tau += cycle
    if tau >= span:
        return {"docked": True}
    h = .05
    before, after = _position(tau - h, span), _position(tau + h, span)
    s = 1 - tau / span
    deg = math.pi / 180
    yaw, pitch = 7 * s * math.cos(.05 * tau) * deg, -5 * s * math.sin(.06 * tau + .5) * deg
    roll = 25 * s ** 1.2 * deg
    return {
        "docked": False,
        "position": _position(tau, span),
        "velocity": tuple((a - b) / (2 * h) for a, b in zip(after, before)),
        "facing": (-math.sin(yaw) * math.cos(pitch), -math.cos(yaw) * math.cos(pitch), math.sin(pitch)),
        "bottom": (-math.sin(roll), 0.0, math.cos(roll)),
    }
