"""Tests of the simulator, no board needed: ``./ci test_sim``.

The kRPC test runs the stock krpc 0.7 Python client against the stand-in server on free local ports, over the
procedures the C++ HMI reads; ./ci test_hmi --sim runs the HMI itself against the simulator.
"""
import math
import os
import re
import sys
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path[:0] = [os.path.dirname(HERE)]

from kspsim import arduino, physics, vesselmodel  # noqa: E402
from kspsim.sim import Simulator  # noqa: E402


def krpc_client(test):
    """The stock krpc Python client (tools/requirements.txt, in build/venv), or skip the test. tools/ is on sys.path
    and tools/krpc/ (the server settings template) is a directory without __init__.py, so without the real package
    ``import krpc`` succeeds as an empty namespace package: check for connect() instead of trusting the import."""
    try:
        import krpc
    except ImportError:
        krpc = None
    if not hasattr(krpc, "connect"):
        test.skipTest("needs the krpc client (pip install -r tools/requirements.txt, or ./ci test_sim)")
    return krpc


class VesselModelTest(unittest.TestCase):
    """The 3D model format v1: kspsim's writer agrees with the plugin's contract fixture, and the Kerbal X demo
    model (tools/vessel_model_fixture.py) is current, complete and keyed by content."""

    def test_fnv64(self):
        self.assertEqual(vesselmodel.fnv64(b""), "cbf29ce484222325")
        self.assertEqual(vesselmodel.fnv64(b"a"), "af63dc4c8601ec8c")

    def test_contract_fixture_round_trip(self):
        b = vesselmodel.fixture("vessel_model_v1.txt")  # written by the plugin's VesselModelFormat
        self.assertEqual(b.missing(), [])
        self.assertEqual(len(b.instances()), 18)
        for text in b.meshes.values():
            self.assertEqual(vesselmodel.mesh_text_quantized(*vesselmodel.parse_mesh_quantized(text))[1], text)
        # The manifest from its own parsed values, through kspsim's writer.
        tris = {k: int(vesselmodel.header(t)["tris"]) for k, t in b.meshes.items()}
        rebuilt = vesselmodel.manifest(12, 18, [(p, k, [v / 10000.0 for v in m[:9]] + [v / 1000.0 for v in m[9:]],
                                                 [(t, 0xC04020 if t == "-" else 0xFFFFFF) for t in mats])
                                                for p, k, m, mats in b.instances()], tris)
        self.assertEqual(rebuilt, b.manifest)

    def test_contract_textures(self):
        # VesselModelTests.cs TestTexture(16, 16, stripes)
        b = vesselmodel.fixture("vessel_model_v1.txt")
        for stripes in (True, False):
            rgb = bytearray()
            for y in range(16):
                for x in range(16):
                    dark = (y // 4) % 2 == 1 and x < 8 if stripes else ((x // 4) + (y // 4)) % 2 == 0
                    rgb += bytes((30, 30, 30) if stripes and dark else (235, 235, 235) if stripes else
                                 (220, 110, 30) if dark else (245, 240, 230))
            key, text = vesselmodel.texture_text(16, 16, bytes(rgb))
            self.assertEqual(b.textures.get(key), text)

    def test_kerbal_x_demo_model(self):
        sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
        import vessel_model_fixture
        with open(os.path.join(vesselmodel.FIXTURES, "vessel_model_kerbal_x_v1.txt"), encoding="ascii") as f:
            self.assertEqual(f.read(), vessel_model_fixture.build(), "rerun tools/vessel_model_fixture.py")
        b = vesselmodel.fixture()
        self.assertEqual(b.missing(), [])
        self.assertTrue(b.manifest.startswith("v=1 rev=1 parts=64 "))
        self.assertLess(len(b.meshes), len(b.instances()))  # symmetric parts share meshes


class KeplerTest(unittest.TestCase):
    def test_propagate_returns_after_one_period_and_conserves_energy(self):
        v = physics.scenario("orbit")
        el = v.elements()
        x, y, vx, vy = physics.propagate(v.x, v.y, v.vx, v.vy, el.period)
        self.assertLess(math.hypot(x - v.x, y - v.y), 1.0)
        for dt in (100.0, -100.0, 5000.0):
            x, y, vx, vy = physics.propagate(v.x, v.y, v.vx, v.vy, dt)
            self.assertAlmostEqual(physics.elements(x, y, vx, vy).a, el.a, delta=1)
        r0, v0 = (v.x, 0.0, v.y), (v.vx, 30.0, v.vy)  # 3D: energy and extremes kept
        r, w = physics.propagate3(r0, v0, 777)
        self.assertAlmostEqual(physics.extremes(r, w)[3], physics.extremes(r0, v0)[3], delta=1)
        e = physics.scenario("escape")  # hyperbolic: still propagates, energy kept
        x, y, vx, vy = physics.propagate(e.x, e.y, e.vx, e.vy, 3000)
        self.assertAlmostEqual(physics.elements(x, y, vx, vy).a, e.elements().a, delta=abs(e.elements().a) * 1e-6)


class WireTest(unittest.TestCase):
    def test_sizes_match_the_firmware(self):
        self.assertEqual(arduino.VESSEL_DATA.size, 214)
        self.assertEqual(arduino.CONTROL.size, 25)

    def test_frames_survive_garbage(self):
        p = arduino.FrameParser()
        data = b"\x00\xBE" + arduino.frame(b"\x00\x03\x01\x04") + b"\xBE\xEF\x03\x01\x02\x03\x99" + arduino.frame(b"\x65" * 25)
        out = p.feed(data[:7]) + p.feed(data[7:])
        self.assertEqual(out, [b"\x00\x03\x01\x04", b"\x65" * 25])
        self.assertEqual(p.bad, 1)

    def test_vessel_data_fields(self):
        v = physics.scenario("orbit")
        v.controls = physics.Controls(sas=True, rcs=True, groups=1 << 1 | 1 << 10)
        raw = arduino.encode_vessel(v, 0.2)
        self.assertEqual(len(raw), 214)
        f = dict(zip(arduino.VESSEL_FIELDS, arduino.VESSEL_DATA.unpack(raw)))
        self.assertEqual(f["id"], 1)
        self.assertAlmostEqual(f["AP"], 250_000, delta=1)
        self.assertAlmostEqual(f["PE"], 80_000, delta=1)
        self.assertEqual(f["SOINumber"], 130)
        self.assertEqual(f["ActionGroups"], 1 | 2 | 1 << 6 | 1 << 15)  # SAS, RCS, AG1, AG10

    def test_vessel_data_never_breaks_on_escape(self):
        raw = arduino.encode_vessel(physics.scenario("escape"), 0.2)  # inf times, negative Ap
        f = dict(zip(arduino.VESSEL_FIELDS, arduino.VESSEL_DATA.unpack(raw)))
        self.assertEqual(f["TAp"], 0)
        self.assertTrue(all(math.isfinite(x) for x in f.values()))

    def test_control_bits(self):
        raw = arduino.CONTROL.pack(101, 1 << 7 | 1 << 0, 0, 1 << 3, 0, 0, 100, -200, 300, 0, 0, 0, 0, 750, 0)
        c = arduino.decode_controls(raw)
        self.assertTrue(c.sas and c.stage)
        self.assertFalse(c.rcs)
        self.assertEqual(c.groups, 8)
        self.assertAlmostEqual(c.throttle, 0.75)
        self.assertAlmostEqual(c.roll, -0.2)


class PhysicsTest(unittest.TestCase):
    def test_coasting_orbit_keeps_its_shape(self):
        v = physics.scenario("orbit")
        before = v.elements()
        t = 0.0
        while t < before.period:
            v.step(5.0)
            t += 5.0
        after = v.elements()
        self.assertAlmostEqual(after.apoapsis, before.apoapsis, delta=50)
        self.assertAlmostEqual(after.periapsis, before.periapsis, delta=50)

    def test_launch_leaves_the_pad_and_gains_altitude(self):
        v = physics.scenario("pad")
        v.apply_controls(physics.Controls(throttle=1.0))
        for _ in range(120):
            v.step(1.0)
        self.assertFalse(v.landed)
        self.assertGreater(v.altitude, 10_000)
        self.assertLess(v.liquid_fuel, physics.LIQUID_FUEL)

    def test_low_throttle_stays_on_the_pad(self):
        v = physics.scenario("pad")
        v.apply_controls(physics.Controls(throttle=0.18))
        v.step(10.0)
        self.assertTrue(v.landed)
        self.assertEqual(v.situation(), "pre_launch")

    def test_suborbital_falls_and_lands(self):
        v = physics.scenario("suborbital")
        for _ in range(2000):
            v.step(2.0)
            if v.landed:
                break
        self.assertTrue(v.landed)
        self.assertEqual(v.situation(), "landed")

    def test_set_orbit(self):
        v = physics.scenario("pad")
        physics.set_orbit(v, 500_000, 100_000, 12.0, 90)
        el = v.elements()
        self.assertAlmostEqual(el.apoapsis, 500_000, delta=1)
        self.assertAlmostEqual(el.periapsis, 100_000, delta=1)
        self.assertAlmostEqual(math.degrees(el.nu), 90, places=6)
        self.assertFalse(v.landed)
        self.assertEqual(v.situation(), "orbiting")
        for ap, pe, nu in ((100_000, 200_000, 0), (100_000, -700_000, 180), (70_000, -300_000, 0)):
            with self.assertRaises(ValueError):  # Ap below Pe, Pe below the centre, a point under the surface
                physics.set_orbit(v, ap, pe, 0.0, nu)

    def test_stage_on_rising_edge_only(self):
        v = physics.scenario("pad")
        for level in (True, True, False, True):
            v.apply_controls(physics.Controls(stage=level))
        self.assertEqual(v.stage, physics.STAGES - 3)


class SimulatorTest(unittest.TestCase):
    def test_board_throttle_can_be_ignored(self):
        sim = Simulator("orbit")
        board = physics.Controls(throttle=0.19, rcs=True, sas=True)
        sim.board_controls(board)
        self.assertAlmostEqual(sim.vessel.controls.throttle, 0.19)
        sim.board_throttle = False
        sim.set_manual(throttle=0.0)
        self.assertEqual(sim.vessel.controls.throttle, 0.0)  # engine off at once
        self.assertTrue(sim.vessel.controls.rcs and sim.vessel.controls.sas)  # the rest still from the board
        sim.board_controls(board)
        self.assertEqual(sim.vessel.controls.throttle, 0.0)
        sim.set_manual(throttle=0.5)
        self.assertAlmostEqual(sim.vessel.controls.throttle, 0.5)
        self.assertAlmostEqual(sim.last_board.throttle, 0.19)


class ManualValuesTest(unittest.TestCase):
    def test_manual_values_reach_the_board_packet_and_freeze_the_physics(self):
        sim = Simulator("orbit")
        sim.start()
        try:
            sim.set_manual_mode(True)
            with sim.lock:
                x0 = sim.vessel.x
            sim.set_manual_values(vertical_speed=123.0, apoapsis=1_234_000.0, time_to_apoapsis=float("inf"),
                                  situation="flying")
            time.sleep(0.3)
            with sim.lock:
                self.assertEqual(sim.vessel.x, x0)  # frozen
            r = sim.reported()
            self.assertEqual((r["vertical_speed"], r["situation"]), (123.0, "flying"))
            f = dict(zip(arduino.VESSEL_FIELDS, arduino.VESSEL_DATA.unpack(arduino.encode_vessel(sim.vessel, 0.2, r))))
            self.assertAlmostEqual(f["VVI"], 123.0, places=3)
            self.assertAlmostEqual(f["AP"], 1_234_000.0, delta=1)
            self.assertEqual(f["TAp"], 0)  # inf is never put on the wire
            with self.assertRaises(ValueError):
                sim.set_manual_values(situation="hovering")
            with self.assertRaises(ValueError):
                sim.set_manual_values(warp_drive=1.0)
            sim.set_manual_mode(False)
            self.assertNotEqual(sim.reported()["vertical_speed"], 123.0)
        finally:
            sim.stop()


def _fields(sim):
    return arduino.unpack_vessel(arduino.encode_vessel(sim.vessel, 0.2, sim.reported()))


def _press(sim, flag):
    """The firmware's SAS / RCS button: each press flips the bit the board sends, and it stays there."""
    sim.board_controls(physics.Controls(**{**vars(sim.last_board), flag: not getattr(sim.last_board, flag)}))


class GameStateTest(unittest.TestCase):
    def test_game_state_reaches_vessel_data(self):
        sim = Simulator("orbit")
        sim.set_game(sas=True, lights=True, abort=True)
        sim.set_game_group(1, True)
        sim.set_game_group(10, True)
        sim.sas_mode = 3
        f = _fields(sim)
        self.assertEqual(f["ActionGroups"], 1 | 1 << 2 | 1 << 5 | 1 << 6 | 1 << 15)
        self.assertEqual(f["NavballSASMode"] & 0x0F, 3)
        sim.set_game(sas=False)
        self.assertEqual(_fields(sim)["NavballSASMode"] & 0x0F, 0)  # low nibble only while SAS is on
        with self.assertRaises(ValueError):
            sim.set_game(warp=True)
        with self.assertRaises(ValueError):
            sim.set_game_group(11, True)

    def test_window_switch_sets_the_game_without_a_board(self):
        sim = Simulator("orbit")
        sim.set_manual(rcs=True)
        self.assertEqual(sim.action_groups(), 2)

    def test_board_buttons_toggle_like_the_plugin(self):
        sim = Simulator("orbit")
        sim.board_controls(physics.Controls())  # the first packet of a link only seeds
        _press(sim, "sas")
        self.assertTrue(sim.game["sas"])
        _press(sim, "sas")
        self.assertFalse(sim.game["sas"])
        _press(sim, "rcs")
        self.assertTrue(sim.game["rcs"] and not sim.game["sas"])
        # A level that does not change is not applied again: the game's own toggle survives the keep-alives
        sim.set_game(rcs=False)
        sim.board_controls(sim.last_board)
        self.assertFalse(sim.game["rcs"])
        # ... and the board's next press still works (0.19.3.14: any bit change toggles), whatever the game did
        _press(sim, "rcs")
        self.assertTrue(sim.game["rcs"])
        _press(sim, "rcs")
        self.assertFalse(sim.game["rcs"])

    def test_first_packet_of_a_link_only_seeds_the_toggle_bits(self):
        sim = Simulator("orbit")
        sim.board_controls(physics.Controls(sas=True, rcs=True))  # bits kept by the board from a past session
        self.assertFalse(sim.game["sas"] or sim.game["rcs"])
        sim.board_linked()
        sim.board_controls(physics.Controls(sas=False))  # re-handshake: seeds again, no toggle
        self.assertFalse(sim.game["sas"])
        _press(sim, "sas")
        self.assertTrue(sim.game["sas"])

    def test_action_group_switch_is_a_level(self):
        sim = Simulator("orbit")
        sim.board_controls(physics.Controls())  # the first packet of a link only seeds
        sim.board_controls(physics.Controls(groups=1 << 1))
        self.assertEqual(sim.action_groups() >> 6 & 1, 1)
        sim.set_game_group(1, False)  # changed in the game: kept until the switch moves
        sim.board_controls(physics.Controls(groups=1 << 1))
        self.assertEqual(sim.action_groups() >> 6 & 1, 0)
        sim.board_controls(physics.Controls(groups=0))
        sim.board_controls(physics.Controls(groups=1 << 1))
        self.assertEqual(sim.action_groups() >> 6 & 1, 1)

    def test_forced_values_light_the_caution_and_warning_leds(self):
        sim = Simulator("orbit")
        e = arduino.expected_leds(_fields(sim))
        self.assertEqual((e["yellow"], e["red"]), ([], []))
        for key, value, yellow, red in (("g_force", 6.0, True, False), ("g_force", 9.5, True, True),
                                        ("stage_fuel", 40.0, True, False), ("stage_fuel", 3.0, True, True)):
            sim.forced.clear()
            sim.set_forced(key, value)
            e = arduino.expected_leds(_fields(sim))
            self.assertEqual((bool(e["yellow"]), bool(e["red"])), (yellow, red), (key, value))
        sim.forced.clear()
        sim.set_manual_mode(True)
        sim.set_manual_values(g_force=1.0)
        sim.set_forced("g_force", 7.0)  # forced wins over manual mode
        self.assertAlmostEqual(_fields(sim)["G"], 7.0, places=4)
        sim.set_forced("max_overheat", 80)
        self.assertEqual(_fields(sim)["MaxOverHeat"], 80)
        sim.set_forced("g_force", None)
        self.assertAlmostEqual(_fields(sim)["G"], 1.0, places=4)
        with self.assertRaises(ValueError):
            sim.set_forced("altitude", 1.0)

    def test_led_mirrors(self):
        sim = Simulator("orbit")
        sim.set_game(rcs=True)
        sim.set_game_group(1, True)
        e = arduino.expected_leds(_fields(sim))
        self.assertEqual((e["sas"], e["rcs"], e["cg1"]), (False, True, True))


class BoardPacketTest(unittest.TestCase):
    def test_display_command_frame(self):
        raw = arduino.display_frame(33)
        self.assertEqual(raw, bytes([0xBE, 0xEF, 2, 2, 33, 2 ^ 2 ^ 33]))
        self.assertEqual(arduino.FrameParser().feed(raw), [bytes([2, 33])])
        self.assertEqual(dict(arduino.DISPLAY_SCREENS)["Automatic"], 255)
        self.assertEqual(sorted(s for _, s in arduino.DISPLAY_SCREENS),
                         [0, 1, 2, 3, 4, 5, 16, 17, 18, 19, 20, 32, 33, 34, 35, 36, 64, 255])
        with self.assertRaises(ValueError):
            arduino.display_frame(256)

    def test_corrupt_frames(self):
        p = arduino.FrameParser()
        self.assertEqual(p.feed(arduino.bad_checksum_frame()), [])
        self.assertEqual(p.bad, 1)
        bad_size = p.feed(arduino.bad_size_frame())
        self.assertEqual(len(bad_size), 1)
        self.assertEqual(bad_size[0][0], arduino.ID_VESSEL_DATA)
        self.assertNotEqual(len(bad_size[0]), arduino.VESSEL_DATA.size)  # the firmware drops it: rx_bad_size

    def test_firmware_constants_match_the_sketch(self):
        import re
        sketch = os.path.join(ROOT, "arduino-sketch", "KSPIODemo9")
        with open(os.path.join(sketch, "KSPIODemo9.ino"), encoding="utf-8") as fh:
            src = fh.read()
        d = {m.group(1): float(m.group(2)) for m in re.finditer(r"^#define (\w+) ([\d.]+)", src, re.M)}
        self.assertEqual((d["GCAUTION"], d["GWARN"]), (arduino.GCAUTION, arduino.GWARN))
        self.assertEqual((d["FUELCAUTION"], d["FUELWARN"]), (arduino.FUELCAUTION, arduino.FUELWARN))
        self.assertEqual(d["IDLETIMER"] / 1000, arduino.IDLETIMER_S)
        with open(os.path.join(sketch, "Input.ino"), encoding="utf-8") as fh:
            mx = fh.read()
        self.assertIn("forcedUntil = now + %d;" % (arduino.DISPLAY_FORCE_S * 1000), mx)
        self.assertIn("#define LINKRESETMS %dUL" % (arduino.LINKRESET_S * 1000), src)

    def test_debug_packet_decode(self):
        cols = bytes([0x01, 0x80] + [0] * 10)
        raw = arduino.DEBUG.pack(102, 12_345, 999, 10, 2, 1, 50, 800, 120, 40, 1 | 1 << 9, 1 | 4 | 8 | 16, 3, 0, 512, cols)
        self.assertEqual(len(raw), 52)
        d = arduino.decode_debug(raw)
        self.assertEqual((d["uptime_ms"], d["loops"], d["rx_ok"], d["rx_bad_cs"], d["rx_bad_size"]), (12_345, 999, 10, 2, 1))
        self.assertEqual((d["tx"], d["loop_max_us"], d["tx_max_us"], d["since_rx_ms"], d["a0"]), (50, 800, 120, 40, 512))
        self.assertEqual(d["reset_causes"], ["power on", "watchdog"])
        self.assertEqual(d["flag_names"], ["connected", "SAS pin high", "watchdog on", "ever connected"])
        rows = arduino.matrix_rows(d["matrix"])
        self.assertEqual(rows[0], "#" + "." * 11)
        self.assertEqual(rows[7], ".#" + "." * 10)
        self.assertIn("bad checksum 2", arduino.debug_summary(d))


class FakeBoard:
    """A serial port with the firmware's handshake reply and a DebugPacket on demand; records every frame."""

    def __init__(self):
        import threading
        self.lock = threading.Lock()
        self.rx = bytearray()
        self.frames = []
        self.parser = arduino.FrameParser()
        self.answer = True

    def write(self, data):
        with self.lock:
            for p in self.parser.feed(data):
                self.frames.append(p)
                if p == bytes([0, 1, 2, 3]) and self.answer:
                    self.rx += arduino.frame(bytes([0, 3, 1, 4]))

    def read(self, n):
        with self.lock:
            out, self.rx[:] = bytes(self.rx[:n]), self.rx[n:]
        if not out:
            time.sleep(0.01)
        return out

    def reset_input_buffer(self):
        pass

    def inject(self, payload):
        with self.lock:
            self.rx += arduino.frame(payload)

    def ids(self):
        with self.lock:
            return [p[0] for p in self.frames]


class BoardLinkTest(unittest.TestCase):
    def test_editor_link_keeps_neutral_telemetry_and_routes_button_frames(self):
        import threading
        sim = Simulator("orbit")
        sim.set_scene("vab")
        before = dict(sim.game)
        link = arduino.BoardLink(sim, "FAKE", refresh=.05)
        serial = FakeBoard()
        worker = threading.Thread(target=link._session, args=(serial, "FAKE"), daemon=True)
        worker.start()

        def wait(predicate):
            end = time.monotonic() + 3
            while time.monotonic() < end:
                if predicate():
                    return True
                time.sleep(.01)
            return False

        def controls(bits):
            serial.inject(arduino.CONTROL.pack(101, bits, 0, 0, 0, 0, *([0] * 9)))

        try:
            self.assertTrue(wait(lambda: serial.ids().count(1) >= 2), "VAB must keep sending the board heartbeat")
            controls(0)
            self.assertTrue(wait(lambda: link.status.received >= 1))
            controls(128)
            self.assertTrue(wait(lambda: sim.editor_mode == "actions"))
            controls(0)
            self.assertTrue(wait(lambda: sim.editor_mode == "crew"))
            controls(64)
            self.assertTrue(wait(lambda: sim.editor_mode == "actions"))
            self.assertEqual(sim.game, before)
            telemetry = [payload for payload in serial.frames if payload[0] == 1]
            self.assertTrue(telemetry)
            self.assertTrue(all(payload == bytes([1]) + bytes(213) for payload in telemetry))
        finally:
            link._stop.set()
            worker.join(timeout=3)
        self.assertFalse(worker.is_alive())

    def test_link_tests_with_a_fake_board(self):
        import threading
        sim = Simulator("orbit")
        link = arduino.BoardLink(sim, "FAKE", refresh=0.05)
        ser = FakeBoard()
        t = threading.Thread(target=link._session, args=(ser, "FAKE"), daemon=True)
        t.start()

        def wait(pred, timeout=3.0):
            end = time.monotonic() + timeout
            while time.monotonic() < end:
                if pred():
                    return True
                time.sleep(0.02)
            return False

        try:
            self.assertTrue(wait(lambda: link.status.state == "linked" and arduino.ID_VESSEL_DATA in ser.ids()))
            self.assertTrue(link.send_display(4).startswith("queued"))
            self.assertTrue(wait(lambda: bytes([2, 4]) in ser.frames))
            link.send_bad_checksum()
            self.assertTrue(wait(lambda: any("wrong checksum" in e for e in link.events)))
            cols = bytes(range(12))
            ser.inject(arduino.DEBUG.pack(102, 5000, 1, 2, 1, 0, 3, 4, 5, 6, 1, 1, 0, 0, 0, cols))
            self.assertTrue(wait(lambda: link.status.debug is not None))
            self.assertEqual(link.status.debug["matrix"], cols)
            ser.inject(arduino.DEBUG.pack(102, 100, 1, 2, 1, 0, 3, 4, 5, 6, 1 << 9, 1, 0, 0, 0, cols))
            self.assertTrue(wait(lambda: any("REBOOTED" in e and "watchdog" in e for e in link.events)))

            link.pause_telemetry(True)
            time.sleep(0.15)
            n = len(ser.frames)
            link.send_display(1)
            time.sleep(0.4)
            self.assertEqual(len(ser.frames), n)  # nothing at all reaches the board while paused
            self.assertIn("PAUSED", link.status.detail)
            self.assertTrue(any("dropped" in e for e in link.events))
            link.pause_telemetry(False)
            self.assertTrue(wait(lambda: len(ser.frames) > n))

            link.hold_screen = 2
            self.assertTrue(wait(lambda: bytes([2, 2]) in ser.frames))
            link.hold_screen = None

            handshakes = ser.ids().count(0)
            link.rehandshake()
            self.assertTrue(wait(lambda: any("re-handshake answered" in e for e in link.events)))
            self.assertEqual(ser.ids().count(0), handshakes + 1)
        finally:
            link._stop.set()
            t.join(timeout=3)

    def test_commands_refused_while_not_linked(self):
        link = arduino.BoardLink(Simulator("orbit"), "NOPE")
        self.assertTrue(link.send_display(0).startswith("not sent"))


class ScansatSimTest(unittest.TestCase):
    """KSPHMIFlight.Scansat* as kspsim serves them (tools/kspsim/scansat.py) for hmi-cpp's ScansatPoller: the
    shared fixture byte for byte, maps drawn while ScansatMap answers pending and served in GameArtPart parts, the
    plugin's request checks and target actions."""

    def test_report_map_site_actions(self):
        import base64
        from kspsim.bodies import fnv1a
        from kspsim.scansat import ScansatSim, parse_request, unproject

        sim = ScansatSim()
        with open(os.path.join(ROOT, "hmi-cpp", "tests", "data", "scansat_report_v1.txt"), encoding="utf-8") as f:
            fixture = f.read().replace("\r\n", "\n")
        self.assertEqual(sim.report(), fixture)
        request = ("body=Kerbin type=altimetry projection=rect width=360 height=180 color=1 resource= lat=0 lon=0 "
                   "zoom=1")
        self.assertEqual(parse_request(request)[1], request)  # hmi-cpp's ScansatMapRequest::text() is the plugin's key
        self.assertEqual(sim.map(request), "v1 pending progress=0.5")
        sim.wait_drawn()
        reply = sim.map(request)
        m = re.fullmatch(r"v1 map hash=([0-9a-f]{8}) width=360 height=180 bytes=(\d+) projection=rect scale=1 "
                         r"lon_offset=0 lat_offset=0", reply)
        self.assertIsNotNone(m, reply)
        data = b""
        while len(data) < int(m.group(2)):
            version, hash_, total, offset, chunk = sim.map_part(m.group(1), len(data)).split(" ")
            self.assertEqual((version, hash_, int(total), int(offset)), ("v1", m.group(1), int(m.group(2)), len(data)))
            data += base64.b64decode(chunk)
        self.assertEqual(fnv1a(data), m.group(1))
        self.assertTrue(data.startswith(b"\x89PNG"))
        self.assertEqual(sim.map_part("00000000", 0), "")
        self.assertTrue(sim.map(request.replace("width=360", "width=8")).startswith("v1 none reason="))
        self.assertTrue(sim.map(request.replace("zoom=1", "zoom=0.5")).startswith("v1 none reason="))
        zoom, key = parse_request(request.replace("lat=0 lon=0 zoom=1", "lat=-0.0972 lon=-74.5577 zoom=8"))
        self.assertEqual(key.split()[-3:], ["lat=-0.097", "lon=-74.558", "zoom=8"])
        self.assertEqual(unproject("polar", 90, 0), (90.0, 0.0))  # the north pole at the right disc's centre
        self.assertIsNone(unproject("polar", 0, 0))  # between the discs
        self.assertIsNone(unproject("kavrayskiy", 179, 89))
        site = sim.site(-0.0972, -74.5577)
        self.assertTrue(site.startswith("v1 site lat=-0.0972 lon=-74.5577 covered=alt_lo,"), site)
        self.assertIn(" covered=-", sim.site(0, 35))  # a strip no scanner passed over
        rev = sim.revision
        self.assertEqual(sim.action("target.set 1.5 -70"), "ok")
        self.assertEqual(sim.revision, rev + 1)
        report = sim.report()
        self.assertIn("\nwaypoint name=HMI%20target lat=1.5 lon=-70 target=1\n", report)
        self.assertEqual(report.count("target=1"), 1)
        self.assertEqual(sim.action("target.clear"), "ok")
        self.assertNotIn("target=1", sim.report())
        self.assertEqual(sim.action("target.set 95 0"), "invalid")
        self.assertEqual(sim.action("rm -rf"), "invalid")
        sim.target_enabled = False
        self.assertEqual(sim.action("target.clear"), "off")  # the plugin's HmiScansatTarget=0
        sim.missing = True
        self.assertEqual(sim.report(), "v1 scansat state=missing\n")

    def test_scansat_procedures(self):
        """The same over kRPC (hmi-cpp/src/telemetry.cpp ScansatPoller, send_scansat)."""
        krpc = krpc_client(self)
        from kspsim.krpcserver import KrpcServer

        sim = Simulator("orbit")
        server = KrpcServer(sim, "127.0.0.1", 0, 0, context_port=0)
        server.start()
        conn = krpc.connect(name="test", address="127.0.0.1", rpc_port=server.rpc_port, stream_port=server.stream_port)
        try:
            flight = conn.ksphmi_flight
            self.assertEqual(flight.scansat_revision(), 7)
            self.assertTrue(flight.scansat_report().startswith("v1 scansat state=ok version=22.1 body=Kerbin "))
            self.assertTrue(flight.scansat_site(-0.0972, -74.5577).startswith("v1 site lat=-0.0972 lon=-74.5577 "))
            request = ("body=Kerbin type=slope projection=kavrayskiy width=64 height=32 color=0 resource= lat=0 lon=0 "
                       "zoom=1")
            self.assertEqual(flight.scansat_map(request), "v1 pending progress=0.5")
            sim.scansat.wait_drawn()
            reply = flight.scansat_map(request)
            self.assertIn(" projection=kavrayskiy ", reply)
            hash_ = reply.split()[2][len("hash="):]
            self.assertTrue(flight.scansat_map_part(hash_, 0).startswith("v1 " + hash_ + " "))
            self.assertEqual(flight.scansat_action("target.clear"), "ok")
            self.assertEqual(flight.scansat_revision(), 8)
        finally:
            conn.close()
            server.stop()


class KrpcTest(unittest.TestCase):
    """The stand-in server against the stock krpc 0.7 Python client: the procedures and streams the C++ HMI reads
    (hmi-cpp/src/telemetry.cpp). The C++ client itself runs against kspsim in ./ci test_hmi --sim (Linux/WSL)."""

    @staticmethod
    def context(port, request=b"KSPHMI/1"):
        import socket
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.settimeout(1.0)
            sock.sendto(request, ("127.0.0.1", port))
            return sock.recv(256).decode("ascii")

    def test_facility_command_shares_the_plugins_fixture(self):
        from kspsim import facility
        cases = 0
        with open(os.path.join(ROOT, "hmi-cpp", "tests", "data", "facility_command_v1.txt"), encoding="utf-8") as f:
            for line in f.read().splitlines():
                if not line or line.startswith("#"):
                    continue
                kind, given, want = line.split("|")
                cases += 1
                if kind == "parse":
                    r = facility.parse(given)
                    got = "-" if r is None else "%d %s %d %d" % (r.nonce, r.target, r.confirm, r.known)
                elif kind == "reply":
                    a = given.split(" ")
                    got = facility.reply(int(a[0]), a[1], a[2] if len(a) > 2 else "")
                else:
                    place, dialog, target = given.split(" ")
                    action, reason = facility.plan(place, dialog == "1", target)
                    got = action + (" " + reason if reason else "")
                self.assertEqual(got, want, line)
        self.assertGreaterEqual(cases, 30)

    def test_facility_command_moves_the_simulated_scene(self):
        from kspsim.krpcserver import KrpcServer

        sim = Simulator("orbit")
        server = KrpcServer(sim, "127.0.0.1", 0, 0, context_port=0)
        server.start()
        try:
            go = lambda n, target, confirm=False: self.context(  # noqa: E731
                server.context_port, ("KSPHMI/1 GO %d %s%s" % (n, target, " confirm" if confirm else "")).encode())
            self.assertEqual(go(1, "vab"), "KSPHMI/1 GO 1 refused scene")  # never from flight
            sim.set_scene("space_center")
            self.assertEqual(go(2, "vab"), "KSPHMI/1 GO 2 ok")
            self.assertEqual(self.context(server.context_port), "KSPHMI/1 vab")
            self.assertEqual(go(2, "vab"), "KSPHMI/1 GO 2 ok")  # a repeated nonce: the same reply, no second action
            sim.editor_unsaved = True
            self.assertEqual(go(3, "space_center"), "KSPHMI/1 GO 3 unsaved")
            self.assertEqual(sim.scene, "vab")
            self.assertEqual(go(4, "space_center", True), "KSPHMI/1 GO 4 ok")
            self.assertEqual(sim.scene, "space_center")
            self.assertEqual(go(5, "launchpad"), "KSPHMI/1 GO 5 ok")
            self.assertTrue(sim.launch_dialog)
            self.assertEqual(go(6, "sph"), "KSPHMI/1 GO 6 refused launch_dialog")
            self.assertEqual(go(7, "space_center"), "KSPHMI/1 GO 7 ok")
            self.assertFalse(sim.launch_dialog)
            self.assertEqual(go(8, "mission_control"), "KSPHMI/1 GO 8 ok")
            self.assertEqual(go(9, "space_center"), "KSPHMI/1 GO 9 ok")
            self.assertEqual(sim.scene, "space_center")
            self.assertEqual(go(10, "moon"), "KSPHMI/1 GO 10 invalid")
            sim.facility_commands = False
            self.assertEqual(go(11, "vab"), "KSPHMI/1 GO 11 disabled")
            self.assertEqual(sim.scene, "space_center")
        finally:
            server.stop()

    def test_launch_command_shares_the_plugins_fixture(self):
        from kspsim import facility
        cases = 0
        path = os.path.join(ROOT, "tools", "plugin-shipreport-tests", "launch_command_v1.txt")
        with open(path, encoding="utf-8") as f:
            for line in f.read().splitlines():
                if not line or line.startswith("#"):
                    continue
                kind, given, want = line.split("|")
                cases += 1
                a = given.split(" ")
                if kind == "parse":
                    r = facility.parse(given)
                    got = "-" if r is None else "%d %s %d %d" % (r.nonce, r.target, r.confirm, r.known)
                elif kind == "plan":
                    action, reason = facility.plan(a[0], a[1] == "1", a[2])
                    got = action + (" " + reason if reason else "")
                elif kind == "check":
                    status, reason = facility.launch_check(*(x == "1" for x in a))
                    got = status + (" " + reason if reason else "")
                else:
                    got = facility.reply(int(a[0]), a[1], a[2] if len(a) > 2 else "")
                self.assertEqual(got, want, line)
        self.assertGreaterEqual(cases, 20)

    def test_launch_command_flies_the_editor_craft(self):
        from kspsim.krpcserver import KrpcServer

        sim = Simulator("orbit")
        server = KrpcServer(sim, "127.0.0.1", 0, 0, context_port=0)
        server.start()
        try:
            go = lambda n, confirm=True: self.context(  # noqa: E731
                server.context_port, ("KSPHMI/1 GO %d launch%s" % (n, " confirm" if confirm else "")).encode())
            self.assertEqual(go(1), "KSPHMI/1 GO 1 refused not_in_editor")  # never from flight
            sim.set_scene("space_center")
            self.assertEqual(go(2), "KSPHMI/1 GO 2 refused not_in_editor")
            sim.set_scene("vab")
            sim.set_ship("empty")
            self.assertEqual(go(3), "KSPHMI/1 GO 3 refused empty_craft")
            sim.set_ship("kerbal_x")
            sim.editor_dialog = True
            self.assertEqual(go(4), "KSPHMI/1 GO 4 busy dialog")
            sim.editor_dialog = False
            self.assertEqual(go(5, confirm=False), "KSPHMI/1 GO 5 refused confirm_required")
            self.assertEqual(sim.scene, "vab")
            sim.editor_unsaved = True
            uid = sim.vessel_uid
            self.assertEqual(go(6), "KSPHMI/1 GO 6 ok")
            self.assertEqual((sim.scene, sim.editor_unsaved), ("flight", False))
            self.assertEqual(sim.reported()["situation"], "pre_launch")
            self.assertEqual(self.context(server.context_port), "KSPHMI/1 flight")
            self.assertEqual(go(6), "KSPHMI/1 GO 6 ok")  # a repeated nonce: the same reply, no second launch
            self.assertEqual(sim.vessel_uid, uid + 1)
            sim.set_scene("sph")
            self.assertEqual(go(7), "KSPHMI/1 GO 7 ok")
            self.assertEqual(sim.scene, "flight")
            sim.set_scene("vab")
            sim.facility_commands = False
            self.assertEqual(go(8), "KSPHMI/1 GO 8 disabled")
            self.assertEqual(sim.scene, "vab")
        finally:
            server.stop()

    def test_context_reply_carries_the_simulator_skin(self):
        from kspsim.krpcserver import KrpcServer
        from kspsim.sim import SKINS

        sim = Simulator("orbit")
        server = KrpcServer(sim, "127.0.0.1", 0, 0, context_port=0)
        server.start()
        try:
            self.assertEqual(self.context(server.context_port), "KSPHMI/1 flight")  # as KSPSerialIO: no field
            for skin in ("apollo", "classic"):
                sim.set_skin(skin)
                self.assertEqual(self.context(server.context_port), "KSPHMI/1 flight skin=" + skin)
            sim.set_scene("vab")
            self.assertEqual(self.context(server.context_port), "KSPHMI/1 vab skin=classic")
            sim.set_skin("")
            self.assertEqual(self.context(server.context_port), "KSPHMI/1 vab")
            # every skin the simulator offers is one the HMI knows (hmi-cpp/src/display.cpp known_skin)
            with open(os.path.join(ROOT, "hmi-cpp", "src", "display.cpp"), encoding="utf-8") as f:
                display = f.read()
            for skin in SKINS[1:]:
                self.assertIn('name == "%s"' % skin, display)
            with self.assertRaises(AssertionError):
                sim.set_skin("chrome")
        finally:
            server.stop()

    def test_mun_transfer_finds_the_encounter_and_the_closest_approach(self):
        from kspsim import krpcserver as ks
        r0 = physics.RADIUS + 100_000
        a = (r0 + ks.MUN_ORBIT_RADIUS) / 2
        transfer = math.pi * math.sqrt(a ** 3 / physics.MU)
        n = math.sqrt(physics.MU / ks.MUN_ORBIT_RADIUS ** 3)
        # Leave at angle 0 so that the Mun reaches the apoapsis (angle pi) when the vessel does.
        t0 = ((math.pi - ks.MUN_PHASE) / n - transfer) % (2 * math.pi / n)
        v0 = math.sqrt(physics.MU * (2 / r0 - 1 / a))
        events = ks.path_events(t0, (r0, 0.0, 0.0), (0.0, 0.0, v0))
        self.assertIn('soi', events)
        self.assertLess(events['soi'], t0 + transfer)
        self.assertGreater(events['soi'], t0 + transfer * .5)  # the sphere is 2.4 Mm wide
        p, _ = physics.propagate3((r0, 0.0, 0.0), (0.0, 0.0, v0), events['soi'] - t0)
        self.assertAlmostEqual(math.dist(p, ks.mun_state(events['soi'])[0]), ks.MUN_SOI, delta=10)
        p, _ = physics.propagate3((r0, 0.0, 0.0), (0.0, 0.0, v0), events['approach'] - t0)
        self.assertLess(math.dist(p, ks.mun_state(events['approach'])[0]), ks.MUN_SOI)
        # Low orbit: no encounter, an approach somewhere ahead within one period.
        low = ks.path_events(0, (r0, 0.0, 0.0), (0.0, 0.0, math.sqrt(physics.MU / r0)))
        self.assertNotIn('soi', low)
        self.assertGreaterEqual(low['approach'], 0)

    def test_cockpit_panel_procedures(self):
        """What the HMI cockpit panel reads and clicks (hmi-cpp/src/telemetry.cpp CockpitStreams, send_command)."""
        krpc = krpc_client(self)
        from kspsim.krpcserver import KrpcServer

        sim = Simulator("orbit")
        server = KrpcServer(sim, "127.0.0.1", 0, 0, context_port=0)
        server.start()
        conn = krpc.connect(name="test", address="127.0.0.1", rpc_port=server.rpc_port, stream_port=server.stream_port)
        try:
            vessel = conn.space_center.active_vessel
            control, parts = vessel.control, vessel.parts
            self.assertEqual((len(parts.solar_panels), len(parts.radiators), len(parts.legs)), (1, 0, 0))
            self.assertFalse(control.solar_panels)
            control.solar_panels = True
            self.assertTrue(control.solar_panels and sim.panel["SolarPanels"])
            self.assertTrue(control.reaction_wheels)
            control.set_action_group(3, True)
            self.assertTrue(control.get_action_group(3))
            self.assertFalse(control.get_action_group(0))  # kRPC group 0 = custom group 10
            control.speed_mode = conn.space_center.SpeedMode.surface
            self.assertEqual(control.speed_mode.name, "surface")
            chutes = parts.parachutes
            self.assertEqual([c.state.name for c in chutes], ["stowed", "stowed"])
            self.assertEqual(chutes[0].safe_state.name, "unsafe")  # in orbit
            control.parachutes = True
            self.assertEqual([c.state.name for c in parts.parachutes], ["semi_deployed", "semi_deployed"])
            parts.parachutes[0].cut()
            self.assertEqual([c.state.name for c in parts.parachutes], ["cut", "semi_deployed"])
            current = control.current_stage
            nxt = [p.title for p in parts.all if p.stage == current - 1]
            self.assertTrue(nxt and all(t.startswith("Simulated part") for t in nxt))
            self.assertEqual(conn.space_center.warp_rate, sim.warp)
            stage = sim.vessel.stage  # ksptui's :stage (Command::Stage): a short press of the stage key
            self.assertEqual(control.activate_next_stage(), [])
            self.assertEqual(sim.vessel.stage, stage - 1)
        finally:
            conn.close()
            server.stop()

    def test_descent_map_terrain_tiles(self):
        """The DESCENT ground map (docs/hmi.rst "DESCENT view"): the tile format reproduces the shared fixture the
        plugin's TerrainFormat writes, the Descent fixture carries its sites= word, and the server answers
        KSPHMIFlight.TerrainTile with synthetic ground and Descent with the fixture (none: an older plugin)."""
        krpc = krpc_client(self)
        from kspsim import terrain
        from kspsim.krpcserver import KrpcServer, descent_fixture

        data = os.path.join(ROOT, "hmi-cpp", "tests", "data")
        with open(os.path.join(data, "terrain_tile_v1.txt"), encoding="utf-8") as f:
            self.assertEqual(terrain.sample_tile(), f.read().strip())
        sites = [("ksc", -0.0972077, -74.5576778, "KSC"), ("site", -6.5603, -143.95, "Desert Launch Site"),
                 ("waypoint", 2.55, 47.25, "Site Alpha-7")]
        self.assertIn(" sites=" + terrain.sites_text(sites) + " ", descent_fixture())
        self.assertEqual(terrain.cell(0, 0, 0, 64, 0, 0), (90 - 180 / 128, -180 + 180 / 128))
        self.assertTrue(terrain.valid(11, 4095, 2047) and not terrain.valid(12, 0, 0) and not terrain.valid(0, 2, 0))

        sim = Simulator("orbit")
        server = KrpcServer(sim, "127.0.0.1", 0, 0, context_port=0)
        server.start()
        conn = krpc.connect(name="test", address="127.0.0.1", rpc_port=server.rpc_port, stream_port=server.stream_port)
        try:
            with self.assertRaises(Exception):  # like a plugin older than 0.19.8.5: the HMI's sea-level conic
                conn.ksphmi_flight.descent()
            server.descent_report = descent_fixture()
            self.assertEqual(conn.ksphmi_flight.descent(), descent_fixture())
            text = conn.ksphmi_flight.terrain_tile("Kerbin", 7, 66, 63)
            self.assertTrue(text.startswith("v1 tile body=Kerbin level=7 x=66 y=63 size=64 sig=51a51a51 ocean=1 "))
            self.assertEqual(text, terrain.synthetic_tile("Kerbin", 7, 66, 63))
            self.assertTrue(conn.ksphmi_flight.terrain_tile("Kerbin", 2, 8, 0).startswith("v1 none"))
            self.assertEqual(server.terrain_tiles, 1)
        finally:
            conn.close()
            server.stop()

    def test_docking_procedures(self):
        """The HMI DOCKING scene's reads (hmi-cpp/src/telemetry.cpp DockingStreams): without --docking a vessel with
        no port and no target; with it, the controlling port, the targeted port on Demo Station and the approach of
        kspsim/docking.py in the own port's frame, then docked."""
        krpc = krpc_client(self)
        from kspsim import docking
        from kspsim.krpcserver import KrpcServer

        sim = Simulator("orbit")
        server = KrpcServer(sim, "127.0.0.1", 0, 0, context_port=0)
        server.start()
        conn = krpc.connect(name="test", address="127.0.0.1", rpc_port=server.rpc_port, stream_port=server.stream_port)
        try:
            sc = conn.space_center
            vessel = sc.active_vessel
            self.assertEqual(vessel.parts.docking_ports, [])
            self.assertIsNone(vessel.parts.controlling.docking_port)
            self.assertIsNone(sc.target_docking_port)
            with sim.lock:
                sim.docking_since = sim.ut
            port = sc.target_docking_port
            self.assertIsNotNone(port)
            self.assertIsNone(sc.target_vessel)
            own = vessel.parts.controlling.docking_port
            self.assertEqual(vessel.parts.docking_ports, [own])
            self.assertEqual(own.part.title, docking.PORT_TITLE)
            self.assertEqual(port.part.vessel.name, docking.STATION)
            self.assertEqual(port.state, port.state.__class__.ready)
            self.assertIsNone(own.docked_part)
            frame = own.reference_frame
            with sim.lock:
                expected = docking.approach(sim.ut - sim.docking_since)
            for got, want in ((port.position(frame), expected["position"]), (port.direction(frame), expected["facing"]),
                              (port.part.velocity(frame), expected["velocity"]),
                              (sc.transform_direction((0, 0, 1), port.reference_frame, frame), expected["bottom"])):
                for g, w in zip(got, want):
                    self.assertAlmostEqual(g, w, delta=.5)  # the clock moves between the calls
            self.assertGreater(expected["position"][1], 0)
            with sim.lock:
                sim.docking_since = sim.ut - 88  # the last part of the loop: docked
            self.assertEqual(own.state, own.state.__class__.docked)
            self.assertEqual(own.docked_part.title, docking.PORT_TITLE)
            self.assertIsNone(sc.target_docking_port)
        finally:
            conn.close()
            server.stop()

    def test_docking_approach_closes_then_docks(self):
        from kspsim import docking
        last = 1e9
        for t in range(0, 85, 5):
            a = docking.approach(t)
            self.assertFalse(a["docked"])
            d = math.dist(a["position"], (0, 0, 0))
            self.assertLess(d, last)
            last = d
        self.assertTrue(docking.approach(90)["docked"])
        self.assertFalse(docking.approach(150)["docked"])
        # The same numbers as hmi-cpp's demo_docking (src/docking.cpp) at t = 0: 25.2 m ahead.
        self.assertAlmostEqual(docking.approach(0)["position"][1], 60 * (1 - 50 / 135) ** 1.6, places=9)

    def test_mechjeb_procedures(self):
        """The HMI MechJeb scene's procedures (hmi-cpp/src/telemetry.cpp MechJebPoller, send_mechjeb): the report
        starts as the shared fixture, MechJebSet validates like the plugin, actions change ascent.enabled/status."""
        krpc = krpc_client(self)
        from kspsim.krpcserver import KrpcServer
        from kspsim.mechjeb import fixture_values

        sim = Simulator("orbit")
        server = KrpcServer(sim, "127.0.0.1", 0, 0, context_port=0)
        server.start()
        conn = krpc.connect(name="test", address="127.0.0.1", rpc_port=server.rpc_port, stream_port=server.stream_port)
        try:
            names = {"MechJebRevision": "mech_jeb_revision", "MechJebReport": "mech_jeb_report",
                     "MechJebSet": "mech_jeb_set", "MechJebAction": "mech_jeb_action"}

            def call(name, *args):
                return getattr(conn.ksphmi_flight, names[name])(*args)

            with open(os.path.join(ROOT, "hmi-cpp", "tests", "data", "mechjeb_report_v1.txt"), encoding="utf-8") as f:
                fixture = f.read().replace("\r\n", "\n")
            self.assertEqual(call("MechJebReport"), fixture)  # byte for byte at start
            with open(os.path.join(ROOT, "hmi-cpp", "tests", "data", "contracts_report_v1.txt"), encoding="utf-8") as f:
                fixture_contracts = f.read().replace("\r\n", "\n")
            self.assertEqual(conn.ksphmi_flight.contracts(), fixture_contracts)  # CONTRACTS scene
            server.finish_contract("2104", "completed")  # Explore Duna: the Pi's CONTRACT COMPLETED popup
            done = conn.ksphmi_flight.contracts()
            self.assertIn(" id=2104 state=completed finished=5012346.67\n", done)
            self.assertIn("\nut=5012346.67\n", done)
            self.assertEqual(done.count("state=active"), 3)
            server.contracts_finished.clear()
            server.contracts_ut_shift = 0.0
            self.assertEqual(conn.ksphmi_flight.contracts(), fixture_contracts)
            with open(os.path.join(ROOT, "hmi-cpp", "tests", "data", "map_view_v1.txt"), encoding="utf-8") as f:
                fixture_map = f.read().replace("\r\n", "\n")
            self.assertEqual(conn.ksphmi_flight.map_view(), fixture_map)  # MAP VIEW scene, byte for byte
            camera = conn.ksphmi_flight.map_camera()
            self.assertTrue(camera.startswith("v=1 ut=1000000\ncamera focus=Kerbal%20X kind=vessel map=1 "))
            self.assertIn(camera.split("\n")[1] + "\n", fixture_map)
            self.assertNotIn("ascent.t_minus", fixture)  # idle vessel: no timed launch armed
            self.assertEqual(fixture_values()[1]["ascent.status"], "Awaiting liftoff")
            rev = call("MechJebRevision")
            self.assertEqual(rev, 42)
            self.assertEqual(call("MechJebSet", "ascent.altitude", "90000"), "ok")
            self.assertEqual(call("MechJebRevision"), rev + 1)
            self.assertIn("\nascent.altitude=90000\n", call("MechJebReport"))
            self.assertEqual(call("MechJebSet", "ascent.altitude", "90000"), "ok")
            self.assertEqual(call("MechJebRevision"), rev + 1)  # unchanged text: same revision
            self.assertEqual(call("MechJebSet", "ascent.classic.turn_shape_exponent", "0.45"), "ok")
            self.assertIn("\nascent.classic.turn_shape_exponent=0.45\n", call("MechJebReport"))
            self.assertEqual(call("MechJebSet", "ascent.no_such", "1"), "unknown key")
            self.assertEqual(call("MechJebSet", "ascent.enabled", "0"), "read only")
            for key, value in (("ascent.altitude", "abc"), ("ascent.altitude", "nan"), ("ascent.force_roll", "2"),
                               ("ascent.path", "3"), ("ascent.last_stage", "1.5")):
                self.assertEqual(call("MechJebSet", key, value), "invalid value", (key, value))
            self.assertEqual(call("MechJebSet", "ascent.path", "2"), "ok")
            self.assertEqual(call("MechJebAction", "ascent.disengage"), "ok")
            self.assertIn("\nascent.enabled=0\n", call("MechJebReport"))
            self.assertEqual(call("MechJebAction", "ascent.launch_rendezvous"), "ok")
            report = call("MechJebReport")
            self.assertIn("\nascent.enabled=1\n", report)
            self.assertIn("\nascent.status=Launching%20to%20rendezvous\nascent.t_minus=30\n", report)
            self.assertIn("\nascent.status=Launching%20to%20rendezvous\n", report)
            self.assertEqual(call("MechJebAction", "ascent.abort_timed_launch"), "ok")
            self.assertNotIn("ascent.t_minus", call("MechJebReport"))  # omitted when no launch is armed
            self.assertEqual(call("MechJebSet", "ascent.t_minus", "5"), "read only")
            self.assertIn("\nthrust.flameout_safety_pct=0.05\n", call("MechJebReport"))  # a fraction
            self.assertEqual(call("MechJebAction", "ascent.fly_me_to_the_mun"), "unknown key")
            # Phase 2 modules: the plugin's checks and effects on the report.
            self.assertEqual(call("MechJebSet", "maneuver.operation", "4"), "ok")
            self.assertIn("\nmaneuver.time_refs=5%2C6%2C11%2C10%2C1\n", call("MechJebReport"))
            self.assertEqual(call("MechJebSet", "maneuver.time_ref", "2"), "invalid value")  # not offered
            self.assertEqual(call("MechJebSet", "maneuver.time_ref", "6"), "ok")
            self.assertEqual(call("MechJebAction", "maneuver.create"), "ok")
            self.assertIn("\nnode.count=2\n", call("MechJebReport"))
            self.assertEqual(call("MechJebAction", "maneuver.remove_all"), "ok")
            report = call("MechJebReport")
            self.assertIn("\nnode.count=0\n", report)
            self.assertNotIn("node.next_in", report)
            self.assertEqual(call("MechJebAction", "node.execute_one"), "unavailable")  # no node
            self.assertEqual(call("MechJebAction", "maneuver.create"), "ok")
            self.assertLess(call("MechJebReport").index("node.next_in"), call("MechJebReport").index("maneuver."))
            self.assertEqual(call("MechJebSet", "landing.target_lat", "91"), "invalid value")
            self.assertEqual(call("MechJebAction", "landing.land_target"), "ok")
            self.assertIn("\nlanding.enabled=1\n", call("MechJebReport"))
            self.assertEqual(call("MechJebAction", "translatron.keep_vertical"), "ok")
            self.assertIn("\ntranslatron.mode=3\n", call("MechJebReport"))
            self.assertEqual(call("MechJebSet", "translatron.mode", "1"), "read only")  # modes are actions
            self.assertEqual(call("MechJebSet", "spaceplane.runway", "1"), "ok")
            self.assertIn("\nspaceplane.runway_name=Island%20Airfield%2009\n", call("MechJebReport"))
            self.assertEqual(call("MechJebSet", "smartass.target", "4"), "ok")
            self.assertEqual(call("MechJebSet", "smartass.target", "23"), "invalid value")
            self.assertEqual(call("MechJebAction", "all.disengage"), "ok")
            report = call("MechJebReport")
            for line in ("landing.enabled=0", "translatron.mode=0", "smartass.target=0", "ascent.enabled=0"):
                self.assertIn("\n%s\n" % line, report)
            sim.mechjeb.set_state("nocore")
            self.assertEqual(call("MechJebReport"), "v=1 rev=%d mj=nocore version=2.15.3.0\n" % sim.mechjeb.revision)
            self.assertEqual(call("MechJebSet", "ascent.altitude", "80000"), "unavailable")
            sim.mechjeb.set_state("missing")
            self.assertTrue(call("MechJebReport").endswith("mj=missing\n"))
            self.assertEqual(call("MechJebAction", "ascent.engage"), "unavailable")
            sim.set_scene("vab")
            with self.assertRaises(Exception):
                call("MechJebRevision")
        finally:
            conn.close()
            server.stop()

    def test_mechjeb_rendezvous_planner(self):
        """The Rendezvous Planner keys and buttons (plugin MechJebRendezvous): auto-warp is the node executor's,
        each button replaces all nodes, and MechJeb's messages are the refusals without a target or in another SOI."""
        from kspsim.mechjeb import MechJebSim, NO_TARGET, OTHER_SOI

        mj = MechJebSim()
        report = mj.report()
        for line in ("rendezvous.autowarp=1", "rendezvous.phasing_altitude=200000", "rendezvous.planner_error=",
                     "rendezvous.same_soi=1", "rendezvous.target_pe=99800", "rendezvous.relative_inclination=0.42",
                     "rendezvous.closest_approach_in=1520.5", "rendezvous.closest_approach_separation=8420.3"):
            self.assertIn("\n%s\n" % line, report)
        self.assertEqual(mj.set("rendezvous.autowarp", "0"), "ok")
        self.assertIn("\nnode.autowarp=0\n", mj.report())  # one member, two keys
        self.assertEqual(mj.set("node.autowarp", "1"), "ok")
        self.assertIn("\nrendezvous.autowarp=1\n", mj.report())
        self.assertEqual(mj.set("rendezvous.autowarp", "2"), "invalid value")
        self.assertEqual(mj.set("rendezvous.closest_approach_in", "5"), "read only")
        self.assertEqual(mj.set("rendezvous.phasing_altitude", "350000"), "ok")
        self.assertIn("\nrendezvous.phasing_altitude=350000\n", mj.report())
        self.assertEqual(mj.action("rendezvous.establish_orbit"), "ok")  # Ap 82.3 km below 350 km: raise + circularize
        self.assertIn("\nnode.count=2\n", mj.report())
        self.assertEqual(mj.set("rendezvous.phasing_altitude", "81000"), "ok")
        self.assertEqual(mj.action("rendezvous.establish_orbit"), "ok")  # between Pe and Ap: one circularization
        self.assertIn("\nnode.count=1\n", mj.report())
        for action in ("rendezvous.align_planes", "rendezvous.hohmann", "rendezvous.match_velocities",
                       "rendezvous.get_closer"):
            self.assertEqual(mj.action(action), "ok", action)
            report = mj.report()
            self.assertIn("\nnode.count=1\n", report)
            self.assertIn("\nnode.next_dv=", report)
        self.assertEqual(mj.action("rendezvous.remove_nodes"), "ok")
        report = mj.report()
        self.assertIn("\nnode.count=0\n", report)
        self.assertNotIn("node.next_in", report)
        mj.values["rendezvous.same_soi"] = "0"
        rev = mj.revision
        self.assertEqual(mj.action("rendezvous.hohmann"), "unavailable")
        self.assertEqual(mj.revision, rev + 1)
        self.assertIn("\nrendezvous.planner_error=%s\n" % OTHER_SOI.replace(" ", "%20"), mj.report())
        del mj.values["target.name"]
        self.assertEqual(mj.action("rendezvous.get_closer"), "unavailable")
        self.assertIn("\nrendezvous.planner_error=%s\n" % NO_TARGET.replace(" ", "%20"), mj.report())

    def test_krpc_client_end_to_end(self):
        krpc = krpc_client(self)
        from kspsim.krpcserver import KrpcServer

        sim = Simulator("orbit")
        sim.start()
        server = KrpcServer(sim, "127.0.0.1", 0, 0, context_port=0)
        sim.listeners.append(lambda scene: server.stop() if scene == "closed" else server.start())
        server.start()
        rpc_port, stream_port = server.rpc_port, server.stream_port

        def connect():
            return krpc.connect(name="test", address="127.0.0.1", rpc_port=rpc_port, stream_port=stream_port)

        def wait(pred, timeout=10.0):
            end = time.monotonic() + timeout
            while time.monotonic() < end:
                if pred():
                    return
                time.sleep(0.05)
            self.fail("timeout")

        conn = connect()
        try:
            sc = conn.space_center
            vessel = sc.active_vessel
            orbit = vessel.orbit
            body = orbit.body
            self.assertEqual((vessel.name, body.name, vessel.situation.name), ("Orbiter", "Kerbin", "orbiting"))
            self.assertAlmostEqual(orbit.apoapsis_altitude, 250_000, delta=5)
            self.assertAlmostEqual(orbit.periapsis_altitude, 80_000, delta=5)
            self.assertAlmostEqual(math.degrees(orbit.inclination), 0.4, places=6)
            name = conn.add_stream(getattr, vessel, "name")
            altitude = conn.add_stream(getattr, vessel.flight(body.reference_frame), "mean_altitude")
            wait(lambda: altitude() > 70_000)

            sim.set_manual_mode(True)
            sim.set_manual_values(pitch=35, heading=135, roll=-45, speed_mode=2, target_enabled=1, relative_up=3,
                                  relative_north=0, relative_east=4, node_enabled=1, node_dv=200, node_remaining=125,
                                  node_time=240, node_prograde=200, node_normal=0, node_radial=0)
            surface = vessel.flight(vessel.surface_reference_frame)
            self.assertEqual((surface.pitch, surface.heading, surface.roll), (35, 135, -45))
            self.assertEqual(vessel.control.speed_mode.name, "target")
            self.assertAlmostEqual(vessel.flight(vessel.target_speed_reference_frame).speed, 5)
            self.assertEqual(len(vessel.control.nodes), 1)
            self.assertEqual(vessel.control.nodes[0].remaining_delta_v, 125)
            # Node.orbit: the post-burn state at the node, in the frame of the current orbit (the HMI's dashed orbit)
            node = vessel.control.nodes[0]
            frame = body.non_rotating_reference_frame
            self.assertAlmostEqual(node.ut - sc.ut, 240, delta=1)
            self.assertEqual((node.prograde, node.normal, node.radial), (200, 0, 0))
            after = node.orbit
            self.assertEqual(after.body.name, "Kerbin")
            r = sim.reported()
            x, y, vx, vy = physics.propagate(r["position_x"], r["position_z"], r["velocity_x"], r["velocity_z"], 240)
            position = after.position_at(node.ut, frame)
            velocity = after.velocity_at(node.ut, frame)
            self.assertLess(math.dist(position, (x, 0, y)), 5_000)  # the node lies on the current orbit
            self.assertAlmostEqual(math.hypot(*velocity), math.hypot(vx, vy) + 200, delta=5)
            self.assertGreater(after.apoapsis_altitude, r["apoapsis"] + 100_000)  # a prograde burn raises Ap
            self.assertAlmostEqual(after.periapsis, after.periapsis_altitude + physics.RADIUS, delta=1)
            self.assertGreater(body.sphere_of_influence, 8e7)

            sim.set_manual_values(electric_charge=0, electric_capacity=200, liquid_fuel=10, liquid_capacity=100,
                                  monoprop_capacity=0, stage_number=1, stage_delta_v=450, stage_parts=3)
            resources = vessel.resources
            self.assertEqual(resources.amount("ElectricCharge"), 0)
            self.assertEqual(resources.max("ElectricCharge"), 200)
            self.assertAlmostEqual(resources.amount("LiquidFuel") / resources.max("LiquidFuel"), .1, places=6)
            self.assertEqual(resources.max("MonoPropellant"), 0)
            self.assertEqual(vessel.control.current_stage, 1)
            self.assertEqual(sorted(s.number for s in vessel.stages), [0, 1])
            # The target body is the Mun (ORBIT: its orbit, the closest approach and Mun encounters)
            mun = sc.target_body
            self.assertEqual((mun.name, mun.orbit.body.name), ("Mun", "Kerbin"))
            self.assertAlmostEqual(math.hypot(*mun.orbit.position_at(sc.ut, frame)), 12e6, delta=1)
            approach = after.next_closest_approach(mun.orbit)
            self.assertGreaterEqual(approach.ut, node.ut - 1)
            self.assertAlmostEqual(approach.distance, math.dist(approach.position(frame), approach.target_position(frame)),
                                   delta=1)
            self.assertTrue(math.isnan(orbit.time_to_soi_change))
            self.assertIsNone(orbit.next_orbit)
            self.assertIsNone(body.orbit)
            sim.set_manual_values(target_enabled=0, node_enabled=0, speed_mode=1)
            self.assertIsNone(sc.target_vessel)
            self.assertEqual(len(vessel.control.nodes), 0)
            sim.set_manual_mode(False)

            # The window's Maneuver node tab (Simulator.set_node, also --node): a node on the running flight model
            sim.set_node(150, 600)
            self.assertEqual(vessel.control.nodes[0].orbit.body.name, "Kerbin")
            ut = vessel.control.nodes[0].ut
            self.assertAlmostEqual(ut - sc.ut, 600, delta=1)
            time.sleep(0.3)
            self.assertEqual(vessel.control.nodes[0].ut, ut)  # a fixed UT: the node counts down
            sim.set_node(100, 400, normal=50, radial=-20)  # update: all three axes reach Node and Node.orbit
            node = vessel.control.nodes[0]
            self.assertEqual((node.prograde, node.normal, node.radial), (100, 50, -20))
            self.assertAlmostEqual(node.delta_v, math.sqrt(100 ** 2 + 50 ** 2 + 20 ** 2), places=6)
            before = sim.reported()
            r0, v0 = physics.propagate3(tuple(before["position_" + a] for a in "xyz"),
                                        tuple(before["velocity_" + a] for a in "xyz"), node.ut - sc.ut)
            velocity = node.orbit.velocity_at(node.ut, frame)
            self.assertAlmostEqual(abs(velocity[1]), 50, delta=1)  # the normal part leaves the planar orbit
            self.assertAlmostEqual(math.dist(velocity, v0), node.delta_v, delta=2)
            preview = sim.node_preview()
            self.assertAlmostEqual(preview["periapsis"], node.orbit.periapsis_altitude, delta=1)
            sim.set_node(None)  # delete: Node and Node.orbit disappear
            self.assertEqual(len(vessel.control.nodes), 0)
            self.assertIsNone(sim.node_preview())

            sim.set_vessel(name="Renamed")  # streamed: the HMI shows a rename at once
            wait(lambda: name() == "Renamed")

            # every scene the HMI has a view for is served on the UDP context channel; elsewhere no vessel
            with open(os.path.join(ROOT, "hmi-cpp", "src", "scenes.cpp"), encoding="utf-8") as f:
                views = re.findall(r'^        \{"(\w+)", "', f.read(), re.M)
            self.assertIn("space_center", views)
            for scene in views:
                sim.set_scene(scene)
                self.assertEqual(self.context(server.context_port), "KSPHMI/1 " + scene)
                self.assertIsNone(sc.active_vessel)
            sim.set_scene("flight")
            sim.load("escape")  # a new vessel: a client must re-open its streams on it
            wait(lambda: sc.active_vessel is not None and sc.active_vessel.name == "Voyager")
            self.assertGreater(sc.active_vessel.orbit.eccentricity, 1)
            self.assertEqual(sc.active_vessel.situation.name, "escaping")
        finally:
            conn.close()

        try:
            sim.set_scene("closed")  # KSP closed: the ports refuse connections
            self.assertRaises(OSError, connect)
            sim.set_scene("flight")  # the ports reopen; a client reconnects
            conn = connect()
            self.assertEqual(conn.space_center.active_vessel.name, "Voyager")
            conn.close()
        finally:
            server.stop()
            sim.stop()


def _point(v, pitch, heading, roll=0.0):
    """Steer the vessel to this attitude (degrees, NavBall), at rest."""
    f, t = physics.attitude_axes(pitch, heading, roll)
    v.forward, v.top, v.omega, v.steered = v.from_une(f), v.from_une(t), (0.0, 0.0, 0.0), True


def _sas_report(v):
    """A reported dict with a target and a maneuver node, so every SAS mode has a direction."""
    return dict(v.report(), target_enabled=1.0, target_up=0.3, target_north=-0.5, target_east=0.8,
                node_enabled=1.0, burn_up=0.2, burn_north=0.6, burn_east=-0.7)


class ShipReportTest(unittest.TestCase):
    """KSPSerialIO.Hmi's KSPHMI service as kspsim serves it: same text as the plugin, same rules as kRPC."""

    def test_editor_fixture_and_serial_navigation_are_separate_from_flight_controls(self):
        from kspsim import ships
        sample = ships.editor_sample(ships.ship("kerbal_x"), "actions")
        with open(os.path.join(ROOT, "hmi-cpp", "tests", "data", "editor_report_v1.txt"), encoding="utf-8") as file:
            self.assertEqual(ships.report_text(57, sample), file.read())
        sim = Simulator()
        sim.set_scene("vab")
        before_game = dict(sim.game)
        before_controls = dict(vars(sim.vessel.controls))
        self.assertIsNotNone(sim.vessel_for_board())
        sim.board_linked()
        sim.board_controls(physics.Controls())
        sim.board_controls(physics.Controls(sas=True, stage=True, throttle=1))
        self.assertEqual(sim.editor_mode, "actions")
        sim.board_controls(physics.Controls(sas=False))
        self.assertEqual(sim.editor_mode, "crew")
        sim.board_controls(physics.Controls(rcs=True))
        self.assertEqual(sim.editor_mode, "actions")
        sim.set_editor_mode("construction")
        sim.board_controls(physics.Controls(rcs=False))
        self.assertEqual(sim.editor_mode, "crew")  # S-030: three pages, CREW & CARGO entered on CREW
        sim.set_editor_mode("cargo")
        sim.board_controls(physics.Controls(sas=True))
        self.assertEqual(sim.editor_mode, "construction")  # never CREW <-> CARGO
        sim.set_editor_mode("cargo")
        self.assertEqual(sim.game, before_game)
        self.assertEqual(vars(sim.vessel.controls), before_controls)
        sim.board_linked()
        sim.board_controls(physics.Controls(sas=True, rcs=True))
        self.assertEqual(sim.editor_mode, "cargo")
        self.assertIn("editor=cargo,custom1", sim.ship_report())
        revision = sim.ship_revision
        sim.set_editor_group("sas")
        self.assertGreater(sim.ship_revision, revision)
        self.assertIn("editor=cargo,sas", sim.ship_report())

    def test_sample_matches_the_plugin_format_and_the_pi_fixture(self):
        from kspsim import ships
        # hmi-cpp/tests/data/ship_report_v1.txt is also the plugin formatter's expected output
        # (tools/plugin-shipreport-tests) and the Pi parser's input (hmi-cpp/tests/test_core.cpp)
        with open(os.path.join(ROOT, "hmi-cpp", "tests", "data", "ship_report_v1.txt"), encoding="utf-8", newline="") as f:
            golden = f.read()
        self.assertEqual(ships.report_text(57, ships.ship("kerbal_x")), golden)
        self.assertEqual(ships.escape("a b=c,d%"), "a%20b%3Dc%2Cd%25")
        self.assertEqual(ships.escape("Señal"), "Se%C3%B1al")
        self.assertEqual(ships.number(float("nan"), 2), "nan")
        self.assertEqual(ships.number(-0.001, 2), "0.00")

    def test_checklist_sample_matches_the_plugin_format_and_the_pi_fixture(self):
        from kspsim import ships
        # hmi-cpp/tests/data/ship_report_checklist.txt is also tools/plugin-shipreport-tests' expected output (plugin
        # 0.19.40.0) and the Pi parser's input (hmi-cpp/tests/test_core.cpp)
        with open(os.path.join(ROOT, "hmi-cpp", "tests", "data", "ship_report_checklist.txt"), encoding="utf-8",
                  newline="") as f:
            self.assertEqual(ships.report_text(58, ships.ship("checked")), f.read())
        self.assertNotIn("chk=", ships.report_text(57, ships.ship("kerbal_x")))  # an older plugin sends none

    def test_grounded_sample_fails_every_check_and_every_limit(self):
        from kspsim import ships
        text = ships.report_text(5, ships.ship("grounded"))
        checks = dict((c.split(":") + [""])[:2] for c in
                      [line for line in text.splitlines() if line.startswith("chk=")][0][4:].split(","))
        self.assertEqual(tuple(checks), ships.CHECKS)
        self.assertNotIn("ok", checks.values())
        limits = [line for line in text.splitlines() if line.startswith("lim=")][0][4:].split(",")
        self.assertEqual(tuple(item.split(":")[0] for item in limits), ships.LIMITS)
        for item in limits:
            used, limit = item.split(":")[1].split("/")
            self.assertGreater(float(used), float(limit), item)

    def test_samples_cover_pending_heavy_and_no_service(self):
        from kspsim import ships
        pending = ships.report_text(3, ships.ship("pending"))
        self.assertTrue(pending.endswith("engines=5\ndv=pending\n"), pending)
        self.assertNotIn("\nst=", pending)
        heavy = ships.report_text(4, ships.ship("heavy"))
        self.assertNotIn("funds=", heavy)  # sandbox
        launch = [line for line in heavy.splitlines() if line.startswith("st=")][0].split(",")
        self.assertLess(float(launch[3]), 1.0)  # the launch stage cannot leave the pad
        self.assertIsNone(ships.ship(""))
        with self.assertRaises(ValueError):
            ships.ship("saturn_v")

    def test_ksphmi_service_with_the_krpc_client(self):
        krpc = krpc_client(self)
        from kspsim.krpcserver import KrpcServer

        sim = Simulator("orbit")
        server = KrpcServer(sim, "127.0.0.1", 0, 0, context_port=0)
        server.start()

        def connect():
            return krpc.connect(name="test", address="127.0.0.1", rpc_port=server.rpc_port,
                                stream_port=server.stream_port)
        try:
            sim.set_scene("vab")
            self.assertEqual(KrpcTest.context(server.context_port), "KSPHMI/1 vab")
            conn = connect()
            try:
                rev = conn.ksphmi.revision()
                self.assertEqual(conn.ksphmi.ship_report(), sim.ship_report())
                self.assertTrue(conn.ksphmi.ship_report().startswith("v=1 rev=%d facility=vab name=Kerbal%%20X" % rev))
                sim.set_ship("heavy")  # every editor change is a new revision
                self.assertEqual(conn.ksphmi.revision(), rev + 1)
                self.assertIn("name=Heavy%20Lifter", conn.ksphmi.ship_report())
                self.assertEqual(conn.ksphmi.revision(), rev + 1)  # polling alone changes nothing
                # The HMI keyboard: T (SAS) next editor screen, R (RCS) previous, as the board in the VAB
                self.assertEqual(sim.editor_mode, "construction")
                conn.ksphmi.press("SAS")
                self.assertEqual(sim.editor_mode, "actions")
                conn.ksphmi.press("RCS")
                conn.ksphmi.press("RCS")
                self.assertEqual(sim.editor_mode, "crew")  # S-030: CREW & CARGO is one page, entered on CREW
                self.assertEqual(conn.ksphmi.revision(), rev + 4)  # every mode change is a new report
                with self.assertRaises(Exception):
                    conn.ksphmi.press("STAGE")
                sim.set_scene("flight")  # GameScene.Editor: kRPC refuses the call elsewhere
                with self.assertRaises(Exception) as err:
                    conn.ksphmi.revision()
                self.assertIn("not available in game scene", str(err.exception))
                control = conn.space_center.active_vessel.control  # in flight T / R toggle the vessel's SAS / RCS
                for flag in ("sas", "rcs", "gear", "lights", "brakes"):
                    before = getattr(control, flag)
                    setattr(control, flag, not before)
                    self.assertEqual(getattr(control, flag), not before)
                    self.assertEqual(sim.game[flag], not before)
                control.toggle_action_group(0)  # key 0 = custom group 10
                self.assertTrue(sim.game_groups >> 10 & 1)
                control.sas_mode = conn.space_center.SASMode.prograde
                self.assertEqual(sim.sas_mode, 2)
                # KSPHMIFlight: held keys and the one-shot throttle keys (Z / X / Shift / Ctrl)
                flight = conn.ksphmi_flight
                flight.set_axes(-1, 0, 2, 0, 0, 0.5)
                self.assertEqual(sim.keyboard_axes, (-1.0, 0.0, 1.0, 0.0, 0.0, 0.5))
                flight.set_throttle(1)
                self.assertEqual(sim.manual.throttle, 1.0)
                flight.nudge_throttle(-0.25)
                self.assertAlmostEqual(sim.manual.throttle, 0.75, places=5)
                self.assertTrue(flight.vessel_shape().startswith("v=1 rev=12 parts=3\n"))  # the shared fixture
                self.assertEqual(flight.vessel_state(), "v=1 rev=12\ns=-1:30,48:20,-1:93\n")
                # The wireframe (plugin 0.19.10.0): the Kerbal X fixture, the HMI's --demo vessel, byte for byte.
                data = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "hmi-cpp", "tests", "data")
                with open(os.path.join(data, "vessel_wire_kerbal_x_v1.txt"), encoding="utf-8") as f:
                    self.assertEqual(flight.vessel_wire(), f.read().replace("\r\n", "\n"))
                wire_state = flight.vessel_wire_state()
                self.assertTrue(wire_state.startswith("v=1 rev=1 parts=64 engines=8\ns="), wire_state[:40])
                # The 3D model (plugin 0.19.13.0): the manifest, then every key it names; "" for an unknown key.
                manifest = flight.vessel_model()
                self.assertTrue(manifest.startswith("v=1 rev=1 parts=64 instances="), manifest[:60])
                bundle = vesselmodel.fixture()
                for _, key, _, textures in bundle.instances()[:3]:
                    self.assertEqual(flight.vessel_model_mesh(key), bundle.meshes[key])
                    for t in textures:
                        if t != "-":
                            self.assertEqual(flight.vessel_model_texture(t), bundle.textures[t])
                self.assertEqual(flight.vessel_model_mesh("0123456789abcdef"), "")
                sim.set_scene("sph")
                self.assertEqual(conn.ksphmi.revision(), rev + 4)
                conn.ksphmi.press("SAS")  # the SPH ignores presses, like KSPSerialIO.Hmi
                self.assertEqual(sim.editor_mode, "crew")
                sim.set_ship("")  # as without KSPSerialIO.Hmi.dll: the service is gone
                with self.assertRaises(Exception):
                    conn.ksphmi.revision()
            finally:
                conn.close()
            conn = connect()  # a new client no longer even sees the service
            try:
                self.assertFalse(hasattr(conn, "ksphmi"))
            finally:
                conn.close()
        finally:
            server.stop()


