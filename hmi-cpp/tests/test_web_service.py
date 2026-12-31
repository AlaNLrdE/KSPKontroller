"""Tests of the browser HMI's web service (hmi-cpp/web/ksphmi_web.py, docs/hmi.rst "HMI in the browser").

Standard library only (ctest runs it natively): the read-only policy and its kRPC refusals, the static files and
their headers, the WebSocket bridges against a fake game (TCP echo of kRPC messages + UDP context), the PIN.

With KSPHMI_WEB_BUNDLE (a ./ci build_hmi_web output) and KSPSIM_PYTHON (a python with krpc), also the whole chain:
kspsim -> the service -> ksphmi.js in Node (web/node_run.js) -> a screenshot (./ci test_hmi_web).
"""

from __future__ import annotations

import asyncio
import base64
import http.client
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
WEB = HERE.parent / "web"
sys.path.insert(0, str(WEB))
import ksphmi_web as kw  # noqa: E402


def call(service: str, procedure: str, args: dict[int, bytes] | None = None) -> bytes:
    out = kw.field_bytes(1, service.encode()) + kw.field_bytes(2, procedure.encode())
    for position, value in (args or {}).items():
        out += kw.field_bytes(3, kw.varint(1 << 3) + kw.varint(position) + kw.field_bytes(2, value))
    return out


def request(*calls: bytes) -> bytes:
    return b"".join(kw.field_bytes(1, c) for c in calls)


def framed(message: bytes) -> bytes:
    return kw.varint(len(message)) + message


class PolicyTest(unittest.TestCase):
    def ro(self, service, procedure, args=None):
        return kw.read_only(kw.Call(call(service, procedure, args)))

    def test_getters_and_known_reports_pass(self):
        for s, p in [("SpaceCenter", "get_ActiveVessel"), ("SpaceCenter", "Vessel_get_Orbit"),
                     ("SpaceCenter", "Orbit_PositionAt"), ("SpaceCenter", "Vessel_Flight"),
                     ("KRPC", "GetStatus"), ("KRPC", "SetStreamRate"), ("KSPHMIFlight", "MapView"),
                     ("KSPHMIBodies", "Look"), ("KSPHMIBodies", "Clouds"), ("KSPHMI", "ShipReport"), ("SpaceCenter", "TransformDirection"),
                     ("KSPHMIFlight", "RemoteKeys"), ("KSPHMIFlight", "Throttle"),
                     ("SpaceCenter", "DockingPort_Position"), ("SpaceCenter", "DockingPort_get_State"),
                     ("SpaceCenter", "Part_Velocity"), ("SpaceCenter", "Parts_get_Controlling")]:
            self.assertTrue(self.ro(s, p), (s, p))

    def test_control_is_refused(self):
        for s, p in [("SpaceCenter", "Control_set_Throttle"), ("SpaceCenter", "Control_ActivateNextStage"),
                     ("SpaceCenter", "Control_SetActionGroup"), ("SpaceCenter", "Quicksave"),
                     ("SpaceCenter", "Quickload"), ("SpaceCenter", "Camera_set_Mode"), ("SpaceCenter", "set_UT"),
                     ("KSPHMI", "Press"), ("KSPHMIFlight", "SetThrottle"), ("KSPHMIFlight", "SetAxes"),
                     ("KSPHMIFlight", "MechJebAction"), ("KSPHMIFlight", "MechJebSet"), ("KRPC", "set_Paused"),
                     ("KRPC", "AddEvent"), ("MechJeb", "ExecuteNode"),
                     ("SpaceCenter", "Parachute_Cut"), ("SpaceCenter", "LaunchVessel"),
                     ("SpaceCenter", "DockingPort_Undock"), ("SpaceCenter", "DockingPort_set_Shielded"),
                     ("SpaceCenter", "set_TargetDockingPort")]:
            self.assertFalse(self.ro(s, p), (s, p))

    def test_a_stream_is_judged_by_its_call(self):
        self.assertTrue(self.ro("KRPC", "AddStream", {0: call("SpaceCenter", "get_UT")}))
        self.assertFalse(self.ro("KRPC", "AddStream", {0: call("SpaceCenter", "Control_ActivateNextStage")}))

    def test_websocket_accept_matches_rfc6455(self):
        # RFC 6455 section 1.3's example: a wrong GUID (2026-12-04) made every browser refuse the handshake.
        self.assertEqual(kw.ws_accept("dGhlIHNhbXBsZSBub25jZQ=="), "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=")

    def test_tags_the_game_would_read_differently_are_refused(self):
        # C# protobuf keeps 32 bits of a tag: field 1 + (1 << 29) here was field 1 (the call) in the game.
        stage = call("SpaceCenter", "Control_ActivateNextStage")
        hidden = kw.varint((1 << 3 | 2) + (1 << 32)) + kw.varint(len(stage)) + stage
        with self.assertRaises(ValueError):
            list(kw.fields(hidden))
        for doubled in (call("KRPC", "GetStatus") + kw.field_bytes(2, b"set_Paused"),
                        call("KRPC", "AddStream", {0: b"a"}) + call("", "", {1 << 32: b"b"})[4:]):
            with self.assertRaises(ValueError):
                kw.Call(doubled)

    def test_wrong_pins_from_many_addresses_count_together(self):
        s = kw.Sessions(1)
        for i in range(kw.UNLOCK_FAILURES):
            s.failed(f"2001:db8::{i + 1:x}")
        self.assertGreater(s.locked_out("2001:db8::ffff"), 0)  # the same /64
        self.assertEqual(s.locked_out("192.0.2.1"), 0)
        for i in range(kw.UNLOCK_FAILURES_ALL):
            s.failed(f"192.0.2.{i + 1}")
        self.assertGreater(s.locked_out("198.51.100.7"), 0)
        for peer in s.failures:
            s.failures[peer] = [t - kw.UNLOCK_LOCKOUT for t in s.failures[peer]]
        self.assertEqual(s.locked_out("198.51.100.7"), 0)
        self.assertEqual(s.failures, {})  # forgotten, not kept for ever

    def test_an_unlocked_session_is_never_evicted(self):
        s = kw.Sessions(1)
        mine = s.new()
        mine.unlocked_until, mine.seen = time.time() + 60, 0
        for _ in range(1200):
            s.new()
        self.assertIs(s.get(mine.token), mine)
        self.assertLess(len(s.by_token), 600)

    def test_calls_by_id_are_refused(self):
        by_id = kw.varint(4 << 3) + kw.varint(3) + kw.varint(5 << 3) + kw.varint(7)
        self.assertFalse(kw.read_only(kw.Call(by_id)))

    def test_refusal_is_a_kRPC_error_per_call(self):
        reply = kw.refusal([kw.Call(call("KSPHMIFlight", "SetThrottle"))])
        results = [v for n, w, v in kw.fields(reply) if n == 2]
        self.assertEqual(len(results), 1)
        error = dict((n, v) for n, w, v in kw.fields(results[0]))[1]
        e = dict((n, v) for n, w, v in kw.fields(error))
        self.assertEqual((e[1], e[2]), (b"KSPHMIFlight", b"SetThrottle"))
        self.assertIn(b"read-only", e[3])


