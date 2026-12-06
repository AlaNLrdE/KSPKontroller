"""The HMI's facility command on the scene context port (KSPSerialIO 0.19.34.0 HmiSceneCommand; docs/hmi.rst
"Facility commands"): request ``KSPHMI/1 GO <nonce> <target>[ confirm]``, reply ``KSPHMI/1 GO <nonce> <status>[
<reason>]``. Parsing, reply text and the decision table mirror the plugin's; both are tested against
hmi-cpp/tests/data/facility_command_v1.txt; the launch target (0.19.36.0) against
tools/plugin-shipreport-tests/launch_command_v1.txt. The simulator carries the actions out on its own scene."""
from __future__ import annotations

PREFIX = "KSPHMI/1 GO "
TARGETS = ("space_center", "vab", "sph", "launchpad", "runway", "tracking_station", "mission_control",
           "astronaut_complex", "research", "administration", "launch")
DIALOGS = ("mission_control", "astronaut_complex", "research", "administration")


class Request:
    def __init__(self, nonce: int, target: str, confirm: bool, known: bool) -> None:
        self.nonce, self.target, self.confirm, self.known = nonce, target, confirm, known


def parse(text: str) -> Request | None:
    """A GO request, or None for anything else (the plugin then sends no reply at all)."""
    if text is None or len(text) > 128 or not text.startswith(PREFIX):
        return None
    f = text[len(PREFIX):].split(" ")
    if not 2 <= len(f) <= 3 or not 1 <= len(f[0]) <= 10 or not all("0" <= c <= "9" for c in f[0]):
        return None
    nonce = int(f[0])
    if nonce > 0xFFFFFFFF:
        return None
    if len(f) == 3 and f[2] != "confirm":
        return Request(nonce, f[1], False, False)
    return Request(nonce, f[1], len(f) == 3, f[1] in TARGETS)


def reply(nonce: int, status: str, reason: str = "") -> str:
    s = "%s%d %s" % (PREFIX, nonce, status)
    return s + " " + reason if reason else s


def plan(place: str, launch_dialog: bool, target: str) -> tuple[str, str]:
    """(action, reason) as HmiSceneCommand.Plan: Refuse, Here, OpenBuilding, CloseDialog, CloseLaunchDialog,
    LeaveEditor, LeaveTrackingStation or Launch."""
    if target == "launch":  # the editor's Launch button: VAB to the launch pad, SPH to the runway; nowhere else
        return ("Launch", "") if place in ("vab", "sph") else ("Refuse", "not_in_editor")
    if place == "space_center":
        if launch_dialog:
            return ("CloseLaunchDialog", "") if target == "space_center" else ("Refuse", "launch_dialog")
        return ("Here", "") if target == "space_center" else ("OpenBuilding", "")
    if place in DIALOGS:
        if target == place:
            return "Here", ""
        return ("CloseDialog", "") if target == "space_center" else ("Refuse", "facility_open")
    if place in ("vab", "sph"):
        if target == place:
            return "Here", ""
        return ("LeaveEditor", "") if target == "space_center" else ("Refuse", "leave_the_editor_first")
    if place == "tracking_station":
        if target == place:
            return "Here", ""
        return ("LeaveTrackingStation", "") if target == "space_center" else ("Refuse", "leave_the_tracking_station_first")
    return "Refuse", "scene"


def launch_check(has_parts: bool, dialog: bool, button_usable: bool, confirm: bool) -> tuple[str, str]:
    """(status, reason) as HmiSceneCommand.LaunchCheck: "ok" means the editor's Launch button is pressed."""
    if not has_parts:
        return "refused", "empty_craft"
    if dialog:
        return "busy", "dialog"
    if not button_usable:
        return "busy", "locked"
    if not confirm:
        return "refused", "confirm_required"
    return "ok", ""