class AttitudeTest(unittest.TestCase):
    def test_axes_and_angles_round_trip_and_match_the_rotation(self):
        for p, h, r in ((0, 0, 0), (12, 90, -25), (-40, 300, 170), (89.9, 45, 10), (90, 90, 0), (-90, 200, 0)):
            f, t = physics.attitude_axes(p, h, r)
            p2, h2, r2 = physics.attitude_angles(f, t)
            f2, t2 = physics.attitude_axes(p2, h2, r2)
            for a, b in zip(f + t, f2 + t2):
                self.assertAlmostEqual(a, b, places=6, msg=(p, h, r))
            q = physics.attitude_rotation(p2, h2, r2)
            x, y, z, w = q  # the rotation maps the vessel's forward axis (0, 1, 0) to f
            fq = (2 * (x * y - w * z), 1 - 2 * (x * x + z * z), 2 * (y * z + w * x))
            for a, b in zip(f, fq):
                self.assertAlmostEqual(a, b, places=6)

    def test_unsteered_vessel_follows_the_guidance(self):
        v = physics.scenario("pad")
        self.assertAlmostEqual(v.attitude()[0], 90.0)
        v.apply_controls(physics.Controls(throttle=1.0))
        v.step(60)
        self.assertFalse(v.steered)
        ux, uy = v.guidance_direction()
        self.assertEqual(v.thrust_direction(), (ux, uy))

    def test_sas_slews_to_every_mode_and_settles(self):
        for mode in range(2, 11):
            v = physics.scenario("orbit")
            _point(v, -30, 300)  # at least 10 degrees from every target
            errors, rates = [], []
            for _ in range(int(30 / 0.1)):
                v.autopilot = v.sas_target(mode, _sas_report(v))
                self.assertIsInstance(v.autopilot, tuple, physics.SAS_MODES[mode - 1])
                v.step(0.1)
                errors.append(v.sas_error)
                rates.append(math.sqrt(sum(w * w for w in v.omega)))
            name = physics.SAS_MODES[mode - 1]
            self.assertGreater(errors[0], 10, name)
            self.assertLess(errors[10], errors[0], name)
            self.assertTrue(all(b <= a + 0.05 for a, b in zip(errors, errors[1:]) if a > 2), name)  # no overshoot
            self.assertLess(max(errors[-50:]), 0.5, name)  # settled for the last 5 s
            self.assertLess(max(rates), physics.SAS_RATE * 1.01, name)
            self.assertLess(rates[0], physics.SAS_RATE / 2, name)  # eases in

    def test_sas_mode_directions(self):
        v = physics.scenario("orbit")  # at periapsis: velocity horizontal and eastward
        r = _sas_report(v)
        for mode, (pitch, heading) in ((2, (0, 90)), (3, (0, 270)), (4, (0, 180)), (5, (0, 0)), (6, (-90, None)),
                                       (7, (90, None))):
            d = v.to_une(v.sas_target(mode, r))
            self.assertAlmostEqual(math.degrees(math.asin(d[0])), pitch, places=3)
            if heading is not None:
                self.assertAlmostEqual(math.degrees(math.atan2(d[2], d[1])) % 360, heading, places=3)
        self.assertEqual(v.sas_target(1, r), physics.HOLD)
        self.assertEqual(v.sas_target(8, v.report()), physics.HOLD)   # no target
        self.assertEqual(v.sas_target(10, v.report()), physics.HOLD)  # no node

    def test_stability_assist_stops_and_holds(self):
        v = physics.scenario("orbit")
        _point(v, 10, 30, 5)
        v.omega = (0.2, -0.1, 0.05)
        v.autopilot = physics.HOLD
        for _ in range(50):
            v.step(0.1)
        self.assertLess(math.sqrt(sum(w * w for w in v.omega)), 1e-6)
        held = v.forward
        for _ in range(20):
            v.step(0.1)
        for a, b in zip(held, v.forward):
            self.assertAlmostEqual(a, b, places=9)

    def test_stick_rotates_the_vessel(self):
        for axis, index, sign in (("pitch", 0, 1), ("yaw", 1, 1), ("roll", 2, 1)):
            v = physics.scenario("orbit")
            _point(v, 0, 90, 0)
            v.steered = False  # the stick alone takes over from the guidance
            start = v.attitude()
            v.apply_controls(physics.Controls(**{axis: 1.0}))
            for _ in range(10):
                v.step(0.1)
            self.assertTrue(v.steered)
            moved = v.attitude()
            delta = (moved[index] - start[index] + 180) % 360 - 180
            self.assertGreater(delta * sign, 5, axis)
            v.apply_controls(physics.Controls())
            for _ in range(60):
                v.step(0.1)
            self.assertLess(math.sqrt(sum(w * w for w in v.omega)), 0.01, axis)  # damped without SAS

    def test_thrust_follows_the_attitude_once_steered(self):
        v = physics.scenario("orbit")
        _point(v, 90, 90)  # radial out
        v.apply_controls(physics.Controls(throttle=1.0))
        vs0 = v.vertical_speed
        v.step(5)
        self.assertGreater(v.vertical_speed - vs0, 0.9 * physics.MAX_ACCEL * 5 - 20)
        w = physics.scenario("orbit")
        _point(w, 0, 180)  # normal: out of the plane, no effect on the planar orbit
        el = w.elements()
        w.apply_controls(physics.Controls(throttle=1.0))
        w.step(5)
        self.assertAlmostEqual(w.elements().apoapsis, el.apoapsis, delta=1.0)

    def test_simulator_sas_normal_reaches_the_board_and_krpc_values(self):
        sim = Simulator("orbit")
        sim.set_game(sas=True)
        sim.sas_mode = 4  # normal
        with self.assertLogs("kspsim", "INFO") as logs:
            for _ in range(400):
                sim.step_vessel(0.05)
        text = "\n".join(logs.output)
        self.assertIn("SAS on, mode normal", text)
        self.assertIn("SAS normal: on target", text)
        r = sim.reported()
        self.assertAlmostEqual(r["pitch"], 0, delta=1)
        self.assertAlmostEqual(r["heading"], 180, delta=1)
        f = _fields(sim)
        self.assertAlmostEqual(f["Heading"], 180, delta=1)
        self.assertAlmostEqual(f["Pitch"], 0, delta=1)
        self.assertEqual(f["NavballSASMode"] & 0x0F, 4)
        self.assertAlmostEqual(f["NormalHeading"] / 50, 180, delta=1)
        self.assertAlmostEqual(f["ProgradeHeading"] / 50, 90, delta=1)
        sim.set_game(sas=False)
        with self.assertLogs("kspsim", "INFO") as logs:
            sim.step_vessel(0.05)
        self.assertIn("SAS off", "\n".join(logs.output))