# ------------------------------------------------------------------------------------------------------------
# A fake game: kRPC-like TCP that answers every message with "OK:" + the message, and a UDP context echo.


class FakeGame:
    def __init__(self):
        self.received: list[bytes] = []
        self.tcp = socket.socket()
        self.tcp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.tcp.bind(("127.0.0.1", 0))
        self.tcp.listen()
        self.udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.udp.bind(("127.0.0.1", 0))
        self.port, self.udp_port = self.tcp.getsockname()[1], self.udp.getsockname()[1]
        threading.Thread(target=self.accept, daemon=True).start()
        threading.Thread(target=self.context, daemon=True).start()

    def accept(self):
        while True:
            try:
                conn, _ = self.tcp.accept()
            except OSError:
                return
            threading.Thread(target=self.serve, args=(conn,), daemon=True).start()

    def serve(self, conn):
        buffer = bytearray()
        while True:
            data = conn.recv(65536)
            if not data:
                return
            buffer += data
            while (m := kw.take_message(buffer)) is not None:
                self.received.append(m)
                conn.sendall(framed(b"OK:" + m))

    def context(self):
        while True:
            try:
                data, addr = self.udp.recvfrom(256)
                self.udp.sendto(b"KSPHMI/1 flight" if data == b"KSPHMI/1" else b"?", addr)
            except (OSError, ValueError, TypeError):  # TypeError: recvfrom on the shut-down socket (close())
                return

    def close(self):
        for s in (self.tcp, self.udp):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            s.close()


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class WsClient:
    """A minimal masked WebSocket client."""

    def __init__(self, port: int, path: str, cookie: str = "", origin: str = ""):
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=5)
        key = base64.b64encode(os.urandom(16)).decode()
        extra = (f"Cookie: {cookie}\r\n" if cookie else "") + (f"Origin: {origin}\r\n" if origin else "")
        self.sock.sendall((f"GET {path} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nUpgrade: websocket\r\n"
                           f"Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n"
                           f"{extra}\r\n").encode())
        head = b""
        while b"\r\n\r\n" not in head:
            chunk = self.sock.recv(1)
            if not chunk:
                break
            head += chunk
        self.status = int(head.split(b" ", 2)[1]) if head else 0

    def send(self, data: bytes):
        mask = os.urandom(4)
        n = len(data)
        head = bytes([0x82, 0x80 | n]) if n < 126 else bytes([0x82, 0x80 | 126]) + n.to_bytes(2, "big")
        self.sock.sendall(head + mask + bytes(b ^ mask[i & 3] for i, b in enumerate(data)))

    def recv(self) -> bytes:
        def exact(k):
            out = b""
            while len(out) < k:
                chunk = self.sock.recv(k - len(out))
                if not chunk:
                    raise ConnectionError("closed")
                out += chunk
            return out
        head = exact(2)
        n = head[1] & 0x7F
        if n == 126:
            n = int.from_bytes(exact(2), "big")
        elif n == 127:
            n = int.from_bytes(exact(8), "big")
        return exact(n)

    def close(self):
        self.sock.close()


class ServiceTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.game = FakeGame()
        cls.sim = FakeGame()  # kspsim on the Pi (kspsim-web.service) behind ?game=sim
        cls.tmp = Path(tempfile.mkdtemp(prefix="ksphmi-web-test-"))
        (cls.tmp / "root").mkdir()
        (cls.tmp / "root" / "index.html").write_text("<!doctype html><title>t</title>")
        (cls.tmp / "root" / "ksphmi.wasm").write_bytes(b"\0asm")
        (cls.tmp / "app.toml").write_text(
            f'[krpc]\naddress = "192.0.2.1"\nrpc_port = {cls.game.port}\nstream_port = {free_port()}\n')
        (cls.tmp / "local.toml").write_text('[krpc]\naddress = "127.0.0.1"\n[web]\npin = "4321"\n')
        cls.port = free_port()
        args = kw.argparse.Namespace(host="127.0.0.1", port=cls.port, root=str(cls.tmp / "root"),
                                     state=str(cls.tmp / "state"), app_config=str(cls.tmp / "app.toml"),
                                     local_config=str(cls.tmp / "local.toml"), game="",
                                     context_port=cls.game.udp_port, unlock_minutes=1, no_tls=True, verbose=False,
                                     sim_address="127.0.0.1", sim_ports=(cls.sim.port, free_port(), cls.sim.udp_port),
                                     sim_web_port=8090)
        os.environ.pop("KSPHMI_KRPC_ADDRESS", None)
        cls.loop = asyncio.new_event_loop()
        ready = threading.Event()

        def run():
            asyncio.set_event_loop(cls.loop)
            service = kw.Service(args)
            cls.server = cls.loop.run_until_complete(
                asyncio.start_server(service.handle, "127.0.0.1", cls.port, reuse_address=os.name != "nt"))
            ready.set()
            cls.loop.run_forever()

        cls.thread = threading.Thread(target=run, daemon=True)
        cls.thread.start()
        ready.wait(5)

    @classmethod
    def tearDownClass(cls):
        cls.loop.call_soon_threadsafe(cls.loop.stop)
        cls.thread.join(5)  # a loop thread still running at interpreter exit can abort it
        cls.game.close()
        cls.sim.close()
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def http(self, method, path, body=None, headers=None):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=5)
        c.request(method, path, body=body, headers=headers or {})
        r = c.getresponse()
        data = r.read()
        c.close()
        return r, data

    def session(self) -> str:
        r, data = self.http("GET", "/api/session")
        self.assertTrue(json.loads(data)["read_only"])
        return r.getheader("Set-Cookie").split(";")[0]

    def test_static_files_carry_the_isolation_headers(self):
        r, data = self.http("GET", "/")
        self.assertEqual(r.status, 200)
        self.assertEqual(r.getheader("Cross-Origin-Opener-Policy"), "same-origin")
        self.assertEqual(r.getheader("Cross-Origin-Embedder-Policy"), "require-corp")
        self.assertIn("ksphmi_web=", r.getheader("Set-Cookie"))
        r, _ = self.http("GET", "/ksphmi.wasm")
        self.assertEqual(r.getheader("Content-Type"), "application/wasm")
        r2, _ = self.http("GET", "/ksphmi.wasm", headers={"If-None-Match": r.getheader("ETag")})
        self.assertEqual(r2.status, 304)
        for bad in ("/../app.toml", "/%2e%2e/app.toml", "/nothing"):
            self.assertEqual(self.http("GET", bad)[0].status, 404, bad)

    def test_session_reports_the_game(self):
        r, data = self.http("GET", "/api/session")
        info = json.loads(data)
        self.assertEqual((info["game"], info["rpc_port"], info["pin_configured"]), ("127.0.0.1", self.game.port, True))

    def test_only_the_game_ports_are_bridged(self):
        ws = WsClient(self.port, "/ws/tcp/22")
        self.assertEqual(ws.status, 403)
        ws = WsClient(self.port, f"/ws/udp/{self.game.port}")
        self.assertEqual(ws.status, 403)
        ws = WsClient(self.port, f"/ws/tcp/{self.game.port}", origin="http://evil.example")
        self.assertEqual(ws.status, 403)

    def rpc(self, cookie=""):
        ws = WsClient(self.port, f"/ws/tcp/{self.game.port}", cookie=cookie)
        self.assertEqual(ws.status, 101)
        ws.send(framed(kw.varint(4 << 3) + kw.varint(1)))  # ConnectionRequest, type RPC, protocol 1
        self.assertTrue(ws.recv().endswith(b"OK:" + kw.varint(4 << 3) + kw.varint(1)))
        return ws

    def test_read_only_refuses_control_in_request_order(self):
        ws = self.rpc()
        throttle = request(call("KSPHMIFlight", "SetThrottle", {0: b"\x01"}))
        ut = request(call("SpaceCenter", "get_UT"))
        ws.send(framed(ut) + framed(throttle) + framed(ut))  # one WebSocket message, three requests
        replies = []
        buffer = bytearray()
        while len(replies) < 3:
            buffer += ws.recv()
            while (m := kw.take_message(buffer)) is not None:
                replies.append(m)
        self.assertEqual(replies[0], b"OK:" + ut)
        self.assertIn(b"read-only web session: KSPHMIFlight.SetThrottle refused", replies[1])
        self.assertEqual(replies[2], b"OK:" + ut)
        time.sleep(0.2)
        self.assertNotIn(throttle, self.game.received)
        ws.close()

    def test_malformed_requests_end_the_bridge_and_never_reach_the_game(self):
        stage = call("SpaceCenter", "Control_ActivateNextStage")
        hidden = kw.varint((1 << 3 | 2) + (1 << 32)) + kw.varint(len(stage)) + stage
        for bad in (hidden, b"", request(*[b""] * (kw.MAX_CALLS + 1))):
            ws = self.rpc()
            ws.send(framed(bad))
            with self.assertRaises((ConnectionError, EOFError, AssertionError, OSError, IndexError)):
                while True:
                    self.assertTrue(ws.recv())
            self.assertNotIn(bad, self.game.received)
            ws.close()

    def test_the_pin_unlocks_control_for_that_session_only(self):
        cookie = self.session()
        post = {"Content-Type": "application/json", "Cookie": cookie}
        r, data = self.http("POST", "/api/unlock", json.dumps({"pin": "0000"}), post)
        self.assertEqual(r.status, 403)
        r, _ = self.http("POST", "/api/unlock", json.dumps({"pin": "4321"}),
                         dict(post, Origin="http://evil.example"))
        self.assertEqual(r.status, 403)
        r, data = self.http("POST", "/api/unlock", json.dumps({"pin": "4321"}), post)
        self.assertEqual(r.status, 200, data)
        stage = request(call("SpaceCenter", "Control_ActivateNextStage"))
        ws = self.rpc(cookie)
        ws.send(framed(stage))
        self.assertEqual(ws.recv(), framed(b"OK:" + stage))
        ws.close()
        other = self.rpc()  # another page stays read-only
        other.send(framed(stage))
        self.assertIn(b"refused", other.recv())
        other.close()
        r, _ = self.http("POST", "/api/lock", "{}", post)
        self.assertEqual(r.status, 200)
        ws = self.rpc(cookie)
        ws.send(framed(stage))
        self.assertIn(b"refused", ws.recv())
        ws.close()

    def test_the_simulator_page_controls_the_simulator_only(self):
        """?game=sim: the session names the simulator's ports, its sockets reach kspsim and control needs no PIN;
        the game's ports are not reachable through /ws/sim/ and the sim's not through /ws/."""
        r, data = self.http("GET", "/api/session?game=sim", headers={"Host": "pi.example:8443"})
        info = json.loads(data)
        self.assertEqual((info["simulator"], info["read_only"], info["rpc_port"], info["context_port"]),
                         (True, False, self.sim.port, self.sim.udp_port))
        self.assertEqual(info["control_page"], "http://pi.example:8090/")
        self.assertEqual(WsClient(self.port, f"/ws/sim/tcp/{self.game.port}").status, 403)
        self.assertEqual(WsClient(self.port, f"/ws/tcp/{self.sim.port}").status, 403)
        ws = WsClient(self.port, f"/ws/sim/tcp/{self.sim.port}")
        self.assertEqual(ws.status, 101)
        ws.send(framed(kw.varint(4 << 3) + kw.varint(1)))
        self.assertTrue(ws.recv().endswith(b"OK:" + kw.varint(4 << 3) + kw.varint(1)))
        stage = request(call("SpaceCenter", "Control_ActivateNextStage"))
        game_before = len(self.game.received)
        ws.send(framed(stage))
        self.assertEqual(ws.recv(), framed(b"OK:" + stage))
        ws.close()
        self.assertIn(stage, self.sim.received)
        self.assertEqual(len(self.game.received), game_before)
        udp = WsClient(self.port, "/ws/sim/udp/50002")  # the HMI's fixed context port maps to the sim's
        self.assertEqual(udp.status, 101)
        udp.send(b"KSPHMI/1")
        self.assertEqual(udp.recv(), b"KSPHMI/1 flight")
        udp.close()

    def test_udp_context_round_trip_and_nothing_else(self):
        ws = WsClient(self.port, f"/ws/udp/{self.game.udp_port}")
        self.assertEqual(ws.status, 101)
        ws.send(b"something else")
        ws.send(b"KSPHMI/1")
        self.assertEqual(ws.recv(), b"KSPHMI/1 flight")  # the other datagram never reached the game
        ws.close()