class ReduxOrbitTest(unittest.TestCase):
    """KSP2ORB1 v1 (docs/hmi.rst "KSP 2 Redux source"): the encoder against the fixtures the HMI's parser reads
    (hmi-cpp/tests/data/redux_orb1_*_v1.txt, from the KSP2 workbench's spec) and the UDP responder."""

    @staticmethod
    def fixture(name):
        with open(os.path.join(ROOT, "hmi-cpp", "tests", "data", name), encoding="ascii", newline="") as f:
            return f.read().rstrip("\r\n")

    def test_golden_bodies_round_trip(self):
        from kspsim import redux
        for name in ("redux_orb1_v1.txt", "redux_orb1_maneuver_v1.txt"):
            body = self.fixture(name)
            self.assertEqual(redux.encode_body(redux.decode_body(body)), body, name)
        golden = redux.decode_body(self.fixture("redux_orb1_v1.txt"))
        self.assertEqual((golden["body"], golden["mu"], golden["target"]["name"]), ("Kerbin", 3531600000000.0, "Mun"))
        self.assertNotIn("maneuver", golden)
        self.assertEqual(golden["encounters"][0]["center"], (-8000000.0, 8000000.0, 0.0))
        self.assertEqual(redux.encode_body(None), "-")
        self.assertIsNone(redux.decode_body("-"))

    def test_numbers_use_the_csharp_round_trip_format(self):
        from kspsim import redux
        cases = {1000.5: "1000.5", -358.8: "-358.8", 3531600000000.0: "3531600000000", 1e-05: "1E-05",
                 1.5e20: "1.5E+20", 1e15: "1E+15", -2.5e300: "-2.5E+300", -0.0: "0", 0.1: "0.1", 1e-300: "1E-300"}
        for value, text in cases.items():
            self.assertEqual(redux.number(value), text)
            self.assertEqual(float(text), value)
        for bad in (float("nan"), float("inf")):
            with self.assertRaises(ValueError):
                redux.number(bad)
        self.assertEqual(redux.hexname("Mun"), "4d756e")
        self.assertEqual(redux.hexname(""), "-")
        golden = self.fixture("redux_orb1_v1.txt")
        for bad in (golden + " 0", golden + " ", golden.replace(" 6 ", " 8 ", 1), golden.replace("4b657262696e", "4B657262696E"),
                    golden[:-2], "1 - 1 0 0 0 0 0 0 0 0"):
            with self.assertRaises(ValueError):
                redux.decode_body(bad)

    def test_responder_reports_the_simulated_orbit_in_the_zup_frame(self):
        import socket
        from kspsim import redux

        sim = Simulator("orbit")
        sim.set_manual_mode(True)
        sim.set_manual_values(target_enabled=1, node_enabled=1, node_time=240, node_prograde=600, node_normal=0,
                              node_radial=0)
        server = redux.ReduxOrbitServer(sim, "127.0.0.1", 0)
        server.start()
        try:
            def ask(request):
                with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
                    sock.settimeout(1.0)
                    sock.sendto(request, ("127.0.0.1", server.port))
                    try:
                        return sock.recv(8192).decode("ascii")
                    except socket.timeout:
                        return None
            answer = ask(b"KSP2ORB1 42")
            self.assertTrue(answer.startswith("KSP2ORB1 42 "), answer)
            self.assertLessEqual(len(answer), 4096)
            report = redux.decode_body(answer[len("KSP2ORB1 42 "):])
            r = sim.reported()
            self.assertEqual(report["body"], "Kerbin")
            self.assertEqual(report["position"], redux.zup([r["position_" + a] for a in "xyz"]))
            self.assertEqual(report["velocity"], redux.zup([r["velocity_" + a] for a in "xyz"]))
            self.assertEqual(report["position"][2], 0.0)  # the equatorial orbit lies in Zup's x/y plane
            self.assertEqual(report["target"]["name"], "Mun")
            self.assertTrue(report["target"]["body"])
            self.assertTrue(report["approach"]["planned"])  # on the post-burn patch, as with a node in KSP
            self.assertAlmostEqual(report["maneuver"]["ut"], sim.ut + 240)
            self.assertEqual(report["maneuver"]["soi"], physics.SOI_RADIUS)
            for e in report["encounters"]:
                self.assertEqual((e["body"], e["soi"]), ("Mun", 2_429_559.1))
                self.assertAlmostEqual(math.dist(e["position"], (0, 0, 0)), e["soi"], delta=10)
            # Malformed or other requests get no reply, as from the plugin.
            for request in (b"KSP2ORB1", b"KSP2ORB1 x", b"KSP2ORB1 12345678901234567", b"KSP2ORB1 1 2", b"KSP2HMI2 1"):
                self.assertIsNone(ask(request), request)
            sim.set_scene("vab")
            self.assertEqual(ask(b"KSP2ORB1 7"), "KSP2ORB1 7 -")
        finally:
            server.stop()


class CameraChannelTest(unittest.TestCase):
    """The camera channel stand-in (tools/kspsim/cameras.py): its texts equal the plugin's fixture, and a client gets
    the list, then frames of the asked camera, size and format only after asking."""

    def test_fixture(self):
        from kspsim import cameras
        with open(os.path.join(ROOT, "hmi-cpp", "tests", "data", "camera_stream_v1.txt"), encoding="utf-8") as f:
            fixture = f.read().replace("\r\n", "\n")
        text = (cameras.list_text("Kerbal X", cameras.SAMPLE)
                + cameras.frame_header("4100200300:dock:0", 7, 4, 2, False, 1.25, 12, 16) + "\n"
                + "hex " + cameras.colour_bar_hex() + "\n"
                + cameras.status("paused", "not in flight") + "\n")
        self.assertEqual(text, fixture)
        r = cameras.parse_request("v1 want id=4100200300%3Adock%3A0 fps=60 w=5000 h=7 z=0")
        self.assertEqual((r["id"], r["fps"], r["w"], r["h"], r["z"]), ("4100200300:dock:0", 15, 960, 36, False))
        self.assertTrue(cameras.parse_request("v1 stop")["stop"])
        self.assertIsNone(cameras.parse_request("v2 want"))

    def test_stream(self):
        import socket
        import struct
        import zlib
        from kspsim import cameras
        server = cameras.CameraServer("127.0.0.1", 0)
        server.start()
        try:
            c = socket.create_connection(("127.0.0.1", server.port), timeout=5)
            buf = b""

            def message():
                nonlocal buf
                while True:
                    if len(buf) >= 7:
                        n = struct.unpack("<I", buf[3:7])[0]
                        if len(buf) >= 7 + n:
                            kind, payload, buf = buf[2:3].decode(), buf[7:7 + n], buf[7 + n:]
                            return kind, payload
                    data = c.recv(65536)
                    self.assertTrue(data)
                    buf += data

            kind, payload = message()
            self.assertEqual(kind, "L")
            self.assertTrue(payload.decode().startswith("v1 cameras=3 vessel=Kerbal%20X\n"))
            self.assertEqual(message(), ("S", b"v1 status idle"))
            c.sendall(b"v1 want id=4100200301%3Aclaw%3A0 fps=15 w=160 h=90 z=1\n")
            while True:
                kind, payload = message()
                if kind == "F":
                    break
            head, _, pixels = payload.partition(b"\n")
            words = dict(w.split("=", 1) for w in head.decode().split()[2:])
            self.assertEqual((words["id"], words["w"], words["h"], words["fmt"]), ("4100200301%3Aclaw%3A0", "160", "90", "rgb565z"))
            self.assertEqual(int(words["bytes"]), len(pixels))
            self.assertEqual(len(zlib.decompress(pixels)), 160 * 90 * 2)
            c.close()
            # Two HMIs at once (the Pi and the Mac): both get the list.
            a = socket.create_connection(("127.0.0.1", server.port), timeout=5)
            b = socket.create_connection(("127.0.0.1", server.port), timeout=5)
            for s in (a, b):
                head = s.recv(7)
                self.assertEqual(head[:3], b"KCL")
                s.close()
        finally:
            server.stop()