@unittest.skipUnless(os.environ.get("KSPHMI_WEB_BUNDLE") and os.environ.get("KSPSIM_PYTHON") and shutil.which("node"),
                     "needs KSPHMI_WEB_BUNDLE (./ci build_hmi_web), KSPSIM_PYTHON (krpc) and node")
class EndToEndTest(unittest.TestCase):
    """kspsim -> ksphmi_web.py -> ksphmi.js in Node: the wasm HMI reads the game through the service."""

    def test_wasm_hmi_flies_against_kspsim(self):
        tmp = Path(tempfile.mkdtemp(prefix="ksphmi-web-e2e-"))
        sim_script = tmp / "sim.py"
        sim_script.write_text(
            "import sys, time\n"
            f"sys.path.insert(0, {str(HERE.parent.parent / 'tools')!r})\n"
            "from kspsim.sim import Simulator\nfrom kspsim.krpcserver import KrpcServer\n"
            "sim = Simulator('orbit')\nserver = KrpcServer(sim, '127.0.0.1', 0, 0, context_port=0)\nserver.start()\n"
            "print(server.rpc_port, server.stream_port, server.context_port, flush=True)\ntime.sleep(600)\n")
        sim = subprocess.Popen([os.environ["KSPSIM_PYTHON"], str(sim_script)], stdout=subprocess.PIPE, text=True)
        service = None
        try:
            rpc, stream, context = map(int, sim.stdout.readline().split())
            (tmp / "app.toml").write_text(f'[krpc]\naddress = "127.0.0.1"\nrpc_port = {rpc}\nstream_port = {stream}\n')
            port = free_port()
            log = open(tmp / "service.log", "w")
            service = subprocess.Popen([sys.executable, str(WEB / "ksphmi_web.py"), "--no-tls", "--host", "127.0.0.1",
                                        "--port", str(port), "--root", os.environ["KSPHMI_WEB_BUNDLE"],
                                        "--app-config", str(tmp / "app.toml"), "--local-config", str(tmp / "none.toml"),
                                        "--context-port", str(context), "--state", str(tmp / "state")],
                                       stderr=log)
            time.sleep(1.0)
            shot = tmp / "shot.png"
            run = subprocess.run(["node", str(WEB / "node_run.js"), os.environ["KSPHMI_WEB_BUNDLE"],
                                  f"ws://127.0.0.1:{port}/ws/", str(shot), "--seconds", "10", "--size", "1280x800"],
                                 capture_output=True, text=True, timeout=180, cwd=os.environ["KSPHMI_WEB_BUNDLE"])
            out = run.stdout + run.stderr
            keep = os.environ.get("KSPHMI_WEB_E2E_OUT")
            if keep:
                Path(keep).mkdir(parents=True, exist_ok=True)
                shutil.copy(shot, Path(keep) / "web-e2e.png") if shot.exists() else None
                (Path(keep) / "web-e2e.log").write_text(out)
                log.flush()
                shutil.copy(tmp / "service.log", Path(keep) / "web-e2e-service.log")
            self.assertTrue(shot.exists() and shot.stat().st_size > 10000, out[-3000:])
            self.assertIn("connected", out.lower(), out[-3000:])
            log.close()
            service_log = (tmp / "service.log").read_text()
            self.assertNotIn("Traceback", service_log)
        finally:
            if service:
                service.terminate()
            sim.terminate()
            shutil.rmtree(tmp, ignore_errors=True)

    def test_wasm_hmi_on_the_simulator_page(self):
        """?game=sim as on the Pi: kspsim as kspsim-web.service runs it (python -m kspsim, its own ports, the web
        control page), the service's --sim-ports, ksphmi.js through /ws/sim/; the control page sees the HMI."""
        tmp = Path(tempfile.mkdtemp(prefix="ksphmi-web-sim-"))
        rpc, stream, context, web, port = (free_port() for _ in range(5))
        sim = subprocess.Popen([sys.executable, "-S", "-m", "kspsim", "--no-board", "--headless", "--seconds", "120",
                                "--status-period", "60", "--address", "127.0.0.1", "--rpc-port", str(rpc),
                                "--stream-port", str(stream), "--context-port", str(context), "--web-port", str(web),
                                "--web-host", "127.0.0.1", "--scenario", "mun_transfer"],
                               cwd=str(HERE.parent.parent / "tools"), env=dict(os.environ, KSPSIM_LOG=str(tmp / "sim.log")),
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        service = None
        try:
            log = open(tmp / "service.log", "w")
            service = subprocess.Popen([sys.executable, str(WEB / "ksphmi_web.py"), "--no-tls", "--host", "127.0.0.1",
                                        "--port", str(port), "--root", os.environ["KSPHMI_WEB_BUNDLE"],
                                        "--app-config", str(tmp / "none.toml"), "--local-config", str(tmp / "none.toml"),
                                        "--game", "192.0.2.1", "--sim-ports", f"{rpc},{stream},{context}",
                                        "--sim-web-port", str(web), "--state", str(tmp / "state")], stderr=log)
            time.sleep(1.5)
            shot = tmp / "shot.png"
            run = subprocess.run(["node", str(WEB / "node_run.js"), os.environ["KSPHMI_WEB_BUNDLE"],
                                  f"ws://127.0.0.1:{port}/ws/sim/", str(shot), "--seconds", "10", "--size", "1280x800",
                                  "--flight-scene", "orbit"],
                                 capture_output=True, text=True, timeout=180, cwd=os.environ["KSPHMI_WEB_BUNDLE"])
            out = run.stdout + run.stderr
            keep = os.environ.get("KSPHMI_WEB_E2E_OUT")
            if keep:
                Path(keep).mkdir(parents=True, exist_ok=True)
                shutil.copy(shot, Path(keep) / "web-sim.png") if shot.exists() else None
                (Path(keep) / "web-sim.log").write_text(out)
            self.assertTrue(shot.exists() and shot.stat().st_size > 10000, out[-3000:])
            self.assertIn("Mun Lander", out, out[-3000:])
            with urllib.request.urlopen(f"http://127.0.0.1:{web}/api/state", timeout=5) as r:
                state = json.load(r)
            served = {row["name"]: row for row in state["served"]}
            self.assertGreater(served["SpaceCenter.get_ActiveVessel"]["calls"], 0)
            self.assertNotIn("refused", (tmp / "service.log").read_text())
        finally:
            if service:
                service.terminate()
            sim.terminate()
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