if __name__ == "__main__":
    unittest.main()


def _free_ports(n: int, udp_too: bool = False) -> list:
    """n consecutive-free-looking ports from the OS (bound and released; good enough for local tests)."""
    import socket
    socks, ports = [], []
    for _ in range(n):
        s = socket.socket()
        s.bind(("127.0.0.1", 0))
        socks.append(s)
        ports.append(s.getsockname()[1])
    for s in socks:
        s.close()
    return ports


class KrpcProtoTest(unittest.TestCase):
    """kspsim's stdlib kRPC codec (krpcproto.py) writes what the generated KRPC_pb2 writes and reads it back."""

    def test_round_trips_and_generated_bytes(self):
        from kspsim.krpcproto import K
        from kspsim.krpcserver import services_message
        r = K.Response()
        r.results.add(value=b"\x01")
        r.results.add().error.CopyFrom(K.Error(service="S", name="N", description="d"))
        r.results.add(is_null=True)
        back = K.Response()
        back.ParseFromString(r.SerializeToString())
        self.assertEqual(back, r)
        self.assertTrue(back.results[1].HasField("error") and not back.results[0].HasField("error"))
        self.assertEqual(back.results[1].error.description, "d")
        call = K.ProcedureCall(service="SpaceCenter", procedure="get_UT")
        call.arguments.add(position=1, value=b"ab")
        parsed = K.ProcedureCall()
        parsed.ParseFromString(call.SerializeToString())
        self.assertEqual((parsed.procedure, parsed.arguments[0].position, parsed.arguments[0].value), ("get_UT", 1, b"ab"))
        try:
            from krpc.schema import KRPC_pb2 as G  # the generated classes, where krpc is installed (the venv)
        except ImportError:  # also when krpc is only the tools/krpc namespace directory
            self.skipTest("no krpc package to compare with")
        for msg, typ in ((services_message(True), G.Services), (r, G.Response), (call, G.ProcedureCall)):
            g = typ()
            g.ParseFromString(msg.SerializeToString())
            self.assertEqual(g.SerializeToString(), msg.SerializeToString(), typ.__name__)
        u = K.StreamUpdate()
        u.results.add(id=7).result.CopyFrom(K.ProcedureResult(value=b"zz"))
        g = G.StreamUpdate()
        g.ParseFromString(u.SerializeToString())
        self.assertEqual((g.results[0].id, g.results[0].result.value), (7, b"zz"))
        s = G.Procedure(name="P", game_scenes=[1, 2])
        k = K.Procedure()
        k.ParseFromString(s.SerializeToString())
        self.assertEqual(list(k.game_scenes), [1, 2])


class BodiesTest(unittest.TestCase):
    """KSPHMIBodies from the HMI's own bundled art, in the plugin's formats (hmi-cpp's parsers' rules)."""

    bodies = None

    @classmethod
    def setUpClass(cls):
        from kspsim import bodies
        cls.b = bodies.Bodies()  # the shared store: made once (or read from the disk cache)
        assert cls.b.wait(120), "the looks were not ready in time"

    def test_formats(self):
        import base64
        from kspsim import bodies
        b = self.b
        words = b.list().split()
        self.assertEqual(words[:3], ["v1", "512", "256"])
        self.assertEqual([w.partition("=")[0] for w in words[3:]], ["Kerbin", "Mun", "Minmus", "Sun"])
        for item in words[3:]:
            name, _, hash_ = item.rpartition("=")
            look = b.look(name).split()
            self.assertEqual((look[0], look[3]), ("v1", hash_))
            self.assertEqual(len(base64.b64decode(look[4])), 512 * 256 * 3)
        self.assertEqual(b.look("Jool"), "")
        names = []
        for item in b.details().split()[1:]:
            name, _, info = item.rpartition("=")
            name = name.replace("%23", "#").replace("%3A", ":")
            names.append(name)
            size, hash_, total = info.split(":")
            data = b""
            while len(data) < int(total):
                part = b.detail_part(name, hash_, len(data)).split()
                self.assertEqual((part[0], part[1], int(part[2]), int(part[3])), ("v2", hash_, int(total), len(data)), name)
                data += base64.b64decode(part[4])
            self.assertEqual(bodies.fnv1a(data), hash_)
            self.assertTrue(data.startswith(b"\x89PNG"))
            self.assertEqual(size, "1024x512" if "#" not in name else "512x256")
        self.assertIn("Kerbin#normal", names)
        self.assertFalse(any("#clouds" in n for n in names))  # the illustrations carry their clouds
        self.assertEqual(b.detail_part("Kerbin", "00000000", 0), "")
        relief = b.relief("Mun").split()
        self.assertEqual(relief[:4], ["v1", "relief", "Mun", "256"])
        self.assertEqual(len(base64.b64decode(relief[7])), 256 * 128 * 2)
        self.assertEqual(b.relief("Sun"), "v1 none")
        self.assertEqual(b.clouds(10.0), "v1 clouds 10\n")
        art = b.game_art()
        atlas = next(line.split() for line in art.splitlines() if line.startswith("atlas "))
        part = b.game_art_part(atlas[1], atlas[4], 0).split()
        self.assertEqual(len(base64.b64decode(part[4])), int(atlas[5]))

    def test_the_look_is_the_bundled_illustration(self):
        """The served Kerbin is hmi-cpp/assets/bodies/kerbin.bmp unwrapped: at longitude 0 / latitude 0 the map shows
        the disc's centre, and the small look matches the illustration over the front hemisphere (no noise planet)."""
        import base64
        from kspsim import bodies
        sw, sh, src = bodies.read_bmp(os.path.join(bodies.ART, "kerbin.bmp"))
        rgb = base64.b64decode(self.b.look("Kerbin").split()[4])
        w, h = bodies.LOOK_W, bodies.LOOK_H
        errors = []
        for lat in range(-40, 41, 10):
            for lon in range(-60, 61, 10):
                x, y = int((lon + 180) / 360 * w), int((90 - lat) / 180 * h)
                px = math.cos(math.radians(lat)) * math.sin(math.radians(lon) * 0.7) * 0.92
                py = math.sin(math.radians(lat) * 0.9) * 0.92
                sx, sy = int((0.5 + 0.466 * px) * sw), int((0.5 - 0.466 * py) * sh)
                a, b = (y * w + x) * 3, (sy * sw + sx) * 3
                # same hue family: compare chromaticity, the brightness carries the illustration's light taken out
                ca, cb = rgb[a:a + 3], src[b:b + 3]
                errors.append(sum(abs(ca[k] / (sum(ca) + 1) - cb[k] / (sum(cb) + 1)) for k in range(3)))
        self.assertLess(sorted(errors)[len(errors) // 2], 0.06)
        # oceans and land both present, and the sea is glossy in the RGBA detail PNG
        blue = sum(1 for i in range(0, len(rgb), 3) if rgb[i + 2] > rgb[i] + 35)
        self.assertTrue(0.3 < blue / (w * h) < 0.85, blue / (w * h))
        info = dict(item.rpartition("=")[::2] for item in self.b.details().split()[1:])
        hash_ = info["Kerbin"].split(":")[1]
        head = base64.b64decode(self.b.detail_part("Kerbin", hash_, 0).split()[4])
        self.assertEqual(head[25], 6)  # PNG colour type RGBA: the gloss mask

    def test_relief_follows_the_art(self):
        """Kerbin's relief: sea floor under the art's open sea, land above 0 under its continents."""
        import base64
        import struct as st
        from kspsim import bodies
        words = self.b.relief("Kerbin").split()
        w, hgt = int(words[3]), int(words[4])
        heights = st.unpack("<%dh" % (w * hgt), base64.b64decode(words[7]))
        rgb = base64.b64decode(self.b.look("Kerbin").split()[4])
        sea = bodies.water_mask(rgb)
        agree = n = 0
        for y in range(10, hgt - 10):
            for x in range(w):
                i = (y * 2 * bodies.LOOK_W + x * 2)
                if sea[i]:
                    n += 1
                    agree += heights[y * w + x] < 0
        self.assertGreater(agree / n, 0.85)


class ScenarioTest(unittest.TestCase):
    """Every registered scenario loads, and the ones with a feature set it up."""

    def test_every_scenario(self):
        from kspsim import scenarios
        from kspsim.krpcserver import KrpcServer, path_events
        sim = Simulator("orbit")
        sim.server = KrpcServer(sim, "127.0.0.1", 0, 0, context_port=0)
        for name in scenarios.names():
            scenarios.apply(sim, name)
            self.assertEqual(sim.scenario_name, name)
        self.assertIn("docking", scenarios.HOOKS)
        scenarios.apply(sim, "mun_transfer")
        r = sim.reported()
        self.assertTrue(r["node_enabled"] and r["target_enabled"])
        pos, vel = physics.maneuver_state(r)
        self.assertIn("soi", path_events(sim.ut + r["node_time"], pos, vel))
        scenarios.apply(sim, "descent")
        self.assertTrue(scenarios.descent_text(sim).startswith("v1 source=path "))
        self.assertIn(" terrain=51a51a51 ", scenarios.descent_text(sim))
        scenarios.apply(sim, "eva")
        self.assertEqual(sim.vessel_type, "eva")
        scenarios.apply(sim, "contracts")
        self.assertEqual([label for _, label in sim.pending_events()],
                         ["contract 2101 completed", "contract 2103 failed"])
        scenarios.apply(sim, "tracking_station")
        self.assertEqual((sim.scene, len(sim.fleet), sim.pending_events()), ("tracking_station", 6, []))
        with self.assertRaises(ValueError):
            scenarios.apply(sim, "no_such")


class PiScreenSwitchTest(unittest.TestCase):
    """The control page's "Pi screen: GAME / SIMULATOR" switch (--pi-source-file): it writes ksphmi's source.toml
    over HTTP and shows what ksphmi applied (source.applied, written here as ksphmi would)."""

    def test_page_button_writes_the_choice_and_reads_back_the_hmi(self):
        import json
        import shutil
        import tempfile
        import urllib.error
        import urllib.request
        from kspsim.webcontrol import PAGE, WebControl
        tmp = tempfile.mkdtemp(prefix="kspsim-pi-screen-")
        self.addCleanup(shutil.rmtree, tmp, True)
        control_file = os.path.join(tmp, "ksphmi", "source.toml")
        web = WebControl(Simulator("orbit"), None, "127.0.0.1", 0, pi_source_file=control_file)
        web.start()
        self.addCleanup(web.stop)
        base = "http://127.0.0.1:%d" % web.port

        def state():
            with urllib.request.urlopen(base + "/api/state", timeout=5) as r:
                return json.load(r)["pi_screen"]

        def post(value):
            req = urllib.request.Request(base + "/api/action", json.dumps({"action": "pi_screen", "value": value}).encode(),
                                         {"Content-Type": "application/json"})
            try:
                with urllib.request.urlopen(req, timeout=5) as r:
                    return r.status, json.load(r)
            except urllib.error.HTTPError as e:
                return e.code, json.load(e)

        self.assertIn('data-piscreen="sim"', PAGE)
        self.assertIn('data-piscreen="game"', PAGE)
        first = state()
        self.assertEqual((first["available"], first["requested"], first["applied"]), (True, "game", ""))
        self.assertFalse(os.path.exists(control_file))  # nothing chosen yet: ksphmi's default, the game

        status, reply = post("sim")
        self.assertEqual(status, 200, reply)
        self.assertIn("SIMULATOR", reply["message"])
        with open(control_file, encoding="utf-8") as f:
            self.assertIn('source = "sim"', f.read())
        self.assertEqual((state()["requested"], state()["applied"]), ("sim", ""))  # ksphmi has not answered
        with open(os.path.join(tmp, "ksphmi", "source.applied"), "w", encoding="utf-8") as f:
            f.write('# written by ksphmi\nsource = "sim"\napplied = 1764870000\npid = 4242\n')
        s = state()
        self.assertEqual((s["requested"], s["applied"], s["applied_at"], s["pid"]), ("sim", "sim", 1764870000.0, "4242"))

        self.assertEqual(post("game")[0], 200)
        with open(control_file, encoding="utf-8") as f:
            self.assertIn('source = "game"', f.read())
        self.assertEqual(state()["requested"], "game")
        self.assertEqual(post("both")[0], 400)
        self.assertEqual(state()["requested"], "game")
        self.assertFalse(os.path.exists(control_file + ".tmp"))

    def test_without_the_option_the_page_has_no_pi_screen_switch(self):
        from kspsim.webcontrol import Control
        control = Control(Simulator("orbit"))
        self.assertEqual(control.state()["pi_screen"], {"available": False})
        with self.assertRaises(ValueError):
            control.act({"action": "pi_screen", "value": "sim"})


class WebControlTest(unittest.TestCase):
    """kspsim headless with its web control page, as kspsim-web.service runs it on the Pi: a separate python
    WITHOUT site-packages (-S: no krpc / protobuf, as on the Pi), driven over HTTP; the stock krpc client checks
    what the scenario switch changed in the kRPC answers and the UDP context."""

    def test_public_host_names_and_non_finite_numbers_are_refused(self):
        import http.client
        import json
        from kspsim.webcontrol import WebControl
        web = WebControl(Simulator("orbit"), None, "127.0.0.1", 0)
        web.start()
        self.addCleanup(web.stop)

        def post(body, host):
            c = http.client.HTTPConnection("127.0.0.1", web.port, timeout=5)
            self.addCleanup(c.close)
            c.request("POST", "/api/action", body, {"Content-Type": "application/json", "Host": host,
                                                    "Origin": "http://" + host})
            return c.getresponse().status

        pause = json.dumps({"action": "pause", "value": True})
        for host in ("127.0.0.1:8090", "[::1]:8090", "localhost", "cockpit.local:8090", "cockpit"):
            self.assertEqual(post(pause, host), 200, host)
        self.assertEqual(post(pause, "evil.example"), 403)  # DNS rebinding
        for bad in ('{"action":"node","value":NaN}', '{"action":"warp","value":1e999}',
                    '{"action":"node","value":1e999}', '{"action":"throttle","value":"nan"}'):
            self.assertEqual(post(bad, "localhost"), 400, bad)

    def test_page_sends_every_skin_by_name_on_the_context_channel(self):
        """The eight skin buttons and 'config' all use the 'skin' action (the context reply's skin field), never the
        numpad remote's skin key: the HMI lets the latest request win, and a remote key holds until the context
        value changes, so the mixed page left terminal / bit8 / bit16 / config dead after one numbered button."""
        import json
        import urllib.error
        import urllib.request
        from kspsim.sim import SKINS
        from kspsim.webcontrol import PAGE, WebControl
        sim = Simulator("orbit")
        web = WebControl(sim, None, "127.0.0.1", 0)
        web.start()
        self.addCleanup(web.stop)
        base = "http://127.0.0.1:%d" % web.port

        def state():
            with urllib.request.urlopen(base + "/api/state", timeout=5) as r:
                return json.load(r)

        def post(action):
            req = urllib.request.Request(base + "/api/action", json.dumps(action).encode(),
                                         {"Content-Type": "application/json"})
            try:
                with urllib.request.urlopen(req, timeout=5) as r:
                    return r.status
            except urllib.error.HTTPError as e:
                with e:
                    return e.code

        self.assertNotIn("'data-remote': 'skin'", PAGE)
        self.assertNotIn('data-remote="skin"', PAGE)
        self.assertIn("s.choices.skins.slice(1).concat([''])", PAGE)  # every named skin, then config
        self.assertIn("if (s.skin === n) b.className = 'on'", PAGE)  # the active one is lit, config too
        self.assertIn("act({ action: 'skin', value: d.skin })", PAGE)
        self.assertEqual(state()["choices"]["skins"], list(SKINS))
        for skin in SKINS[1:] + ("",):
            self.assertEqual(post({"action": "skin", "value": skin}), 200)
            self.assertEqual((sim.skin, state()["skin"]), (skin, skin))
        self.assertEqual(post({"action": "skin", "value": "chrome"}), 400)
        self.assertEqual(sim.remote["skins"], 0)  # no remote key was pressed for any of them
        # The numpad path stays in the API for tests of the HMI's remote keys.
        self.assertEqual(post({"action": "remote", "key": "skin", "value": 3}), 200)
        self.assertEqual((sim.remote["skin"], sim.remote["skins"], sim.skin), (3, 1, ""))

    def test_headless_kspsim_switches_scenarios_from_the_web(self):
        import json
        import socket
        import subprocess
        import tempfile
        import urllib.error
        import urllib.request
        krpc = krpc_client(self)
        rpc, stream, context, web = _free_ports(4)
        tmp = tempfile.mkdtemp(prefix="kspsim-web-")
        proc = subprocess.Popen(
            [sys.executable, "-S", "-m", "kspsim", "--no-board", "--headless", "--seconds", "60", "--status-period", "30",
             "--address", "127.0.0.1", "--rpc-port", str(rpc), "--stream-port", str(stream), "--context-port",
             str(context), "--web-port", str(web), "--web-host", "127.0.0.1", "--scenario", "orbit"],
            cwd=os.path.dirname(HERE), env=dict(os.environ, KSPSIM_LOG=os.path.join(tmp, "kspsim.log")),
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        base = "http://127.0.0.1:%d" % web

        def state():
            with urllib.request.urlopen(base + "/api/state", timeout=5) as r:
                return json.load(r)

        def post(body, headers=None):
            req = urllib.request.Request(base + "/api/action", json.dumps(body).encode(),
                                         dict({"Content-Type": "application/json"}, **(headers or {})))
            try:
                with urllib.request.urlopen(req, timeout=10) as r:
                    return r.status, json.load(r)
            except urllib.error.HTTPError as e:
                return e.code, json.load(e)

        def context_reply():
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
                s.settimeout(2)
                s.sendto(b"KSPHMI/1", ("127.0.0.1", context))
                return s.recvfrom(256)[0].decode()

        conn = None
        try:
            for _ in range(100):
                try:
                    first = state()
                    break
                except OSError:
                    if proc.poll() is not None:
                        self.fail("kspsim exited: " + proc.stderr.read().decode()[-2000:])
                    time.sleep(0.1)
            else:
                self.fail("the control page never answered")
            self.assertEqual((first["scenario"], first["krpc"]["rpc_port"]), ("orbit", rpc))
            with urllib.request.urlopen(base + "/", timeout=5) as r:
                self.assertIn(b"kspsim control", r.read())
            conn = krpc.connect(name="web-test", address="127.0.0.1", rpc_port=rpc, stream_port=stream)
            self.assertEqual(conn.space_center.active_vessel.name, "Orbiter")

            self.assertEqual(post({"action": "scenario", "value": "mun_transfer"})[0], 200)
            s = state()
            self.assertEqual((s["scenario"], s["target"], s["node"] is not None), ("mun_transfer", True, True))
            self.assertEqual(conn.space_center.active_vessel.name, "Mun Lander")
            self.assertEqual(conn.space_center.target_body.name, "Mun")
            self.assertEqual(len(conn.space_center.active_vessel.control.nodes), 1)
            self.assertEqual(post({"action": "remote", "key": "steps", "value": 1})[0], 200)
            self.assertTrue(conn.ksphmi_flight.remote_keys().startswith("v1 steps=1 "))
            self.assertEqual(post({"action": "contract", "id": "2102", "value": "failed"})[0], 200)
            self.assertIn(" id=2102 state=failed ", conn.ksphmi_flight.contracts())

            self.assertEqual(post({"action": "scenario", "value": "tracking_station"})[0], 200)
            self.assertEqual(context_reply(), "KSPHMI/1 tracking_station")
            self.assertEqual(len(conn.space_center.vessels), 6)
            names = [row["name"] for row in state()["served"]]
            self.assertIn("KSPHMIFlight.RemoteKeys", names)
            self.assertIn("web-test", [c["name"] for c in state()["clients"]])

            self.assertEqual(post({"action": "scenario", "value": "nope"})[0], 400)
            self.assertEqual(post({"action": "pause", "value": True}, {"Origin": "http://evil.example"})[0], 403)
            self.assertEqual(post({"action": "pause", "value": True}, {"Content-Type": "text/plain"})[0], 415)
            self.assertFalse(state()["paused"])
            self.assertEqual(post({"action": "pause", "value": True})[0], 200)
            self.assertTrue(conn.krpc.paused)
        finally:
            if conn is not None:
                conn.close()
            proc.terminate()
            try:
                proc.wait(10)
            except subprocess.TimeoutExpired:
                proc.kill()
            proc.stderr.close()
